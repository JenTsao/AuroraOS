/**
 * @file agent_runtime.hpp
 * @brief Extensible Tool Registry & Bounded ReAct Agent Runtime for February
 *
 * Implements:
 *   - Strategy-pattern AgentToolRegistry (AGENTS.md §9, zero heap)
 *   - Bounded ReAct loop (max FEBRUARY_AGENT_MAX_STEPS) via LlmClient
 *   - Offline direct tool invocation (invoke_tool / approve / deny)
 *   - Local-first hybrid router ask_assistant(): local IntentEngine rules first,
 *     optional escalation to external LLM/Agent on UnknownCommand.
 *
 * Concurrency: never holds FebruaryCrit across transport I/O; uses a crit-
 * guarded busy_ flag to prevent concurrent re-entry into shared message slots.
 */
#ifndef AURORA_FEBRUARY_AGENT_RUNTIME_HPP
#define AURORA_FEBRUARY_AGENT_RUNTIME_HPP

#include "agent_policy.hpp"
#include "config.hpp"
#include "crit.hpp"
#include "february_core.hpp"
#include "json_codec.hpp"
#include "llm_client.hpp"
#include "string_util.hpp"
#include <stdint.h>

namespace aurora {
namespace february {

struct AgentToolResult {
    bool    ok          = false;
    int32_t code        = 0;
    char    output[256] = {};

    void clear() noexcept {
        ok = false;
        code = 0;
        output[0] = '\0';
    }

    void set_ok(const char* text, int32_t rc = 0) noexcept {
        ok = true;
        code = rc;
        copy_cstr(output, sizeof(output), text ? text : "ok");
    }

    void set_err(const char* text, int32_t rc = -1) noexcept {
        ok = false;
        code = rc;
        copy_cstr(output, sizeof(output), text ? text : "error");
    }
};

using AgentToolFn = bool (*)(const char* args_json, AgentToolResult& out, void* user);

struct AgentToolDef {
    const char*    name          = nullptr;
    const char*    description   = nullptr;
    const char*    params_json   = nullptr;
    uint32_t       required_caps = 0;
    AgentRiskLevel risk          = AgentRiskLevel::Safe;
    AgentToolFn    handler       = nullptr;
    void*          user          = nullptr;
};

#if FEBRUARY_ENABLE_AGENT

class AgentToolRegistry {
public:
    static constexpr unsigned kMaxTools = FEBRUARY_AGENT_MAX_TOOLS;

    constexpr AgentToolRegistry() noexcept = default;

    void clear() noexcept {
        count_ = 0;
        for (unsigned i = 0; i < kMaxTools; ++i) {
            tools_[i] = AgentToolDef{};
        }
    }

    bool register_tool(const AgentToolDef& def) noexcept {
        if (!def.name || !def.name[0] || !def.handler) {
            return false;
        }
        // Update in-place if a tool with the same name is already registered.
        for (unsigned i = 0; i < count_; ++i) {
            if (equals_ci(tools_[i].name, def.name)) {
                tools_[i] = def;
                return true;
            }
        }
        if (count_ >= kMaxTools) {
            return false;
        }
        tools_[count_++] = def;
        return true;
    }

    bool unregister_tool(const char* name) noexcept {
        if (!name || !name[0]) return false;
        for (unsigned i = 0; i < count_; ++i) {
            if (equals_ci(tools_[i].name, name)) {
                for (unsigned j = i + 1; j < count_; ++j) {
                    tools_[j - 1] = tools_[j];
                }
                tools_[--count_] = AgentToolDef{};
                return true;
            }
        }
        return false;
    }

    const AgentToolDef* find(const char* name) const noexcept {
        if (!name || !name[0]) return nullptr;
        for (unsigned i = 0; i < count_; ++i) {
            if (equals_ci(tools_[i].name, name)) {
                return &tools_[i];
            }
        }
        return nullptr;
    }

    [[nodiscard]] unsigned count() const noexcept { return count_; }

