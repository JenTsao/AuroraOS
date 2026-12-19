#!/usr/bin/env python3
"""AuroraOS February LLM Companion TLS Proxy.

AuroraOS targets resource-constrained Cortex-M / RV32 MCUs without a vendored
TLS stack in 3rdparty/. This zero-dependency Python 3 companion service accepts
plain HTTP/1.1 OpenAI-compatible Chat Completions requests from QEMU SLIRP
(default guest gateway 10.0.2.2 -> host 127.0.0.1:8080) or LAN devices,
terminates TLS to any OpenAI-compatible upstream (OpenAI, DeepSeek, OpenRouter,
Groq, or local Ollama), and compacts the JSON response to fit the MCU's fixed
FEBRUARY_LLM_MAX_BODY buffer.

Usage:
  export OPENAI_API_KEY="your-key"
  python scripts/llm_proxy.py --upstream https://api.openai.com/v1 --listen 127.0.0.1:8080

  # Local Ollama (no API key required):
  python scripts/llm_proxy.py --upstream http://127.0.0.1:11434/v1 --listen 127.0.0.1:8080

  # Offline mock mode for testing AuroraOS Agent loop without external network:
  python scripts/llm_proxy.py --mock --listen 127.0.0.1:8080
"""

from __future__ import annotations

import argparse
import http.server
import json
import os
import sys
import urllib.error
import urllib.request
from typing import Any

MAX_REQUEST_BYTES = 65536


def compact_chat_response(raw: dict[str, Any], max_content_chars: int = 360) -> dict[str, Any]:
    """Strip bloated upstream fields so the response fits inside MCU buffers."""
    choices_out = []
    for ch in (raw.get("choices") or [])[:1]:
        msg = ch.get("message") or {}
        compact_msg: dict[str, Any] = {"role": msg.get("role", "assistant")}
        content = msg.get("content")
        if isinstance(content, str):
            compact_msg["content"] = content[:max_content_chars]
        else:
            compact_msg["content"] = None
        tool_calls = msg.get("tool_calls")
        if isinstance(tool_calls, list) and tool_calls:
            compact_tcs = []
            for tc in tool_calls[:4]:
                fn = tc.get("function") or {}
                compact_tcs.append(
                    {
                        "id": str(tc.get("id", "call_0"))[:23],
                        "type": "function",
                        "function": {
                            "name": str(fn.get("name", ""))[:31],
                            "arguments": str(fn.get("arguments", "{}"))[:190],
                        },
                    }
                )
            compact_msg["tool_calls"] = compact_tcs
        choices_out.append(
            {
                "index": 0,
                "message": compact_msg,
                "finish_reason": str(ch.get("finish_reason", "stop"))[:23],
            }
        )

    usage = raw.get("usage") or {}
    return {
        "choices": choices_out,
        "usage": {
            "prompt_tokens": int(usage.get("prompt_tokens", 0)),
            "completion_tokens": int(usage.get("completion_tokens", 0)),
        },
    }


def build_mock_reply(req_json: dict[str, Any]) -> dict[str, Any]:
    """Deterministic offline mock supporting one-step tool call + final summary."""
    messages = req_json.get("messages") or []
    tools = req_json.get("tools") or []
    last = messages[-1] if messages else {}

    if last.get("role") == "tool":
        obs = str(last.get("content", ""))[:220]
        return {
            "choices": [
                {
                    "index": 0,
                    "message": {
                        "role": "assistant",
                        "content": f"[mock-llm] Tool result observed: {obs}",
                    },
                    "finish_reason": "stop",
                }
            ],
            "usage": {"prompt_tokens": 32, "completion_tokens": 16},
        }

    user_text = str(last.get("content", "")).lower()
    tool_names = {
        (t.get("function") or {}).get("name")
        for t in tools
        if isinstance(t, dict)
    }

    if ("task" in user_text or "ps" in user_text) and "task_list" in tool_names:
        return {
            "choices": [
                {
                    "index": 0,
                    "message": {
                        "role": "assistant",
                        "content": None,
                        "tool_calls": [
                            {
                                "id": "call_mock_1",
                                "type": "function",
                                "function": {"name": "task_list", "arguments": "{}"},
                            }
                        ],
                    },
                    "finish_reason": "tool_calls",
                }
            ],
            "usage": {"prompt_tokens": 28, "completion_tokens": 14},
        }

    if ("status" in user_text or "info" in user_text) and "sys_info" in tool_names:
        return {
            "choices": [
                {
                    "index": 0,
                    "message": {
                        "role": "assistant",
                        "content": None,
                        "tool_calls": [
                            {
                                "id": "call_mock_1",
                                "type": "function",
                                "function": {"name": "sys_info", "arguments": "{}"},
                            }
                        ],
                    },
                    "finish_reason": "tool_calls",
                }
            ],
            "usage": {"prompt_tokens": 28, "completion_tokens": 14},
        }

    return {
        "choices": [
            {
                "index": 0,
                "message": {
                    "role": "assistant",
                    "content": f"[mock-llm] Received: {str(last.get('content', ''))[:160]}",
                },
                "finish_reason": "stop",
            }
        ],
        "usage": {"prompt_tokens": 20, "completion_tokens": 12},
    }


