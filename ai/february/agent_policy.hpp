/**
 * @file agent_policy.hpp
 * @brief Capability bitmask, two-phase confirmation gate, and audit ring for February Agent
 *
 * Security contract (AGENTS.md §20):
 *   - Every tool invocation MUST pass capability mask validation + optional
 *     kernel CSpace check; no caller is implicitly trusted.
 *   - Destructive operations (task_kill, vfs_write, fw_control, sys_reboot)
 *     require an explicit one-shot confirmation token when require_confirm=true.
 *   - Every allow/deny/execution decision is logged to a bounded audit ring and
 *     forwarded to the kernel AuditEngine sink when bound.
 *   - Emergency kill-switch revoke_all() immediately drops all granted authority.
 */
#ifndef AURORA_FEBRUARY_AGENT_POLICY_HPP
#define AURORA_FEBRUARY_AGENT_POLICY_HPP

#include "config.hpp"
#include "crit.hpp"
#include "llm_types.hpp"
#include "string_util.hpp"
#include <stdint.h>

namespace aurora {
namespace february {

enum class AgentCap : uint32_t {
    None          = 0u,

    // Tier 1: Read-only inspection & telemetry
    SysInfo       = 1u << 0,
    TaskRead      = 1u << 1,
    MemRead       = 1u << 2,
    VfsRead       = 1u << 3,
    NetRead       = 1u << 4,
    AuditRead     = 1u << 5,

    // Tier 2: Service & UX control
    Notify        = 1u << 8,
    DndControl    = 1u << 9,
    PowerControl  = 1u << 10,
    AppLifecycle  = 1u << 11,
    SoftBusSend   = 1u << 12,

    // Tier 3: High-privilege system administration
    TaskAdmin     = 1u << 16,
    VfsWrite      = 1u << 17,
    FirewallAdmin = 1u << 18,
    CapInspect    = 1u << 19,
    SystemReboot  = 1u << 20,
    ShellExec     = 1u << 21
};

constexpr uint32_t agent_cap_bit(AgentCap c) noexcept {
    return static_cast<uint32_t>(c);
}

constexpr uint32_t kAgentCapsReadOnly =
    agent_cap_bit(AgentCap::SysInfo) |
    agent_cap_bit(AgentCap::TaskRead) |
    agent_cap_bit(AgentCap::MemRead) |
    agent_cap_bit(AgentCap::VfsRead) |
    agent_cap_bit(AgentCap::NetRead) |
    agent_cap_bit(AgentCap::AuditRead) |
    agent_cap_bit(AgentCap::CapInspect);

constexpr uint32_t kAgentCapsService =
    kAgentCapsReadOnly |
    agent_cap_bit(AgentCap::Notify) |
    agent_cap_bit(AgentCap::DndControl) |
    agent_cap_bit(AgentCap::PowerControl) |
    agent_cap_bit(AgentCap::AppLifecycle) |
    agent_cap_bit(AgentCap::SoftBusSend);

constexpr uint32_t kAgentCapsSystemAdmin =
    kAgentCapsService |
    agent_cap_bit(AgentCap::TaskAdmin) |
    agent_cap_bit(AgentCap::VfsWrite) |
    agent_cap_bit(AgentCap::FirewallAdmin) |
    agent_cap_bit(AgentCap::SystemReboot) |
    agent_cap_bit(AgentCap::ShellExec);

enum class AgentRiskLevel : uint8_t {
    Safe = 0,
    Moderate,
    Destructive
};

inline const char* agent_risk_str(AgentRiskLevel r) noexcept {
    switch (r) {
    case AgentRiskLevel::Safe:        return "safe";
    case AgentRiskLevel::Moderate:    return "moderate";
    case AgentRiskLevel::Destructive: return "destructive";
    default:                          return "unknown";
    }
}

enum class AgentDecision : uint8_t {
    Allow = 0,
    DenyMissingCap,
    DenyRevoked,
    DenyNeedsConfirm,
    DenyInvalidToken,
    DenyExpiredToken,
    DenyCspaceCheck,
    DenyUnknownTool
};

inline const char* agent_decision_str(AgentDecision d) noexcept {
    switch (d) {
    case AgentDecision::Allow:            return "ALLOW";
    case AgentDecision::DenyMissingCap:   return "DENY_CAP";
    case AgentDecision::DenyRevoked:      return "DENY_REVOKED";
    case AgentDecision::DenyNeedsConfirm: return "NEEDS_CONFIRM";
    case AgentDecision::DenyInvalidToken: return "DENY_TOKEN";
    case AgentDecision::DenyExpiredToken: return "DENY_EXPIRED";
    case AgentDecision::DenyCspaceCheck:  return "DENY_CSPACE";
    case AgentDecision::DenyUnknownTool:  return "DENY_UNKNOWN";
    default:                              return "DENY";
    }
}

constexpr unsigned kAgentMaxPending = 4;
constexpr uint32_t kAgentDefaultConfirmTtlMs = 60000u;

struct PendingApproval {
    uint32_t       token         = 0;
    uint32_t       created_ms    = 0;
    uint32_t       ttl_ms        = kAgentDefaultConfirmTtlMs;
    uint32_t       required_caps = 0;
    AgentRiskLevel risk          = AgentRiskLevel::Destructive;
    bool           active        = false;
    char           tool_name[32] = {};
    char           args_json[kLlmToolArgsMax] = {};