    const AgentToolDef* at(unsigned i) const noexcept {
        return (i < count_) ? &tools_[i] : nullptr;
    }

private:
    AgentToolDef tools_[kMaxTools]{};
    unsigned     count_ = 0;
};

enum class AgentRunStatus : uint8_t {
    Completed = 0,
    NeedsConfirmation,
    MaxStepsReached,
    LlmFailed,
    ToolDenied,
    EmptyInput,
    Killed,
    Busy
};

inline const char* agent_status_str(AgentRunStatus s) noexcept {
    switch (s) {
    case AgentRunStatus::Completed:         return "completed";
    case AgentRunStatus::NeedsConfirmation: return "needs_confirmation";
    case AgentRunStatus::MaxStepsReached:   return "max_steps_reached";
    case AgentRunStatus::LlmFailed:         return "llm_failed";
    case AgentRunStatus::ToolDenied:        return "tool_denied";
    case AgentRunStatus::EmptyInput:        return "empty_input";
    case AgentRunStatus::Killed:            return "killed";
    case AgentRunStatus::Busy:              return "busy";
    default:                                return "unknown";
    }
}

struct AgentRunResult {
    AgentRunStatus status              = AgentRunStatus::Completed;
    LlmError       llm_error           = LlmError::Ok;
    unsigned       steps_used          = 0;
    unsigned       tool_calls_executed = 0;
    uint32_t       pending_token       = 0;
    bool           handled_locally     = false;
    char           pending_tool[32]    = {};
    char           pending_args[kLlmToolArgsMax] = {};
    char           reply[kLlmReplyContentMax]    = {};

    void clear() noexcept {
        status = AgentRunStatus::Completed;
        llm_error = LlmError::Ok;
        steps_used = 0;
        tool_calls_executed = 0;
        pending_token = 0;
        handled_locally = false;
        pending_tool[0] = '\0';
        pending_args[0] = '\0';
        reply[0] = '\0';
    }
};

class AgentRuntime {
public:
    static constexpr unsigned kMaxSteps = FEBRUARY_AGENT_MAX_STEPS;
    static constexpr unsigned kMaxMsgs  = 2u + kMaxSteps * 2u;

    static AgentRuntime& instance() noexcept;

    void reset() noexcept {
        {
            FebruaryCrit::Guard g;
            busy_ = false;
            max_steps_ = kMaxSteps;
            system_prompt_[0] = '\0';
        }
        policy_.reset();
        registry_.clear();
        set_default_system_prompt();
    }

    AgentPolicy& policy() noexcept { return policy_; }
    const AgentPolicy& policy() const noexcept { return policy_; }

    AgentToolRegistry& registry() noexcept { return registry_; }
    const AgentToolRegistry& registry() const noexcept { return registry_; }

    void set_system_prompt(const char* prompt) noexcept {
        copy_cstr(system_prompt_, sizeof(system_prompt_),
                  (prompt && prompt[0]) ? prompt : kDefaultSystemPrompt);
    }

    const char* system_prompt() const noexcept {
        return system_prompt_[0] ? system_prompt_ : kDefaultSystemPrompt;
    }

    void set_max_steps(unsigned steps) noexcept {
        if (steps == 0) steps = 1;
        if (steps > kMaxSteps) steps = kMaxSteps;
        max_steps_ = steps;
    }
    [[nodiscard]] unsigned max_steps() const noexcept { return max_steps_; }