def make_handler(upstream_base: str, api_key: str, timeout_s: float, mock_mode: bool):
    upstream_base = upstream_base.rstrip("/")

    class ProxyHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt: str, *args: Any) -> None:
            # Never log headers/API keys; only log method, path, and status.
            sys.stderr.write(f"[llm-proxy] {self.address_string()} - {fmt % args}\n")

        def _send_json(self, status: int, payload: dict[str, Any]) -> None:
            body = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)

        def do_POST(self) -> None:
            try:
                content_len = int(self.headers.get("Content-Length", "0"))
            except ValueError:
                self._send_json(400, {"error": {"message": "invalid content-length"}})
                return
            if content_len <= 0 or content_len > MAX_REQUEST_BYTES:
                self._send_json(413, {"error": {"message": "request body out of range"}})
                return

            raw_req = self.rfile.read(content_len)
            try:
                req_json = json.loads(raw_req.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                self._send_json(400, {"error": {"message": "invalid json"}})
                return

            if mock_mode:
                self._send_json(200, build_mock_reply(req_json))
                return

            subpath = self.path
            if subpath.startswith("/v1/"):
                subpath = subpath[3:]
            elif not subpath.startswith("/"):
                subpath = "/" + subpath
            target_url = f"{upstream_base}{subpath}"

            headers = {"Content-Type": "application/json", "Accept": "application/json"}
            client_auth = self.headers.get("Authorization")
            if client_auth:
                headers["Authorization"] = client_auth
            elif api_key:
                headers["Authorization"] = f"Bearer {api_key}"

            req = urllib.request.Request(target_url, data=raw_req, headers=headers, method="POST")
            try:
                with urllib.request.urlopen(req, timeout=timeout_s) as resp:
                    status = resp.status
                    upstream_data = json.loads(resp.read().decode("utf-8", errors="replace"))
                self._send_json(status, compact_chat_response(upstream_data))
            except urllib.error.HTTPError as exc:
                err_msg = f"upstream http {exc.code}"
                try:
                    err_obj = json.loads(exc.read().decode("utf-8", errors="replace"))
                    if isinstance(err_obj, dict) and isinstance(err_obj.get("error"), dict):
                        err_msg = str(err_obj["error"].get("message", err_msg))[:200]
                except Exception:
                    pass
                self._send_json(exc.code, {"error": {"message": err_msg}})
            except Exception as exc:
                self._send_json(502, {"error": {"message": str(exc)[:200]}})

    return ProxyHandler


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="AuroraOS February LLM TLS Companion Proxy")
    parser.add_argument(
        "--upstream",
        default=os.environ.get("AURORA_LLM_UPSTREAM", "https://api.openai.com/v1"),
        help="Upstream OpenAI-compatible base URL (default: $AURORA_LLM_UPSTREAM or OpenAI)",
    )
    parser.add_argument(
        "--listen",
        default="127.0.0.1:8080",
        help="Local bind host:port (default: 127.0.0.1:8080)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=30.0,
        help="Upstream HTTPS timeout in seconds",
    )
    parser.add_argument(
        "--mock",
        action="store_true",
        help="Run offline deterministic mock LLM (no network/API key required)",
    )
    args = parser.parse_args(argv)

    host, _, port_s = args.listen.rpartition(":")
    if not host or not port_s.isdigit():
        print("Error: --listen must be <host>:<port>", file=sys.stderr)
        return 2
    port = int(port_s)
    api_key = os.environ.get("OPENAI_API_KEY", "")

    handler = make_handler(args.upstream, api_key, args.timeout, args.mock)
    server = http.server.ThreadingHTTPServer((host, port), handler)
    mode = "MOCK" if args.mock else args.upstream
    print(f"[llm-proxy] listening on http://{host}:{port} -> {mode}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
