#!/usr/bin/env python3
"""Verify cross-workflow GitHub Actions runs for a commit before tagging a release.

GitHub Actions `needs:` cannot span separate workflow files (for example
driver_htl.yml). This script queries the GitHub REST API for workflow runs on a
given commit SHA and applies the following policy:

  * A workflow with NO runs for the given SHA is treated as not applicable
    (e.g. skipped by its path filter). An INFO line is printed and it passes.
  * Otherwise runs are grouped by ``(head_sha, head_branch)`` and the newest run
    per group is selected (max ``created_at``, tie-broken by max ``id``). If any
    group's newest run has ``status != "completed"`` or
    ``conclusion != "success"``, the gate prints ``::error::`` and exits 1.
  * If every selected newest run is completed/success, the gate exits 0.
  * Exit code 2 indicates a configuration/API error (missing token without
    ``--allow-missing-token``, missing --repo/--sha, or GitHub API/network error)
    -- these fail closed and never silently pass the gate.

Token lookup order: ``--token``, then ``GH_TOKEN``, then ``GITHUB_TOKEN``.

Usage (in release job):
    python3 scripts/check_release_gates.py \
        --repo "${GITHUB_REPOSITORY}" --sha "${GITHUB_SHA}" \
        --workflows driver_htl.yml

Offline self-test (never touches the network):
    python3 scripts/check_release_gates.py --self-test
"""

import argparse
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request

API_BASE = "https://api.github.com"
USER_AGENT = "auroraos-release-gate-check/1.0"


class GateQueryError(Exception):
    """Raised when runs cannot be fetched from GitHub."""