    /**
     * Direct capability-gated tool invocation (usable offline from Shell/apps
     * without an external LLM).
     */
    AgentDecision invoke_tool(const char* name, const char* args_json,
                              uint32_t now_ms, AgentToolResult& out,
                              uint32_t* out_pending_token = nullptr) noexcept {
        out.clear();
        if (out_pending_token) *out_pending_token = 0u;
        const char* safe_args = (args_json && args_json[0]) ? args_json : "{}";

        const AgentToolDef* tool = registry_.find(name);
        if (!tool) {
            policy_.record_audit(now_ms, name ? name : "", 0u,
                                 AgentDecision::DenyUnknownTool, -1, safe_args);
            out.set_err("unknown tool", -1);
            return AgentDecision::DenyUnknownTool;
        }

        uint32_t tok = 0;
        const AgentDecision dec = policy_.authorize(
            tool->name, safe_args, tool->required_caps, tool->risk, now_ms, &tok);
        if (dec != AgentDecision::Allow) {
            if (out_pending_token) *out_pending_token = tok;
            policy_.record_audit(now_ms, tool->name, tool->required_caps, dec, -1, safe_args);
            if (dec == AgentDecision::DenyNeedsConfirm) {
                out.set_err("confirmation required", -2);
            } else {
                out.set_err(agent_decision_str(dec), -3);
            }
            return dec;
        }

        const bool ok = tool->handler(safe_args, out, tool->user);
        if (!ok && out.code == 0) {
            out.code = -1;
        }
        policy_.record_audit(now_ms, tool->name, tool->required_caps,
                             AgentDecision::Allow, out.ok ? 0 : out.code, safe_args);
        return AgentDecision::Allow;
    }

    /** Approve and execute a pending high-privilege confirmation token. */
    AgentDecision approve(uint32_t token, uint32_t now_ms, AgentToolResult& out) noexcept {
        out.clear();
        PendingApproval approved{};
        const AgentDecision dec = policy_.consume_approval(token, now_ms, approved);
        if (dec != AgentDecision::Allow) {
            policy_.record_audit(now_ms, "approve", 0u, dec, -1, "");
            out.set_err(agent_decision_str(dec), -1);
            return dec;
        }

        const AgentToolDef* tool = registry_.find(approved.tool_name);
        if (!tool) {
            policy_.record_audit(now_ms, approved.tool_name, approved.required_caps,
                                 AgentDecision::DenyUnknownTool, -1, approved.args_json);
            out.set_err("tool unregistered before approval", -1);
            return AgentDecision::DenyUnknownTool;
        }

        const bool ok = tool->handler(approved.args_json, out, tool->user);
        if (!ok && out.code == 0) {
            out.code = -1;
        }
        policy_.record_audit(now_ms, tool->name, tool->required_caps,
                             AgentDecision::Allow, out.ok ? 0 : out.code, approved.args_json);
        return AgentDecision::Allow;
    }

    /** Explicitly reject/cancel a pending confirmation token. */
    bool deny(uint32_t token, uint32_t now_ms) noexcept {
        PendingApproval cancelled{};
        if (!policy_.cancel_approval(token, &cancelled)) {
            return false;
        }
        policy_.record_audit(now_ms, cancelled.tool_name, cancelled.required_caps,
                             AgentDecision::DenyInvalidToken, -1, "operator_denied");
        return true;
    }

    /**
     * Bounded ReAct loop: Goal -> LLM -> (Policy Check -> Tool Execution -> Observation)* -> Reply.
     * Must run in task context (never ISR/idle fast path).
     */
    AgentRunStatus run_goal(const char* goal, uint32_t now_ms, AgentRunResult& out) noexcept {
        out.clear();
        if (!goal || !goal[0]) {
            out.status = AgentRunStatus::EmptyInput;
            return out.status;
        }
        if (policy_.killed()) {
            out.status = AgentRunStatus::Killed;
            copy_cstr(out.reply, sizeof(out.reply), "Agent revoked (kill-switch active).");
            return out.status;
        }

        {
            FebruaryCrit::Guard g;
            if (busy_) {
                out.status = AgentRunStatus::Busy;
                return out.status;
            }
            busy_ = true;
        }

        const AgentRunStatus st = run_goal_unlocked(goal, now_ms, out);

        {
            FebruaryCrit::Guard g;
            busy_ = false;
        }
        return st;
    }