    void clear() noexcept {
        token = 0;
        created_ms = 0;
        ttl_ms = kAgentDefaultConfirmTtlMs;
        required_caps = 0;
        risk = AgentRiskLevel::Destructive;
        active = false;
        tool_name[0] = '\0';
        args_json[0] = '\0';
    }
};

struct AgentAuditEntry {
    uint32_t      timestamp_ms  = 0;
    uint32_t      required_caps = 0;
    AgentDecision decision      = AgentDecision::Allow;
    int32_t       exec_rc       = 0;
    char          tool_name[24] = {};
    char          args_preview[48] = {};
};

using AgentCspaceCheckFn = bool (*)(uint32_t required_caps, void* user);
using AgentConfirmFn     = bool (*)(const char* tool_name, const char* args_json,
                                    AgentRiskLevel risk, void* user);
using AgentAuditSinkFn   = void (*)(const AgentAuditEntry& entry, void* user);

class AgentPolicy {
public:
    static constexpr unsigned kAuditDepth = FEBRUARY_AGENT_AUDIT_DEPTH;

    constexpr AgentPolicy() noexcept = default;

    void reset() noexcept {
        FebruaryCrit::Guard g;
        granted_caps_ = kAgentCapsReadOnly;
        killed_ = false;
        require_confirm_ = (FEBRUARY_AGENT_REQUIRE_CONFIRM != 0);
        confirm_ttl_ms_ = kAgentDefaultConfirmTtlMs;
        token_nonce_ = 1u;
        audit_head_ = 0;
        audit_count_ = 0;
        audit_total_ = 0;
        cspace_check_ = nullptr;
        cspace_user_ = nullptr;
        confirm_cb_ = nullptr;
        confirm_user_ = nullptr;
        audit_sink_ = nullptr;
        audit_user_ = nullptr;
        for (unsigned i = 0; i < kAgentMaxPending; ++i) {
            pending_[i].clear();
        }
        for (unsigned i = 0; i < kAuditDepth; ++i) {
            audit_ring_[i] = AgentAuditEntry{};
        }
    }

    /** Grant additional capability bits (requires policy not in killed state). */
    bool grant_caps(uint32_t mask) noexcept {
        FebruaryCrit::Guard g;
        if (killed_) return false;
        granted_caps_ |= mask;
        return true;
    }