def fetch_workflow_runs(repo: str, workflow: str, sha: str, token: str = None) -> list:
    """Fetch recent workflow runs for ``sha`` via GitHub REST API (stdlib only)."""
    query = urllib.parse.urlencode({"head_sha": sha, "per_page": 30})
    url = (
        f"{API_BASE}/repos/{urllib.parse.quote(repo, safe='/')}"
        f"/actions/workflows/{urllib.parse.quote(workflow, safe='/')}"
        f"/runs?{query}"
    )
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": USER_AGENT,
        "X-GitHub-Api-Version": "2022-11-28",
    }
    if token:
        headers["Authorization"] = f"Bearer {token}"

    req = urllib.request.Request(url, headers=headers, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            payload = json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        body = ""
        try:
            body = exc.read().decode("utf-8", errors="replace")[:300]
        except Exception:
            pass
        raise GateQueryError(
            f"GitHub API HTTP {exc.code} querying {workflow} runs for {sha}: {body}"
        ) from exc
    except (urllib.error.URLError, OSError, ValueError) as exc:
        raise GateQueryError(
            f"GitHub API request failed for {workflow} runs on {sha}: {exc}"
        ) from exc

    runs = payload.get("workflow_runs") if isinstance(payload, dict) else None
    if not isinstance(runs, list):
        raise GateQueryError(f"Unexpected GitHub API response for {workflow}: missing workflow_runs")
    return runs


def select_latest_runs(runs: list) -> dict:
    """Group runs by (head_sha, head_branch) and keep the newest run per group."""
    latest = {}
    for run in runs:
        key = (run.get("head_sha", ""), run.get("head_branch", ""))
        rank = (run.get("created_at") or "", run.get("id") or 0)
        prev = latest.get(key)
        prev_rank = (prev.get("created_at") or "", prev.get("id") or 0) if prev else None
        if prev is None or rank >= prev_rank:
            latest[key] = run
    return latest


def check_workflows(repo: str, sha: str, workflows: list, token: str = None, fetcher=None) -> int:
    """Evaluate all requested workflows for ``sha``. Returns 0 on pass, 1 on failure,
    or 2 on query failure."""
    if fetcher is None:
        fetcher = fetch_workflow_runs

    failures = 0
    for wf in workflows:
        try:
            runs = fetcher(repo, wf, sha, token)
        except GateQueryError as exc:
            print(f"::error::Release gate query failed for workflow {wf}: {exc}")
            return 2

        if not runs:
            print(f"INFO: workflow {wf} has no runs for SHA {sha} (path filter or not triggered); passing.")
            continue

        latest = select_latest_runs(runs)
        wf_ok = True
        for (head_sha, head_branch), run in sorted(latest.items()):
            status = run.get("status")
            conclusion = run.get("conclusion")
            rid = run.get("id")
            url = run.get("html_url", "")
            if status != "completed" or conclusion != "success":
                wf_ok = False
                failures += 1
                print(
                    f"::error::Release gate blocked by workflow {wf}: run id={rid} "
                    f"(branch={head_branch}, sha={head_sha}, created_at={run.get('created_at')}) "
                    f"status={status!r} conclusion={conclusion!r} {url}"
                )
        if wf_ok:
            print(
                f"OK: workflow {wf} passed for SHA {sha} "
                f"({len(latest)} branch group(s), {len(runs)} run(s) inspected)."
            )

    return 1 if failures else 0


def normalize_workflows(raw: list) -> list:
    out = []
    for item in raw or []:
        for part in item.split(","):
            part = part.strip()
            if part and part not in out:
                out.append(part)
    return out


def run_self_test() -> int:
    """Offline unit tests using injected mock fetchers (no network access)."""
    cases = []

    # 1. No runs for SHA -> pass (0).
    cases.append((
        "no runs passes",
        lambda repo, wf, sha, token: [],
        "tok",
        False,
        0,
    ))

    # 2. Completed failure run -> blocked (1).
    cases.append((
        "failed run blocks",
        lambda repo, wf, sha, token: [
            {"id": 1, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T00:00:00Z",
             "status": "completed", "conclusion": "failure"}
        ],
        "tok",
        False,
        1,
    ))

    # 3. Old failure superseded by newer success on same branch -> pass (0).
    cases.append((
        "newer success overrides old failure",
        lambda repo, wf, sha, token: [
            {"id": 1, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T00:00:00Z",
             "status": "completed", "conclusion": "failure"},
            {"id": 2, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T01:00:00Z",
             "status": "completed", "conclusion": "success"},
        ],
        "tok",
        False,
        0,
    ))

    # 4. in_progress run -> blocked (1).
    cases.append((
        "in_progress run blocks",
        lambda repo, wf, sha, token: [
            {"id": 5, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-02T00:00:00Z",
             "status": "in_progress", "conclusion": None}
        ],
        "tok",
        False,
        1,
    ))

    # 5. Two branch groups: main passes, release branch fails -> blocked (1).
    cases.append((
        "one failing branch group blocks",
        lambda repo, wf, sha, token: [
            {"id": 1, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T00:00:00Z",
             "status": "completed", "conclusion": "success"},
            {"id": 2, "head_sha": sha, "head_branch": "miband", "created_at": "2026-01-01T00:00:00Z",
             "status": "completed", "conclusion": "cancelled"},
        ],
        "tok",
        False,
        1,
    ))

    # 6. Older success must NOT override newer failure (ordering sanity).
    cases.append((
        "newer failure overrides old success",
        lambda repo, wf, sha, token: [
            {"id": 9, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T00:00:00Z",
             "status": "completed", "conclusion": "success"},
            {"id": 3, "head_sha": sha, "head_branch": "main", "created_at": "2026-01-01T02:00:00Z",
             "status": "completed", "conclusion": "failure"},
        ],
        "tok",
        False,
        1,
    ))

    # 7. Missing token with --allow-missing-token -> runs unauthenticated and passes.
    cases.append((
        "missing token with --allow-missing-token passes",
        lambda repo, wf, sha, token: [],
        None,
        True,
        0,
    ))

    failed = 0

    # Missing token without --allow-missing-token -> non-zero, fetcher never called.
    def forbidden_fetcher(repo, wf, sha, token):
        raise AssertionError("network fetcher must not be called without token in offline test")

    rc_missing = main(["--repo", "o/r", "--sha", "deadbeef", "--workflows", "driver_htl.yml"],
                      _fetcher=forbidden_fetcher, _env={})
    ok_missing = (rc_missing == 2)
    print(f"{'PASS' if ok_missing else 'FAIL'} self-test [missing token rejected without flag]: "
          f"exit={rc_missing} (expected 2)")
    if not ok_missing:
        failed += 1

    # API failure must fail closed (exit 2), never pass silently.
    def broken_fetcher(repo, wf, sha, token):
        raise GateQueryError("simulated HTTP 403 rate limit (offline mock)")

    rc_api_err = main(["--repo", "o/r", "--sha", "deadbeef", "--workflows", "driver_htl.yml"],
                      _fetcher=broken_fetcher, _env={"GH_TOKEN": "tok"})
    ok_api = (rc_api_err == 2)
    print(f"{'PASS' if ok_api else 'FAIL'} self-test [API error fails closed]: exit={rc_api_err} (expected 2)")
    if not ok_api:
        failed += 1

    for name, fetcher, tok, allow_missing, expected in cases:
        argv = ["--repo", "o/r", "--sha", "deadbeef", "--workflows", "driver_htl.yml"]
        if allow_missing:
            argv.append("--allow-missing-token")
        env = {"GH_TOKEN": tok} if tok else {}
        rc = main(argv, _fetcher=fetcher, _env=env)
        ok = (rc == expected)
        print(f"{'PASS' if ok else 'FAIL'} self-test [{name}]: exit={rc} (expected {expected})")
        if not ok:
            failed += 1

    # Verify HTTP request construction offline by stubbing urllib.request.urlopen.
    captured = {}

    class _FakeResponse:
        def __enter__(self):
            return self

        def __exit__(self, *exc):
            return False

        def read(self):
            return b'{"total_count": 0, "workflow_runs": []}'

    real_urlopen = urllib.request.urlopen

    def fake_urlopen(req, timeout=None):
        captured["url"] = req.full_url
        captured["auth"] = req.get_header("Authorization")
        captured["accept"] = req.get_header("Accept")
        captured["ua"] = req.get_header("User-agent")
        captured["timeout"] = timeout
        return _FakeResponse()

    urllib.request.urlopen = fake_urlopen
    try:
        out = fetch_workflow_runs("JenTsao/AuroraOS", "driver_htl.yml", "abc123", "secret-tok")
    finally:
        urllib.request.urlopen = real_urlopen

    expected_url = (
        "https://api.github.com/repos/JenTsao/AuroraOS/actions/workflows/"
        "driver_htl.yml/runs?head_sha=abc123&per_page=30"
    )
    ok_http = (
        out == []
        and captured.get("url") == expected_url
        and captured.get("auth") == "Bearer secret-tok"
        and captured.get("accept") == "application/vnd.github+json"
        and bool(captured.get("ua"))
    )
    print(f"{'PASS' if ok_http else 'FAIL'} self-test [HTTP request URL and headers]: url={captured.get('url')}")
    if not ok_http:
        failed += 1

    # Multiple workflows: second failing workflow fails overall check.
    multi_calls = []

    def multi_fetcher(repo, wf, sha, token):
        multi_calls.append(wf)
        if wf == "ok.yml":
            return []
        return [{"id": 1, "head_sha": sha, "head_branch": "main",
                 "created_at": "2026-01-01T00:00:00Z", "status": "completed", "conclusion": "failure"}]

    rc_multi = check_workflows("o/r", "deadbeef", ["ok.yml", "bad.yml"], "tok", fetcher=multi_fetcher)
    ok_multi = (rc_multi == 1 and multi_calls == ["ok.yml", "bad.yml"])
    print(f"{'PASS' if ok_multi else 'FAIL'} self-test [multi-workflow failure]: exit={rc_multi}")
    if not ok_multi:
        failed += 1

    if failed:
        print(f"self-test FAILED ({failed} case(s))")
        return 1
    print("All release gate self-tests passed (offline).")
    return 0


def main(argv=None, _fetcher=None, _env=None) -> int:
    parser = argparse.ArgumentParser(description="Verify cross-workflow Actions runs before release.")
    parser.add_argument("--repo", help="owner/repo (defaults to $GITHUB_REPOSITORY)")
    parser.add_argument("--sha", help="commit SHA (defaults to $GITHUB_SHA)")
    parser.add_argument("--workflows", nargs="+", default=["driver_htl.yml"],
                        help="workflow file names to check (space or comma separated; default: driver_htl.yml)")
    parser.add_argument("--token", help="GitHub token (defaults to $GH_TOKEN or $GITHUB_TOKEN)")
    parser.add_argument("--allow-missing-token", action="store_true",
                        help="permit unauthenticated API queries when no token is set (public repos only)")
    parser.add_argument("--self-test", action="store_true", help="run offline self-tests and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        # Self-tests only use injected mock fetchers and explicit _env dicts,
        # so ambient tokens and the real network are never consulted.
        return run_self_test()

    env = os.environ if _env is None else _env
    token = args.token or env.get("GH_TOKEN") or env.get("GITHUB_TOKEN")
    if not token and not args.allow_missing_token:
        print(
            "::error::Release gate requires a GitHub token (--token, GH_TOKEN or GITHUB_TOKEN). "
            "Pass --allow-missing-token explicitly to query unauthenticated."
        )
        return 2

    repo = args.repo or env.get("GITHUB_REPOSITORY")
    sha = args.sha or env.get("GITHUB_SHA")
    if not repo or not sha:
        print("::error::Release gate requires --repo and --sha (or GITHUB_REPOSITORY and GITHUB_SHA).")
        return 2

    workflows = normalize_workflows(args.workflows)
    if not workflows:
        print("::error::Release gate requires at least one workflow name in --workflows.")
        return 2

    return check_workflows(repo, sha, workflows, token, fetcher=_fetcher)


if __name__ == "__main__":
    sys.exit(main())