    /**
     * Local-first hybrid assistant entry:
     *   1. Try deterministic February IntentEngine local rules (zero latency).
     *   2. If UnknownCommand and external LLM is configured, escalate to run_goal().
     */
    AgentRunStatus ask_assistant(const char* utterance, uint32_t now_ms,
                                 AgentRunResult& out) noexcept {
        out.clear();
        if (!utterance || !utterance[0]) {
            out.status = AgentRunStatus::EmptyInput;
            return out.status;
        }

        auto& core = FebruaryCore::instance();
        if (!core.ready()) {
            core.init();
        }
        const Intent local_in = IntentEngine::instance().parse_text(utterance, now_ms);
        if (local_in.type != IntentType::UnknownCommand) {
            core.process_events();
            out.handled_locally = true;
            out.status = AgentRunStatus::Completed;
            const char* spoken = core.memory().last_speak();
            copy_cstr(out.reply, sizeof(out.reply),
                      (spoken && spoken[0]) ? spoken : "Handled locally.");
            return out.status;
        }

        // Drain the UnknownCommand event cleanly without spamming speak if LLM takes over.
#if FEBRUARY_ENABLE_LLM && FEBRUARY_ENABLE_LLM_FALLBACK
        if (LlmClient::instance().has_transport() && !policy_.killed()) {
            return run_goal(utterance, now_ms, out);
        }
#endif
        core.process_events();
        out.handled_locally = true;
        out.status = AgentRunStatus::Completed;
        const char* spoken = core.memory().last_speak();
        copy_cstr(out.reply, sizeof(out.reply),
                  (spoken && spoken[0]) ? spoken : "Unknown command (no LLM transport bound).");
        return out.status;
    }

private:
    static constexpr const char* kDefaultSystemPrompt =
        "You are February, the AuroraOS privileged system Agent. "
        "Use registered tools accurately, respect capability limits, and keep replies concise.";

    constexpr AgentRuntime() noexcept = default;
    static AgentRuntime storage_;

    void set_default_system_prompt() noexcept {
        copy_cstr(system_prompt_, sizeof(system_prompt_), kDefaultSystemPrompt);
    }

    unsigned build_tool_schemas(LlmToolSchema* dst, unsigned cap) const noexcept {
        // Least-privilege advertisement: only expose tools covered by the
        // current granted capability mask. Execution still re-checks
        // policy_.authorize() fail-closed so prompt-injected calls to
        // unadvertised tools (e.g. task_kill) are always caught and audited.
        const uint32_t caps = policy_.granted_caps();
        const unsigned n = registry_.count();
        unsigned out_n = 0;
        for (unsigned i = 0; i < n && out_n < cap; ++i) {
            const AgentToolDef* t = registry_.at(i);
            if (!t || !t->name) continue;
            if ((caps & t->required_caps) != t->required_caps) continue;
            dst[out_n].name = t->name;
            dst[out_n].description = t->description;
            dst[out_n].params_json = t->params_json;
            ++out_n;
        }
        return out_n;
    }