    /** Replace granted capability mask explicitly (least-privilege setup). */
    bool set_caps(uint32_t mask) noexcept {
        FebruaryCrit::Guard g;
        if (killed_) return false;
        granted_caps_ = mask;
        return true;
    }

    /** Revoke specific capability bits. */
    void revoke_caps(uint32_t mask) noexcept {
        FebruaryCrit::Guard g;
        granted_caps_ &= ~mask;
    }

    /** Emergency kill-switch: immediately drop all privileges & pending approvals. */
    void revoke_all() noexcept {
        FebruaryCrit::Guard g;
        killed_ = true;
        granted_caps_ = 0u;
        for (unsigned i = 0; i < kAgentMaxPending; ++i) {
            pending_[i].clear();
        }
    }

    /** Explicitly re-arm after revoke_all() with an initial capability mask. */
    void arm(uint32_t initial_caps = kAgentCapsReadOnly) noexcept {
        FebruaryCrit::Guard g;
        killed_ = false;
        granted_caps_ = initial_caps;
    }

    [[nodiscard]] bool killed() const noexcept { return killed_; }
    [[nodiscard]] uint32_t granted_caps() const noexcept { return granted_caps_; }

    void set_require_confirm(bool enable) noexcept {
        FebruaryCrit::Guard g;
        require_confirm_ = enable;
    }
    [[nodiscard]] bool require_confirm() const noexcept { return require_confirm_; }

    void set_confirm_ttl_ms(uint32_t ttl_ms) noexcept {
        FebruaryCrit::Guard g;
        confirm_ttl_ms_ = ttl_ms ? ttl_ms : kAgentDefaultConfirmTtlMs;
    }

    void set_cspace_check(AgentCspaceCheckFn fn, void* user = nullptr) noexcept {
        FebruaryCrit::Guard g;
        cspace_check_ = fn;
        cspace_user_ = user;
    }

    void set_confirm_callback(AgentConfirmFn fn, void* user = nullptr) noexcept {
        FebruaryCrit::Guard g;
        confirm_cb_ = fn;
        confirm_user_ = user;
    }

    void set_audit_sink(AgentAuditSinkFn fn, void* user = nullptr) noexcept {
        FebruaryCrit::Guard g;
        audit_sink_ = fn;
        audit_user_ = user;
    }

    /**
     * Authorize a tool invocation.
     * - Checks kill-switch, AgentCap bitmask, optional CSpace hook, and
     *   destructive confirmation gate.
     * - If DenyNeedsConfirm is returned, writes a one-shot token into *out_token.
     */
    AgentDecision authorize(const char* tool_name, const char* args_json,
                            uint32_t required_caps, AgentRiskLevel risk,
                            uint32_t now_ms, uint32_t* out_token = nullptr) noexcept {
        if (out_token) *out_token = 0u;

        AgentCspaceCheckFn cspace_fn = nullptr;
        void* cspace_u = nullptr;
        AgentConfirmFn confirm_fn = nullptr;
        void* confirm_u = nullptr;
        bool need_confirm = false;

        {
            FebruaryCrit::Guard g;
            if (killed_) {
                return AgentDecision::DenyRevoked;
            }
            if ((granted_caps_ & required_caps) != required_caps) {
                return AgentDecision::DenyMissingCap;
            }
            cspace_fn = cspace_check_;
            cspace_u = cspace_user_;
            need_confirm = require_confirm_ && (risk == AgentRiskLevel::Destructive);
            confirm_fn = confirm_cb_;
            confirm_u = confirm_user_;
        }

        // Invoke optional kernel CSpace verifier outside critical section.
        if (cspace_fn && !cspace_fn(required_caps, cspace_u)) {
            return AgentDecision::DenyCspaceCheck;
        }

        if (need_confirm) {
            if (confirm_fn) {
                if (confirm_fn(tool_name ? tool_name : "",
                               args_json ? args_json : "{}", risk, confirm_u)) {
                    return AgentDecision::Allow;
                }
                return AgentDecision::DenyNeedsConfirm;
            }

            const uint32_t tok = create_pending(tool_name, args_json, required_caps, risk, now_ms);
            if (out_token) *out_token = tok;
            return AgentDecision::DenyNeedsConfirm;
        }

        return AgentDecision::Allow;
    }

