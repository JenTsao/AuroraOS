/**
 * @file agent_system_tools.hpp
 * @brief Built-in high-privilege AuroraOS system tools for February Agent
 *
 * Exposes 16 bounded, capability-gated tools across three privilege tiers:
 *   Tier 1 (ReadOnly):    sys_info, mem_info, task_list, vfs_read, net_peers,
 *                         cap_list, audit_tail
 *   Tier 2 (Service):     notify_user, set_dnd, set_power_mode, app_transition,
 *                         softbus_publish
 *   Tier 3 (SystemAdmin): task_kill, vfs_write, fw_control, sys_reboot
 *
 * Platform-specific operations (reboot, firewall, uptime) are injected via
 * AgentSystemBindings so this header stays clean across lwIP / non-lwIP boards
 * and host unit tests.
 */
#ifndef AURORA_FEBRUARY_AGENT_SYSTEM_TOOLS_HPP
#define AURORA_FEBRUARY_AGENT_SYSTEM_TOOLS_HPP

#include "config.hpp"

#if FEBRUARY_ENABLE_AGENT

#include "agent_runtime.hpp"
#include "action_executor.hpp"
#include "february_core.hpp"
#include "json_codec.hpp"
#include "peer_table.hpp"
#include "service.hpp"
#include "string_util.hpp"

#include "../../kernel/core/audit.hpp"
#include "../../kernel/core/cspace.hpp"
#include "../../kernel/mm/memory.hpp"
#include "../../kernel/task/app_lifecycle.hpp"
#include "../../kernel/task/task.hpp"
#include "../../vfs/vfs.hpp"