    AgentRunStatus run_goal_unlocked(const char* goal, uint32_t now_ms,
                                     AgentRunResult& out) noexcept {
        unsigned msg_count = 0;
        msgs_[msg_count].clear();
        msgs_[msg_count].role = LlmRole::System;
        copy_cstr(msgs_[msg_count].content, sizeof(msgs_[msg_count].content), system_prompt());
        ++msg_count;

        msgs_[msg_count].clear();
        msgs_[msg_count].role = LlmRole::User;
        copy_cstr(msgs_[msg_count].content, sizeof(msgs_[msg_count].content), goal);
        ++msg_count;

        const unsigned schema_count = build_tool_schemas(schemas_, AgentToolRegistry::kMaxTools);
        const unsigned limit = (max_steps_ > 0 && max_steps_ <= kMaxSteps) ? max_steps_ : kMaxSteps;

        for (unsigned step = 0; step < limit; ++step) {
            out.steps_used = step + 1u;

            LlmResponse resp{};
            const LlmError err = LlmClient::instance().chat(
                msgs_, msg_count,
                schema_count ? schemas_ : nullptr, schema_count,
                resp);
            if (err != LlmError::Ok) {
                out.llm_error = err;
                out.status = AgentRunStatus::LlmFailed;
                if (resp.content[0]) {
                    copy_cstr(out.reply, sizeof(out.reply), resp.content);
                } else {
                    copy_cstr(out.reply, sizeof(out.reply), llm_error_str(err));
                }
                return out.status;
            }

            if (resp.tool_call_count == 0) {
                copy_cstr(out.reply, sizeof(out.reply), resp.content);
                out.status = AgentRunStatus::Completed;
                return out.status;
            }

            // Record assistant message with tool_calls (if room remains).
            if (msg_count < kMaxMsgs) {
                LlmMessage& am = msgs_[msg_count++];
                am.clear();
                am.role = LlmRole::Assistant;
                copy_cstr(am.content, sizeof(am.content), resp.content);
                am.tool_call_count = resp.tool_call_count;
                for (unsigned k = 0; k < resp.tool_call_count && k < kLlmMaxToolCalls; ++k) {
                    am.tool_calls[k] = resp.tool_calls[k];
                }
            }

            // Execute each requested tool through the capability + confirmation policy gate.
            for (unsigned k = 0; k < resp.tool_call_count && k < kLlmMaxToolCalls; ++k) {
                const LlmToolCall& tc = resp.tool_calls[k];
                AgentToolResult tres{};
                uint32_t pend_tok = 0;
                const AgentDecision dec = invoke_tool(
                    tc.name, tc.arguments, now_ms, tres, &pend_tok);

                if (dec == AgentDecision::DenyNeedsConfirm) {
                    out.status = AgentRunStatus::NeedsConfirmation;
                    out.pending_token = pend_tok;
                    copy_cstr(out.pending_tool, sizeof(out.pending_tool), tc.name);
                    copy_cstr(out.pending_args, sizeof(out.pending_args), tc.arguments);
                    copy_cstr(out.reply, sizeof(out.reply),
                              "High-privilege tool requires operator confirmation.");
                    return out.status;
                }

                if (dec == AgentDecision::Allow) {
                    ++out.tool_calls_executed;
                }

                if (msg_count < kMaxMsgs) {
                    LlmMessage& tm = msgs_[msg_count++];
                    tm.clear();
                    tm.role = LlmRole::Tool;
                    copy_cstr(tm.tool_call_id, sizeof(tm.tool_call_id),
                              tc.id[0] ? tc.id : "call_0");
                    copy_cstr(tm.name, sizeof(tm.name), tc.name);
                    if (dec != AgentDecision::Allow) {
                        JsonWriter w(tm.content, sizeof(tm.content));
                        w.begin_obj();
                        w.key("ok"); w.boolean(false);
                        w.key("decision"); w.str(agent_decision_str(dec));
                        w.key("error"); w.str(tres.output);
                        w.end_obj();
                    } else {
                        copy_cstr(tm.content, sizeof(tm.content), tres.output);
                    }
                }
            }
        }

        out.status = AgentRunStatus::MaxStepsReached;
        copy_cstr(out.reply, sizeof(out.reply), "Agent reached max reasoning steps.");
        return out.status;
    }

    AgentPolicy       policy_{};
    AgentToolRegistry registry_{};
    LlmMessage        msgs_[kMaxMsgs]{};
    LlmToolSchema     schemas_[AgentToolRegistry::kMaxTools]{};
    char              system_prompt_[kLlmMsgContentMax]{};
    unsigned          max_steps_ = kMaxSteps;
    bool              busy_      = false;
};

inline AgentRuntime AgentRuntime::storage_{};

inline AgentRuntime& AgentRuntime::instance() noexcept {
    return storage_;
}

#endif  // FEBRUARY_ENABLE_AGENT

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_AGENT_RUNTIME_HPP