    /**
     * Consume a one-shot confirmation token, re-verifying kill-switch, TTL,
     * granted_caps, and optional CSpace hook before allowing execution.
     */
    AgentDecision consume_approval(uint32_t token, uint32_t now_ms,
                                   PendingApproval& out_approved) noexcept {
        out_approved.clear();
        if (token == 0u) {
            return AgentDecision::DenyInvalidToken;
        }

        AgentCspaceCheckFn cspace_fn = nullptr;
        void* cspace_u = nullptr;
        PendingApproval snap{};

        {
            FebruaryCrit::Guard g;
            if (killed_) {
                return AgentDecision::DenyRevoked;
            }
            int idx = -1;
            for (unsigned i = 0; i < kAgentMaxPending; ++i) {
                if (pending_[i].active && pending_[i].token == token) {
                    idx = static_cast<int>(i);
                    break;
                }
            }
            if (idx < 0) {
                return AgentDecision::DenyInvalidToken;
            }
            snap = pending_[idx];
            // Consume one-shot immediately so it cannot be replayed.
            pending_[idx].clear();

            // Wrap-safe modular elapsed time check.
            const uint32_t elapsed = static_cast<uint32_t>(now_ms - snap.created_ms);
            if (elapsed > snap.ttl_ms) {
                return AgentDecision::DenyExpiredToken;
            }
            if ((granted_caps_ & snap.required_caps) != snap.required_caps) {
                return AgentDecision::DenyMissingCap;
            }
            cspace_fn = cspace_check_;
            cspace_u = cspace_user_;
        }

        if (cspace_fn && !cspace_fn(snap.required_caps, cspace_u)) {
            return AgentDecision::DenyCspaceCheck;
        }

        out_approved = snap;
        return AgentDecision::Allow;
    }

    bool cancel_approval(uint32_t token, PendingApproval* out_cancelled = nullptr) noexcept {
        if (token == 0u) return false;
        FebruaryCrit::Guard g;
        for (unsigned i = 0; i < kAgentMaxPending; ++i) {
            if (pending_[i].active && pending_[i].token == token) {
                if (out_cancelled) *out_cancelled = pending_[i];
                pending_[i].clear();
                return true;
            }
        }
        return false;
    }

    unsigned pending_count() const noexcept {
        FebruaryCrit::Guard g;
        unsigned n = 0;
        for (unsigned i = 0; i < kAgentMaxPending; ++i) {
            if (pending_[i].active) ++n;
        }
        return n;
    }

    bool pending_at(unsigned idx, PendingApproval& out) const noexcept {
        FebruaryCrit::Guard g;
        if (idx >= kAgentMaxPending || !pending_[idx].active) {
            out.clear();
            return false;
        }
        out = pending_[idx];
        return true;
    }

    void record_audit(uint32_t now_ms, const char* tool_name, uint32_t required_caps,
                      AgentDecision decision, int32_t exec_rc,
                      const char* args_json) noexcept {
        AgentAuditEntry entry{};
        entry.timestamp_ms = now_ms;
        entry.required_caps = required_caps;
        entry.decision = decision;
        entry.exec_rc = exec_rc;
        copy_cstr(entry.tool_name, sizeof(entry.tool_name), tool_name ? tool_name : "");
        copy_cstr(entry.args_preview, sizeof(entry.args_preview), args_json ? args_json : "");

        AgentAuditSinkFn sink = nullptr;
        void* sink_u = nullptr;
        {
            FebruaryCrit::Guard g;
            audit_ring_[audit_head_] = entry;
            audit_head_ = (audit_head_ + 1u) % kAuditDepth;
            if (audit_count_ < kAuditDepth) {
                ++audit_count_;
            }
            ++audit_total_;
            sink = audit_sink_;
            sink_u = audit_user_;
        }
        if (sink) {
            sink(entry, sink_u);
        }
    }

