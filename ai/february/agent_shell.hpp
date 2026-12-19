/**
 * @file agent_shell.hpp
 * @brief Interactive Shell CLI dispatcher for `ai` and `agent` commands
 *
 * Kept outside apps/shell.cpp to preserve single responsibility and keep
 * Shell stack usage minimal (all large result objects are held in a single
 * static scratch struct guarded by a reentrancy flag, zero heap allocation).
 */
#ifndef AURORA_FEBRUARY_AGENT_SHELL_HPP
#define AURORA_FEBRUARY_AGENT_SHELL_HPP

#include "config.hpp"

#if FEBRUARY_ENABLE_AGENT || FEBRUARY_ENABLE_LLM

#include "agent_runtime.hpp"
#include "llm_client.hpp"
#include "string_util.hpp"
#include <stdint.h>

namespace aurora {
namespace february {

using AgentShellPrintFn = void (*)(const char* text, void* user);

namespace detail {

inline void shell_print_u32(AgentShellPrintFn pr, void* u, uint32_t v) noexcept {
    char buf[16];
    unsigned n = 0;
    if (v == 0) {
        buf[n++] = '0';
    } else {
        char tmp[12];
        unsigned k = 0;
        while (v > 0 && k < sizeof(tmp)) {
            tmp[k++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        }
        while (k > 0) buf[n++] = tmp[--k];
    }
    buf[n] = '\0';
    pr(buf, u);
}

inline void shell_print_hex32(AgentShellPrintFn pr, void* u, uint32_t v) noexcept {
    static const char kHex[] = "0123456789abcdef";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; ++i) {
        buf[2 + i] = kHex[(v >> ((7 - i) * 4)) & 0xFu];
    }
    buf[10] = '\0';
    pr(buf, u);
}

inline const char* skip_spaces(const char* p) noexcept {
    while (p && (*p == ' ' || *p == '\t')) ++p;
    return p;
}

inline const char* next_token(const char* p, char* out, size_t cap) noexcept {
    p = skip_spaces(p);
    size_t i = 0;
    while (p && *p && *p != ' ' && *p != '\t') {
        if (i + 1 < cap) out[i++] = *p;
        ++p;
    }
    if (out && cap > 0) out[i] = '\0';
    return skip_spaces(p);
}

inline bool parse_u32_str(const char* s, uint32_t& out) noexcept {
    if (!s || *s < '0' || *s > '9') return false;
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        const uint32_t d = static_cast<uint32_t>(*s - '0');
        if (v > (0xFFFFFFFFu - d) / 10u) return false;
        v = v * 10u + d;
        ++s;
    }
    if (*s != '\0') return false;
    out = v;
    return true;
}

inline AgentRunResult& shell_run_result_scratch() noexcept {
    static AgentRunResult s_res{};
    return s_res;
}

inline AgentToolResult& shell_tool_result_scratch() noexcept {
    static AgentToolResult s_tres{};
    return s_tres;
}

inline void print_run_result(const AgentRunResult& res, AgentShellPrintFn pr, void* u) noexcept {
    pr("[Agent] status=", u);
    pr(agent_status_str(res.status), u);
    if (res.handled_locally) {
        pr(" (local)", u);
    } else {
        pr(" steps=", u);
        shell_print_u32(pr, u, res.steps_used);
        pr(" tools=", u);
        shell_print_u32(pr, u, res.tool_calls_executed);
    }
    pr("\r\n", u);
    if (res.reply[0]) {
        pr(res.reply, u);
        pr("\r\n", u);
    }
    if (res.status == AgentRunStatus::NeedsConfirmation && res.pending_token != 0) {
        pr("  Pending tool: ", u);
        pr(res.pending_tool, u);
        pr(" args=", u);
        pr(res.pending_args, u);
        pr("\r\n  Run `agent approve ", u);
        shell_print_u32(pr, u, res.pending_token);
        pr("` or `agent deny ", u);
        shell_print_u32(pr, u, res.pending_token);
        pr("`\r\n", u);
    }
}

}  // namespace detail

/**
 * Execute an `ai ...` or `agent ...` command line.
 * Returns true if the command was recognized and handled.
 */
inline bool handle_agent_shell_command(const char* raw_cmd, uint32_t now_ms,
                                       AgentShellPrintFn pr, void* user) noexcept {
    if (!raw_cmd || !pr) return false;
    char cmd[16]{};
    const char* rest = detail::next_token(raw_cmd, cmd, sizeof(cmd));

    // ── `ai ...` ───────────────────────────────────────────────────────────
    if (equals_ci(cmd, "ai")) {
        char sub[24]{};
        const char* after_sub = detail::next_token(rest, sub, sizeof(sub));
        if (!sub[0] || equals_ci(sub, "help")) {
            pr("Usage:\r\n"
               "  ai <prompt>                  - Local February rule or external LLM fallback\r\n"
               "  ai status                    - Show LLM endpoint, key status, and stats\r\n"
               "  ai config <host> <port> <m>  - Configure external OpenAI-compatible gateway\r\n"
               "  ai key <api_key|clear>       - Set or wipe API key (never echoed)\r\n",
               user);
            return true;
        }
        if (equals_ci(sub, "status")) {
            auto& llm = LlmClient::instance();
            const auto& cfg = llm.config();
            char masked[16]{};
            cfg.format_redacted_key(masked, sizeof(masked));
            pr("[LLM] endpoint=http://", user);
            pr(cfg.host, user);
            pr(":", user);
            detail::shell_print_u32(pr, user, cfg.port);
            pr(cfg.path, user);
            pr(" model=", user);
            pr(cfg.model, user);
            pr(" key=", user);
            pr(masked, user);
            pr(" transport=", user);
            pr(llm.has_transport() ? "bound" : "unbound", user);
            pr("\r\n[LLM] req=", user);
            detail::shell_print_u32(pr, user, llm.requests_total());
            pr(" ok=", user);
            detail::shell_print_u32(pr, user, llm.requests_ok());
            pr(" err=", user);
            detail::shell_print_u32(pr, user, llm.requests_err());
            pr(" tokens=", user);
            detail::shell_print_u32(pr, user, llm.total_tokens());
            pr("\r\n", user);
            return true;
        }
        if (equals_ci(sub, "config")) {
            char host[64]{};
            char port_s[12]{};
            char model[48]{};
            const char* p = detail::next_token(after_sub, host, sizeof(host));
            p = detail::next_token(p, port_s, sizeof(port_s));
            (void)detail::next_token(p, model, sizeof(model));
            uint32_t port = 0;
            if (!host[0] || !detail::parse_u32_str(port_s, port) || port == 0 || port > 65535u) {
                pr("Usage: ai config <host> <port> [model]\r\n", user);
                return true;
            }
            auto& llm = LlmClient::instance();
            llm.set_endpoint(host, static_cast<uint16_t>(port));
            if (model[0]) llm.set_model(model);
            pr("[LLM] Configured.\r\n", user);
            return true;
        }
        if (equals_ci(sub, "key")) {
            char key[96]{};
            (void)detail::next_token(after_sub, key, sizeof(key));
            if (!key[0]) {
                pr("Usage: ai key <api_key|clear>\r\n", user);
                return true;
            }
            if (equals_ci(key, "clear")) {
                LlmClient::instance().clear_api_key();
                pr("[LLM] API key wiped.\r\n", user);
            } else {
                LlmClient::instance().set_api_key(key);
                char masked[16]{};
                LlmClient::instance().config().format_redacted_key(masked, sizeof(masked));
                pr("[LLM] API key updated (", user);
                pr(masked, user);
                pr(").\r\n", user);
            }
            return true;
        }

#if FEBRUARY_ENABLE_AGENT
        AgentRunResult& res = detail::shell_run_result_scratch();
        AgentRuntime::instance().ask_assistant(rest, now_ms, res);
        detail::print_run_result(res, pr, user);
#else
        LlmResponse resp{};
        LlmClient::instance().complete_simple("You are February on AuroraOS.", rest, resp);
        if (resp.ok()) {
            pr(resp.content, user);
            pr("\r\n", user);
        } else {
            pr("[LLM] Error: ", user);
            pr(llm_error_str(resp.error), user);
            pr("\r\n", user);
        }
#endif
        return true;
    }

    // ── `agent ...` ────────────────────────────────────────────────────────
    if (equals_ci(cmd, "agent")) {
#if !FEBRUARY_ENABLE_AGENT
        pr("[Agent] Disabled by Kconfig (CONFIG_FEBRUARY_AGENT=n).\r\n", user);
        return true;
#else
        char sub[24]{};
        const char* after_sub = detail::next_token(rest, sub, sizeof(sub));
        auto& rt = AgentRuntime::instance();
        auto& pol = rt.policy();

        if (!sub[0] || equals_ci(sub, "help")) {
            pr("Usage:\r\n"
               "  agent tools                       - List registered system tools\r\n"
               "  agent caps [readonly|service|admin|revoke]\r\n"
               "  agent confirm <on|off>            - Toggle destructive confirmation gate\r\n"
               "  agent exec <tool> [json_args]     - Direct capability-gated tool call\r\n"
               "  agent run <goal>                  - Run ReAct tool-calling Agent loop\r\n"
               "  agent pending                     - List pending confirmation tokens\r\n"
               "  agent approve <token>             - Approve & run pending tool\r\n"
               "  agent deny <token>                - Reject pending tool\r\n"
               "  agent audit                       - Show recent Agent audit log\r\n",
               user);
            return true;
        }

        if (equals_ci(sub, "tools")) {
            const auto& reg = rt.registry();
            pr("TOOL                 RISK         CAPS\r\n", user);
            for (unsigned i = 0; i < reg.count(); ++i) {
                const AgentToolDef* t = reg.at(i);
                if (!t) continue;
                pr(t->name, user);
                pr("\t", user);
                pr(agent_risk_str(t->risk), user);
                pr("\t", user);
                detail::shell_print_hex32(pr, user, t->required_caps);
                pr("\r\n", user);
            }
            return true;
        }

        if (equals_ci(sub, "caps")) {
            char mode[16]{};
            (void)detail::next_token(after_sub, mode, sizeof(mode));
            if (equals_ci(mode, "readonly")) {
                pol.arm(kAgentCapsReadOnly);
            } else if (equals_ci(mode, "service")) {
                pol.arm(kAgentCapsService);
            } else if (equals_ci(mode, "admin")) {
                pol.arm(kAgentCapsSystemAdmin);
            } else if (equals_ci(mode, "revoke")) {
                pol.revoke_all();
            }
            pr("[Agent] caps=", user);
            detail::shell_print_hex32(pr, user, pol.granted_caps());
            pr(" killed=", user);
            pr(pol.killed() ? "yes" : "no", user);
            pr(" confirm=", user);
            pr(pol.require_confirm() ? "on" : "off", user);
            pr("\r\n", user);
            return true;
        }

        if (equals_ci(sub, "confirm")) {
            char v[12]{};
            (void)detail::next_token(after_sub, v, sizeof(v));
            if (equals_ci(v, "on")) {
                pol.set_require_confirm(true);
            } else if (equals_ci(v, "off")) {
                pol.set_require_confirm(false);
            }
            pr("[Agent] confirm=", user);
            pr(pol.require_confirm() ? "on\r\n" : "off\r\n", user);
            return true;
        }

        if (equals_ci(sub, "exec")) {
            char tool_name[32]{};
            const char* json_args = detail::next_token(after_sub, tool_name, sizeof(tool_name));
            if (!tool_name[0]) {
                pr("Usage: agent exec <tool> [json_args]\r\n", user);
                return true;
            }
            AgentToolResult& tres = detail::shell_tool_result_scratch();
            uint32_t tok = 0;
            const AgentDecision dec = rt.invoke_tool(
                tool_name, (json_args && json_args[0]) ? json_args : "{}", now_ms, tres, &tok);
            pr("[Agent] ", user);
            pr(agent_decision_str(dec), user);
            pr(": ", user);
            pr(tres.output, user);
            pr("\r\n", user);
            if (dec == AgentDecision::DenyNeedsConfirm && tok != 0) {
                pr("  Confirm with: agent approve ", user);
                detail::shell_print_u32(pr, user, tok);
                pr("\r\n", user);
            }
            return true;
        }

        if (equals_ci(sub, "run")) {
            if (!after_sub || !after_sub[0]) {
                pr("Usage: agent run <goal>\r\n", user);
                return true;
            }
            AgentRunResult& res = detail::shell_run_result_scratch();
            rt.run_goal(after_sub, now_ms, res);
            detail::print_run_result(res, pr, user);
            return true;
        }

        if (equals_ci(sub, "pending")) {
            unsigned shown = 0;
            for (unsigned i = 0; i < kAgentMaxPending; ++i) {
                PendingApproval pa{};
                if (!pol.pending_at(i, pa)) continue;
                pr("token=", user);
                detail::shell_print_u32(pr, user, pa.token);
                pr(" tool=", user);
                pr(pa.tool_name, user);
                pr(" args=", user);
                pr(pa.args_json, user);
                pr("\r\n", user);
                ++shown;
            }
            if (shown == 0) {
                pr("[Agent] No pending approvals.\r\n", user);
            }
            return true;
        }

        if (equals_ci(sub, "approve")) {
            char tok_s[16]{};
            (void)detail::next_token(after_sub, tok_s, sizeof(tok_s));
            uint32_t tok = 0;
            if (!detail::parse_u32_str(tok_s, tok)) {
                pr("Usage: agent approve <token>\r\n", user);
                return true;
            }
            AgentToolResult& tres = detail::shell_tool_result_scratch();
            const AgentDecision dec = rt.approve(tok, now_ms, tres);
            pr("[Agent] approve -> ", user);
            pr(agent_decision_str(dec), user);
            pr(": ", user);
            pr(tres.output, user);
            pr("\r\n", user);
            return true;
        }

        if (equals_ci(sub, "deny")) {
            char tok_s[16]{};
            (void)detail::next_token(after_sub, tok_s, sizeof(tok_s));
            uint32_t tok = 0;
            if (!detail::parse_u32_str(tok_s, tok)) {
                pr("Usage: agent deny <token>\r\n", user);
                return true;
            }
            const bool ok = rt.deny(tok, now_ms);
            pr(ok ? "[Agent] Token denied and removed.\r\n" : "[Agent] Token not found.\r\n", user);
            return true;
        }

        if (equals_ci(sub, "audit")) {
            const unsigned n = pol.audit_count();
            pr("TS\tTOOL\tDECISION\tRC\r\n", user);
            for (unsigned i = 0; i < n; ++i) {
                AgentAuditEntry e{};
                if (!pol.audit_recent(i, e)) break;
                detail::shell_print_u32(pr, user, e.timestamp_ms);
                pr("\t", user);
                pr(e.tool_name, user);
                pr("\t", user);
                pr(agent_decision_str(e.decision), user);
                pr("\t", user);
                if (e.exec_rc < 0) {
                    pr("-", user);
                    detail::shell_print_u32(pr, user, static_cast<uint32_t>(-e.exec_rc));
                } else {
                    detail::shell_print_u32(pr, user, static_cast<uint32_t>(e.exec_rc));
                }
                pr("\r\n", user);
            }
            return true;
        }

        pr("[Agent] Unknown subcommand. Try `agent help`.\r\n", user);
        return true;
#endif
    }

    return false;
}

}  // namespace february
}  // namespace aurora

#endif  // FEBRUARY_ENABLE_AGENT || FEBRUARY_ENABLE_LLM
#endif  // AURORA_FEBRUARY_AGENT_SHELL_HPP