namespace aurora {
namespace february {

struct AgentSystemBindings {
    uint32_t (*uptime_ms_fn)(void* user) = nullptr;
    bool (*reboot_fn)(void* user) = nullptr;
    bool (*fw_control_fn)(const char* action, const char* args_json,
                          char* out, size_t cap, void* user) = nullptr;
    AppControlBlock* bound_app = nullptr;
    void* user = nullptr;
};

struct AgentCspaceGateBinding {
    TaskControlBlock* task          = nullptr;
    uint32_t          cap_slot      = 0;
    uint32_t          needed_rights = auroraos::kernel::CAP_RIGHT_WRITE;
};

/**
 * Optional kernel CSpace capability verifier for AgentPolicy::set_cspace_check().
 * Ensures revoking the Agent task's kernel capability slot immediately blocks
 * privileged tool invocations (AGENTS.md §20).
 */
inline bool agent_cspace_gate_check(uint32_t /*required_caps*/, void* user) noexcept {
    auto* b = static_cast<const AgentCspaceGateBinding*>(user);
    if (!b || !b->task) return false;
    const auroraos::kernel::Capability* cap =
        auroraos::kernel::CSpace::cap_lookup(b->task, b->cap_slot);
    if (!cap || cap->type == auroraos::kernel::CapType::Null) {
        return false;
    }
    if ((b->needed_rights & auroraos::kernel::CAP_RIGHT_READ) && !cap->rights.read) return false;
    if ((b->needed_rights & auroraos::kernel::CAP_RIGHT_WRITE) && !cap->rights.write) return false;
    if ((b->needed_rights & auroraos::kernel::CAP_RIGHT_GRANT) && !cap->rights.grant) return false;
    return true;
}

namespace detail {

inline bool is_safe_vfs_path(const char* path) noexcept {
    if (!path || path[0] != '/' || path[1] == '\0') return false;
    for (size_t i = 0; path[i]; ++i) {
        if (path[i] == '.' && path[i + 1] == '.') {
            return false;  // block path traversal
        }
        if (static_cast<unsigned char>(path[i]) < 0x20u) {
            return false;
        }
    }
    return true;
}

inline bool is_proc_path(const char* path) noexcept {
    return starts_with_ci(path, "/proc/");
}

inline const char* task_state_name(TaskState s) noexcept {
    switch (s) {
    case TaskState::Unallocated:       return "free";
    case TaskState::Ready:             return "ready";
    case TaskState::Running:           return "run";
    case TaskState::Blocked_On_Notify: return "blk";
    case TaskState::Sleeping:          return "sleep";
    case TaskState::Suspended:         return "susp";
    case TaskState::Terminated:        return "dead";
    default:                           return "?";
    }
}

inline const char* cap_type_name(auroraos::kernel::CapType t) noexcept {
    switch (t) {
    case auroraos::kernel::CapType::Null:     return "null";
    case auroraos::kernel::CapType::Endpoint: return "ep";
    case auroraos::kernel::CapType::Thread:   return "thr";
    case auroraos::kernel::CapType::Memory:   return "mem";
    case auroraos::kernel::CapType::Device:   return "dev";
    case auroraos::kernel::CapType::Timer:    return "tmr";
    default:                                  return "?";
    }
}

inline AgentSystemBindings& system_bindings_storage() noexcept {
    static AgentSystemBindings s_bindings{};
    return s_bindings;
}

inline void agent_audit_to_kernel_sink(const AgentAuditEntry& entry, void* /*user*/) noexcept {
    const AuditEvent ev = (entry.decision == AgentDecision::Allow)
                              ? AuditEvent::AgentToolCall
                              : AuditEvent::AgentDenied;
    const uint8_t res = (entry.decision == AgentDecision::Allow && entry.exec_rc == 0) ? 0u : 1u;
    AuditEngine::instance().record_path(
        ev, res, static_cast<uint16_t>(entry.decision), entry.required_caps, entry.tool_name);
}

// ── Tier 1: Read-Only Tools ─────────────────────────────────────────────────

inline bool tool_sys_info(const char* /*args*/, AgentToolResult& out, void* user) noexcept {
    const auto* b = static_cast<const AgentSystemBindings*>(user);
    const UserContext& ctx = FebruaryCore::instance().context();
    const uint32_t up = (b && b->uptime_ms_fn) ? b->uptime_ms_fn(b->user) : ctx.timestamp_ms;

    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("uptime_ms"); w.u32(up);
    w.key("steps"); w.u32(ctx.steps);
    w.key("hr"); w.u32(ctx.heart_rate);
    w.key("battery"); w.u32(ctx.battery_pct);
    w.key("dnd"); w.boolean(ctx.dnd);
    w.key("power"); w.u32(static_cast<uint32_t>(ctx.power));
    w.key("intents"); w.u32(FebruaryCore::instance().total_intents_processed());
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -1;
    return out.ok;
}

inline bool tool_mem_info(const char* /*args*/, AgentToolResult& out, void* /*user*/) noexcept {
    auto& heap = KernelHeap::instance();
    const size_t total = heap.get_total_memory();
    const size_t free_b = heap.get_free_memory();
    const size_t used = (total >= free_b) ? (total - free_b) : 0u;
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("used_bytes"); w.u32(static_cast<uint32_t>(used));
    w.key("free_bytes"); w.u32(static_cast<uint32_t>(free_b));
    w.key("total_bytes"); w.u32(static_cast<uint32_t>(total));
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -1;
    return out.ok;
}

inline bool tool_task_list(const char* /*args*/, AgentToolResult& out, void* /*user*/) noexcept {
    auto& sched = Scheduler::instance();
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("tasks");
    w.begin_arr();
    for (uint32_t i = 0; i < static_cast<uint32_t>(Scheduler::get_max_tasks()); ++i) {
        TaskControlBlock* t = sched.get_task_by_id(i);
        if (!t || t->scheduler.state == TaskState::Unallocated) continue;
        // Stop cleanly before overflowing output buffer.
        if (w.size() + 48u >= sizeof(out.output)) break;
        w.begin_obj();
        w.key("id"); w.u32(t->scheduler.id);
        w.key("st"); w.str(task_state_name(t->scheduler.state));
        w.key("prio"); w.u32(static_cast<uint32_t>(t->scheduler.current_priority));
        w.end_obj();
    }
    w.end_arr();
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -1;
    return out.ok;
}

inline bool tool_vfs_read(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    char path[64]{};
    if (!json_get_string(args, "path", path, sizeof(path)) || !is_safe_vfs_path(path)) {
        out.set_err("invalid path", -1);
        return false;
    }
    int fd = VfsManager::instance().open(path, 0);
    if (fd < 0) {
        out.set_err("open failed", -2);
        return false;
    }
    char buf[192]{};
    const int n = VfsManager::instance().read(fd, buf, static_cast<int>(sizeof(buf) - 1u));
    VfsManager::instance().close(fd);
    if (n < 0) {
        out.set_err("read failed", -3);
        return false;
    }
    buf[n] = '\0';
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("path"); w.str(path);
    w.key("bytes"); w.i32(n);
    w.key("data"); w.str(buf);
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -4;
    return out.ok;
}

inline bool tool_net_peers(const char* /*args*/, AgentToolResult& out, void* /*user*/) noexcept {
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("peers");
    w.begin_arr();
#if FEBRUARY_ENABLE_PEER_TABLE && FEBRUARY_ENABLE_SOFTBUS
    auto& pt = PeerTable::instance();
    for (unsigned i = 0; i < kPeerTableSize; ++i) {
        const PeerSlot* s = pt.slot_at(i);
        if (!s || s->peer_id == 0) continue;
        if (w.size() + 64u >= sizeof(out.output)) break;
        w.begin_obj();
        w.key("id"); w.u32(s->peer_id);
        w.key("net"); w.str(s->network_id);
        w.key("open"); w.boolean(s->session_open);
        w.key("tx"); w.u32(s->tx_ok);
        w.key("rx"); w.u32(s->rx_ok);
        w.end_obj();
    }
#endif
    w.end_arr();
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -1;
    return out.ok;
}

inline bool tool_cap_list(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    int32_t tid = 0;
    if (!json_get_i32(args, "tid", tid) || tid < 0) {
        out.set_err("invalid tid", -1);
        return false;
    }
    TaskControlBlock* tcb = Scheduler::instance().get_task_by_id(static_cast<uint32_t>(tid));
    if (!tcb || tcb->scheduler.state == TaskState::Unallocated) {
        out.set_err("task not found", -2);
        return false;
    }
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("tid"); w.i32(tid);
    w.key("mask"); w.u32(auroraos::kernel::CSpace::get_occupied_mask(tcb));
    w.key("slots");
    w.begin_arr();
    for (uint32_t s = 0; s < static_cast<uint32_t>(auroraos::kernel::MAX_CSPACE_SLOTS); ++s) {
        const auroraos::kernel::Capability* c = auroraos::kernel::CSpace::cap_lookup(tcb, s);
        if (!c || c->type == auroraos::kernel::CapType::Null) continue;
        if (w.size() + 56u >= sizeof(out.output)) break;
        char rbuf[4]{};
        unsigned r = 0;
        if (c->rights.read) rbuf[r++] = 'R';
        if (c->rights.write) rbuf[r++] = 'W';
        if (c->rights.grant) rbuf[r++] = 'G';
        rbuf[r] = '\0';
        // Never expose raw kernel object pointer (AGENTS.md §19).
        w.begin_obj();
        w.key("s"); w.u32(s);
        w.key("t"); w.str(cap_type_name(c->type));
        w.key("r"); w.str(rbuf);
        w.key("b"); w.u32(c->badge);
        w.end_obj();
    }
    w.end_arr();
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -3;
    return out.ok;
}

inline bool tool_audit_tail(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    int32_t limit = 4;
    (void)json_get_i32(args, "limit", limit);
    if (limit < 1) limit = 1;
    if (limit > 6) limit = 6;

    const auto& pol = AgentRuntime::instance().policy();
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("total"); w.u32(pol.audit_total());
    w.key("items");
    w.begin_arr();
    for (unsigned i = 0; i < static_cast<unsigned>(limit); ++i) {
        AgentAuditEntry e{};
        if (!pol.audit_recent(i, e)) break;
        if (w.size() + 60u >= sizeof(out.output)) break;
        w.begin_obj();
        w.key("ts"); w.u32(e.timestamp_ms);
        w.key("tool"); w.str(e.tool_name);
        w.key("dec"); w.str(agent_decision_str(e.decision));
        w.key("rc"); w.i32(e.exec_rc);
        w.end_obj();
    }
    w.end_arr();
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -1;
    return out.ok;
}

// ── Tier 2: Service Control Tools ───────────────────────────────────────────

inline bool tool_notify_user(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    char msg[96]{};
    if (!json_get_string(args, "message", msg, sizeof(msg)) || !msg[0]) {
        out.set_err("missing message", -1);
        return false;
    }
    Action act{};
    act.type = ActionType::NotifyUser;
    copy_cstr(act.message, sizeof(act.message), msg);
    const bool ok = ActionExecutor::instance().execute(act, FebruaryCore::instance().context().timestamp_ms);
    if (ok) {
        out.set_ok("notification dispatched");
    } else {
        out.set_err("notify failed", -2);
    }
    return ok;
}

inline bool tool_set_dnd(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    bool enable = false;
    if (!json_get_bool(args, "enable", enable)) {
        int32_t iv = 0;
        if (!json_get_i32(args, "enable", iv)) {
            out.set_err("missing boolean enable", -1);
            return false;
        }
        enable = (iv != 0);
    }
    Action act{};
    act.type = ActionType::SetDnd;
    act.arg0 = enable ? 1 : 0;
    const bool ok = ActionExecutor::instance().execute(act, FebruaryCore::instance().context().timestamp_ms);
    if (ok) {
        out.set_ok(enable ? "dnd enabled" : "dnd disabled");
    } else {
        out.set_err("set_dnd failed", -2);
    }
    return ok;
}

inline bool tool_set_power_mode(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    char mode[24]{};
    if (!json_get_string(args, "mode", mode, sizeof(mode)) || !mode[0]) {
        out.set_err("missing mode", -1);
        return false;
    }
    PowerMode pm = PowerMode::Active;
    if (equals_ci(mode, "active"))        pm = PowerMode::Active;
    else if (equals_ci(mode, "dim"))      pm = PowerMode::Dim;
    else if (equals_ci(mode, "idle"))     pm = PowerMode::Idle;
    else if (equals_ci(mode, "sleep"))    pm = PowerMode::Sleep;
    else if (equals_ci(mode, "critical")) pm = PowerMode::Critical;
    else {
        out.set_err("unknown power mode", -2);
        return false;
    }
    Action act{};
    act.type = ActionType::SetPower;
    act.arg0 = static_cast<int32_t>(pm);
    const bool ok = ActionExecutor::instance().execute(act, FebruaryCore::instance().context().timestamp_ms);
    if (ok) {
        out.set_ok(mode);
    } else {
        out.set_err("set_power failed", -3);
    }
    return ok;
}

inline bool tool_app_transition(const char* args, AgentToolResult& out, void* user) noexcept {
    char state_s[24]{};
    if (!json_get_string(args, "state", state_s, sizeof(state_s)) || !state_s[0]) {
        out.set_err("missing state", -1);
        return false;
    }
    int32_t app_id = kAppIdFitness;
    (void)json_get_i32(args, "app_id", app_id);

    int32_t st = 0;
    if (equals_ci(state_s, "foreground") || equals_ci(state_s, "fg")) {
        st = kAppStateForeground;
    } else if (equals_ci(state_s, "background") || equals_ci(state_s, "bg")) {
        st = kAppStateBackground;
    } else {
        out.set_err("state must be foreground or background", -2);
        return false;
    }

    Action act{};
    act.type = ActionType::TransitionApp;
    act.arg0 = app_id;
    act.arg1 = st;
    const bool ok = ActionExecutor::instance().execute(act, FebruaryCore::instance().context().timestamp_ms);

    const auto* b = static_cast<const AgentSystemBindings*>(user);
    if (b && b->bound_app) {
        const AppState target = (st == kAppStateForeground) ? AppState::FOREGROUND : AppState::BACKGROUND;
        if (b->bound_app->state != target) {
            b->bound_app->transition_to(target);
        }
    }
    if (ok) {
        out.set_ok(state_s);
    } else {
        out.set_err("transition failed", -3);
    }
    return ok;
}

inline bool tool_softbus_publish(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    int32_t peer_id = 0;
    char intent_s[32]{};
    char text[64]{};
    if (!json_get_i32(args, "peer_id", peer_id) || peer_id < 0 ||
        !json_get_string(args, "intent", intent_s, sizeof(intent_s))) {
        out.set_err("missing peer_id or intent", -1);
        return false;
    }
    (void)json_get_string(args, "text", text, sizeof(text));

    Intent in{};
    in.confidence_x1000 = 900;
    if (equals_ci(intent_s, "remind_rest"))       in.type = IntentType::RemindRest;
    else if (equals_ci(intent_s, "query_health")) in.type = IntentType::QueryHealth;
    else if (equals_ci(intent_s, "query_status")) in.type = IntentType::QueryStatus;
    else if (equals_ci(intent_s, "greeting"))     in.type = IntentType::Greeting;
    else if (equals_ci(intent_s, "set_dnd"))      in.type = IntentType::SetDoNotDisturb;
    else if (equals_ci(intent_s, "emergency"))    in.type = IntentType::Emergency;
    else {
        out.set_err("unsupported intent", -2);
        return false;
    }
    int32_t p0 = 0;
    if (json_get_i32(args, "param0", p0)) in.param0 = p0;
    copy_cstr(in.text, sizeof(in.text), text);

    const uint32_t ts = FebruaryCore::instance().context().timestamp_ms;
    const bool sent = FebruaryService::instance().publish_remote(
        static_cast<uint32_t>(peer_id), in, ts);
    if (sent) {
        out.set_ok("published");
    } else {
        out.set_err("softbus publish failed", -3);
    }
    return sent;
}

// ── Tier 3: High-Privilege System Administration Tools (Destructive) ────────

inline bool tool_task_kill(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    int32_t tid = -1;
    if (!json_get_i32(args, "tid", tid) || tid <= 0) {
        // Protect idle task (tid 0) and reject negative IDs.
        out.set_err("invalid or protected tid (idle task 0 cannot be killed)", -1);
        return false;
    }
    auto& sched = Scheduler::instance();
    TaskControlBlock* cur = sched.get_current_tcb();
    if (cur && cur->scheduler.id == static_cast<uint32_t>(tid)) {
        out.set_err("refused self-termination of caller task", -2);
        return false;
    }
    TaskControlBlock* target = sched.get_task_by_id(static_cast<uint32_t>(tid));
    if (!target || target->scheduler.state == TaskState::Unallocated ||
        target->scheduler.state == TaskState::Terminated) {
        out.set_err("task not active", -3);
        return false;
    }
    sched.terminate_task(static_cast<uint32_t>(tid));
    out.set_ok("task terminated");
    return true;
}

inline bool tool_vfs_write(const char* args, AgentToolResult& out, void* /*user*/) noexcept {
    char path[64]{};
    char content[192]{};
    if (!json_get_string(args, "path", path, sizeof(path)) || !is_safe_vfs_path(path)) {
        out.set_err("invalid path", -1);
        return false;
    }
    if (is_proc_path(path)) {
        out.set_err("writes to /proc are forbidden", -2);
        return false;
    }
    if (!json_get_string(args, "content", content, sizeof(content))) {
        out.set_err("missing content", -3);
        return false;
    }
    int fd = VfsManager::instance().open(path, 1);
    if (fd < 0) {
        out.set_err("open for write failed", -4);
        return false;
    }
    const int len = static_cast<int>(safe_strlen(content));
    const int written = VfsManager::instance().write(fd, content, len);
    VfsManager::instance().close(fd);
    if (written < 0) {
        out.set_err("write failed", -5);
        return false;
    }
    JsonWriter w(out.output, sizeof(out.output));
    w.begin_obj();
    w.key("path"); w.str(path);
    w.key("written"); w.i32(written);
    w.end_obj();
    out.ok = w.ok();
    out.code = out.ok ? 0 : -6;
    return out.ok;
}

inline bool tool_fw_control(const char* args, AgentToolResult& out, void* user) noexcept {
    const auto* b = static_cast<const AgentSystemBindings*>(user);
    if (!b || !b->fw_control_fn) {
        out.set_err("firewall backend not bound", -1);
        return false;
    }
    char action[24]{};
    if (!json_get_string(args, "action", action, sizeof(action)) || !action[0]) {
        out.set_err("missing firewall action", -2);
        return false;
    }
    const bool ok = b->fw_control_fn(action, args, out.output, sizeof(out.output), b->user);
    out.ok = ok;
    out.code = ok ? 0 : -3;
    if (!out.output[0]) {
        copy_cstr(out.output, sizeof(out.output), ok ? "ok" : "fw_control failed");
    }
    return ok;
}

inline bool tool_sys_reboot(const char* /*args*/, AgentToolResult& out, void* user) noexcept {
    const auto* b = static_cast<const AgentSystemBindings*>(user);
    if (!b || !b->reboot_fn) {
        out.set_err("reboot hook not bound", -1);
        return false;
    }
    const bool ok = b->reboot_fn(b->user);
    if (ok) {
        out.set_ok("reboot triggered");
    } else {
        out.set_err("reboot failed", -2);
    }
    return ok;
}

}  // namespace detail

/**
 * Register all 16 AuroraOS system tools into AgentRuntime and wire AuditEngine
 * as the audit sink.
 */
inline void register_aurora_system_tools(const AgentSystemBindings& bindings = AgentSystemBindings{}) noexcept {
    detail::system_bindings_storage() = bindings;
    void* ctx = &detail::system_bindings_storage();

    auto& rt = AgentRuntime::instance();
    rt.policy().set_audit_sink(&detail::agent_audit_to_kernel_sink, nullptr);

    auto& reg = rt.registry();
    reg.register_tool({"sys_info", "Read system uptime, sensors, battery, and February state",
                       "{\"type\":\"object\",\"properties\":{}}",
                       agent_cap_bit(AgentCap::SysInfo), AgentRiskLevel::Safe,
                       &detail::tool_sys_info, ctx});
    reg.register_tool({"mem_info", "Read KernelHeap used/free/total bytes",
                       "{\"type\":\"object\",\"properties\":{}}",
                       agent_cap_bit(AgentCap::MemRead), AgentRiskLevel::Safe,
                       &detail::tool_mem_info, ctx});
    reg.register_tool({"task_list", "List active kernel tasks (id, state, priority)",
                       "{\"type\":\"object\",\"properties\":{}}",
                       agent_cap_bit(AgentCap::TaskRead), AgentRiskLevel::Safe,
                       &detail::tool_task_list, ctx});
    reg.register_tool({"vfs_read", "Read up to 191 bytes from a VFS path (e.g. /proc/uptime)",
                       "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}",
                       agent_cap_bit(AgentCap::VfsRead), AgentRiskLevel::Safe,
                       &detail::tool_vfs_read, ctx});
    reg.register_tool({"net_peers", "List authenticated SoftBus peers and TX/RX stats",
                       "{\"type\":\"object\",\"properties\":{}}",
                       agent_cap_bit(AgentCap::NetRead), AgentRiskLevel::Safe,
                       &detail::tool_net_peers, ctx});
    reg.register_tool({"cap_list", "Inspect a task's CSpace capability slots (type, rights, badge)",
                       "{\"type\":\"object\",\"properties\":{\"tid\":{\"type\":\"integer\"}},\"required\":[\"tid\"]}",
                       agent_cap_bit(AgentCap::CapInspect), AgentRiskLevel::Safe,
                       &detail::tool_cap_list, ctx});
    reg.register_tool({"audit_tail", "Read recent Agent policy and tool execution audit entries",
                       "{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\"}}}",
                       agent_cap_bit(AgentCap::AuditRead), AgentRiskLevel::Safe,
                       &detail::tool_audit_tail, ctx});

    reg.register_tool({"notify_user", "Send a user notification banner",
                       "{\"type\":\"object\",\"properties\":{\"message\":{\"type\":\"string\"}},\"required\":[\"message\"]}",
                       agent_cap_bit(AgentCap::Notify), AgentRiskLevel::Moderate,
                       &detail::tool_notify_user, ctx});
    reg.register_tool({"set_dnd", "Enable or disable Do-Not-Disturb mode",
                       "{\"type\":\"object\",\"properties\":{\"enable\":{\"type\":\"boolean\"}},\"required\":[\"enable\"]}",
                       agent_cap_bit(AgentCap::DndControl), AgentRiskLevel::Moderate,
                       &detail::tool_set_dnd, ctx});
    reg.register_tool({"set_power_mode", "Switch system power mode (active|dim|idle|sleep|critical)",
                       "{\"type\":\"object\",\"properties\":{\"mode\":{\"type\":\"string\"}},\"required\":[\"mode\"]}",
                       agent_cap_bit(AgentCap::PowerControl), AgentRiskLevel::Moderate,
                       &detail::tool_set_power_mode, ctx});
    reg.register_tool({"app_transition", "Promote or demote bound application (foreground|background)",
                       "{\"type\":\"object\",\"properties\":{\"state\":{\"type\":\"string\"},\"app_id\":{\"type\":\"integer\"}},\"required\":[\"state\"]}",
                       agent_cap_bit(AgentCap::AppLifecycle), AgentRiskLevel::Moderate,
                       &detail::tool_app_transition, ctx});
    reg.register_tool({"softbus_publish", "Publish an authenticated cross-device intent frame to a peer",
                       "{\"type\":\"object\",\"properties\":{\"peer_id\":{\"type\":\"integer\"},\"intent\":{\"type\":\"string\"},\"text\":{\"type\":\"string\"}},\"required\":[\"peer_id\",\"intent\"]}",
                       agent_cap_bit(AgentCap::SoftBusSend), AgentRiskLevel::Moderate,
                       &detail::tool_softbus_publish, ctx});

    reg.register_tool({"task_kill", "Terminate a running kernel task by tid (requires confirmation)",
                       "{\"type\":\"object\",\"properties\":{\"tid\":{\"type\":\"integer\"}},\"required\":[\"tid\"]}",
                       agent_cap_bit(AgentCap::TaskAdmin), AgentRiskLevel::Destructive,
                       &detail::tool_task_kill, ctx});
    reg.register_tool({"vfs_write", "Write content to a VFS path outside /proc (requires confirmation)",
                       "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}",
                       agent_cap_bit(AgentCap::VfsWrite), AgentRiskLevel::Destructive,
                       &detail::tool_vfs_write, ctx});
    reg.register_tool({"fw_control", "Manage firewall rules (enable|disable|list|delete) (requires confirmation)",
                       "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\"},\"index\":{\"type\":\"integer\"}},\"required\":[\"action\"]}",
                       agent_cap_bit(AgentCap::FirewallAdmin), AgentRiskLevel::Destructive,
                       &detail::tool_fw_control, ctx});
    reg.register_tool({"sys_reboot", "Trigger system soft reboot (requires confirmation)",
                       "{\"type\":\"object\",\"properties\":{}}",
                       agent_cap_bit(AgentCap::SystemReboot), AgentRiskLevel::Destructive,
                       &detail::tool_sys_reboot, ctx});
}

}  // namespace february
}  // namespace aurora

#endif  // FEBRUARY_ENABLE_AGENT
#endif  // AURORA_FEBRUARY_AGENT_SYSTEM_TOOLS_HPP