    [[nodiscard]] unsigned audit_count() const noexcept { return audit_count_; }
    [[nodiscard]] uint32_t audit_total() const noexcept { return audit_total_; }

    /** depth = 0 is most recent audit entry. */
    bool audit_recent(unsigned depth, AgentAuditEntry& out) const noexcept {
        FebruaryCrit::Guard g;
        if (depth >= audit_count_) return false;
        const unsigned idx = (audit_head_ + kAuditDepth - 1u - depth) % kAuditDepth;
        out = audit_ring_[idx];
        return true;
    }

private:
    static uint32_t mix_token(uint32_t nonce, uint32_t now_ms,
                              const char* tool, const char* args) noexcept {
        uint32_t h = 2166136261u ^ nonce ^ (now_ms * 2654435761u);
        if (tool) {
            for (unsigned i = 0; tool[i]; ++i) {
                h ^= static_cast<uint8_t>(tool[i]);
                h *= 16777619u;
            }
        }
        if (args) {
            for (unsigned i = 0; args[i] && i < 64u; ++i) {
                h ^= static_cast<uint8_t>(args[i]);
                h *= 16777619u;
            }
        }
        h &= 0x00FFFFFFu;  // compact 1..16777215 decimal token for easy shell entry
        return (h == 0u) ? 1u : h;
    }

    uint32_t create_pending(const char* tool_name, const char* args_json,
                            uint32_t required_caps, AgentRiskLevel risk,
                            uint32_t now_ms) noexcept {
        FebruaryCrit::Guard g;
        unsigned slot = 0;
        bool found = false;
        for (unsigned i = 0; i < kAgentMaxPending; ++i) {
            if (!pending_[i].active) {
                slot = i;
                found = true;
                break;
            }
        }
        if (!found) {
            // Evict oldest pending approval (wrap-safe age comparison).
            uint32_t max_age = 0;
            for (unsigned i = 0; i < kAgentMaxPending; ++i) {
                const uint32_t age = static_cast<uint32_t>(now_ms - pending_[i].created_ms);
                if (age >= max_age) {
                    max_age = age;
                    slot = i;
                }
            }
        }
        const uint32_t tok = mix_token(++token_nonce_, now_ms, tool_name, args_json);
        PendingApproval& p = pending_[slot];
        p.clear();
        p.token = tok;
        p.created_ms = now_ms;
        p.ttl_ms = confirm_ttl_ms_;
        p.required_caps = required_caps;
        p.risk = risk;
        p.active = true;
        copy_cstr(p.tool_name, sizeof(p.tool_name), tool_name ? tool_name : "");
        copy_cstr(p.args_json, sizeof(p.args_json), args_json ? args_json : "{}");
        return tok;
    }

    uint32_t           granted_caps_    = kAgentCapsReadOnly;
    bool               killed_          = false;
    bool               require_confirm_ = (FEBRUARY_AGENT_REQUIRE_CONFIRM != 0);
    uint32_t           confirm_ttl_ms_  = kAgentDefaultConfirmTtlMs;
    uint32_t           token_nonce_     = 1u;
    PendingApproval    pending_[kAgentMaxPending]{};
    AgentAuditEntry    audit_ring_[kAuditDepth]{};
    unsigned           audit_head_      = 0;
    unsigned           audit_count_     = 0;
    uint32_t           audit_total_     = 0;
    AgentCspaceCheckFn cspace_check_    = nullptr;
    void*              cspace_user_     = nullptr;
    AgentConfirmFn     confirm_cb_      = nullptr;
    void*              confirm_user_    = nullptr;
    AgentAuditSinkFn   audit_sink_      = nullptr;
    void*              audit_user_      = nullptr;
};

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_AGENT_POLICY_HPP
