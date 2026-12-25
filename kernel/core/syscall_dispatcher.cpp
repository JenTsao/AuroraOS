#include "syscall_dispatcher.hpp"
#include "syscall_validator.hpp"
#include "syscall_ipc.hpp"
#include "../task/task.hpp"
#include "cspace.hpp"
#include "audit.hpp"
#include "../task/wait_queue.hpp"
#include "device.hpp"
#include "process_timer.hpp"
#include "../interrupt/timer.hpp"
#include "../../boot/interrupts.hpp" // For extern "C" uart_puts

extern "C" void uart_puts(const char* s);

namespace auroraos {
namespace kernel {

SyscallDispatcher::SyscallHandlerFn SyscallDispatcher::syscall_table[256];

void SyscallDispatcher::init() {
    for (int i = 0; i < 256; ++i) {
        syscall_table[i] = handle_unknown;
    }
    syscall_table[SYS_PRINT] = handle_print;
    syscall_table[SYS_YIELD] = handle_yield;
    syscall_table[SYS_SLEEP] = handle_sleep;
    syscall_table[SYS_GET_TIME] = handle_get_time;
    syscall_table[SYS_CAP_DERIVE] = handle_cap_derive;
    syscall_table[SYS_CAP_MINT] = handle_cap_mint;
    syscall_table[SYS_CAP_REVOKE] = handle_cap_revoke;
    syscall_table[SYS_CAP_GRANT] = handle_cap_grant;
    syscall_table[SYS_CAP_DELETE] = handle_cap_delete;
    syscall_table[SYS_KILL] = handle_kill;
    syscall_table[SYS_SIGACTION] = handle_sigaction;
    syscall_table[SYS_SIGPROCMASK] = handle_sigprocmask;
    syscall_table[SYS_TIMER_CREATE] = handle_timer_create;
    syscall_table[SYS_TIMER_START] = handle_timer_start;
    syscall_table[SYS_TIMER_STOP] = handle_timer_stop;
    syscall_table[SYS_TIMER_DELETE] = handle_timer_delete;
    syscall_table[SYS_TIMER_GET_TIME] = handle_timer_get_time;
    syscall_table[SYS_IPC_CALL] = handle_ipc_call;
    syscall_table[SYS_IPC_RECEIVE] = handle_ipc_receive;
    syscall_table[SYS_IPC_REPLY] = handle_ipc_reply;
    syscall_table[SYS_DEV_OPEN] = handle_dev_open;
    syscall_table[SYS_DEV_READ] = handle_dev_read;
    syscall_table[SYS_DEV_WRITE] = handle_dev_write;
    syscall_table[SYS_DEV_IOCTL] = handle_dev_ioctl;
    syscall_table[SYS_DEV_REGISTER] = handle_dev_register;
}

void SyscallDispatcher::dispatch(InterruptFrame* frame, uint8_t svc_number) {
    if (syscall_table[svc_number]) {
        syscall_table[svc_number](frame);
    } else {
        handle_unknown(frame);
    }

    // 系统调用返回槽由 SVC 入口无条件装填。只有真的把调用者挂起的路径才允许
    // 保留它（挂起后本函数会在任务被唤醒之前就返回，此时状态仍是
    // Blocked_On_Notify）；其余情况必须在此作废，否则别的任务之后唤醒它时会把
    // 结果写进一份已经失效的异常帧。
    TaskControlBlock* caller = Scheduler::instance().get_current_tcb();
    if (caller) {
        Endpoint::settle_ipc_return_slot(caller);
    }
}

void SyscallDispatcher::handle_print(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_PRINT, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    const char* str = reinterpret_cast<const char*>(frame->arg0);
    if (!str)
        return;
    constexpr size_t MAX_PRINT_LEN = 256u;
    if (!cur) {
        for (size_t i = 0; i < MAX_PRINT_LEN; i++) {
            if (str[i] == '\0') {
                uart_puts(str);
                return;
            }
        }
        return;
    }
    bool safe = false;
    for (size_t i = 0; i < MAX_PRINT_LEN; i++) {
        const bool valid = SyscallValidator::validate_user_ptr(str + i, 1, cur, false);
        if (!valid)
            break;
        if (str[i] == '\0') {
            safe = true;
            break;
        }
    }
    if (!safe) {
        uart_puts("[Kernel] SYS_PRINT: invalid ptr or no null terminator rejected\n");
        return;
    }
    uart_puts(str);
}

void SyscallDispatcher::handle_yield(InterruptFrame* /*frame*/) {
    AUDIT_HOOK_SVC(SYS_YIELD, 0);
    Scheduler::instance().schedule();
}

void SyscallDispatcher::handle_sleep(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_SLEEP, 0);
    constexpr uint32_t MAX_SLEEP_MS = 600000u;
    const uint32_t ms = frame->arg0;
    if (ms > MAX_SLEEP_MS) {
        uart_puts("[Kernel] SYS_SLEEP: duration out of range\n");
        return;
    }
    Scheduler::instance().sleep_ms(ms);
}

void SyscallDispatcher::handle_cap_derive(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_CAP_DERIVE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t src = frame->arg0;
    uint32_t dst = frame->arg1;
    uint32_t rights = frame->arg2;
    if (!CSpace::cap_derive(cur, src, dst, rights)) {
        uart_puts("[Kernel] SYS_CAP_DERIVE: failed\n");
        Scheduler::instance().terminate_task(cur->scheduler.id);
        Scheduler::instance().schedule();
    }
}

void SyscallDispatcher::handle_cap_mint(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_CAP_MINT, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t src = frame->arg0;
    uint32_t dst = frame->arg1;
    uint32_t rights = frame->arg2;
    uint32_t badge = frame->arg3;
    // 用户态防伪边界：已绑定非零 badge 的能力禁止被重新铸造为其它 badge（防身份伪造）。
    if (cur->privilege == static_cast<uint32_t>(TaskPrivilege::User)) {
        const Capability* src_cap = CSpace::cap_lookup(cur, src);
        if (!src_cap || (src_cap->badge != 0 && badge != src_cap->badge)) {
            uart_puts("[Kernel] SYS_CAP_MINT: re-badging rejected\n");
            Scheduler::instance().terminate_task(cur->scheduler.id);
            Scheduler::instance().schedule();
            return;
        }
    }
    if (!CSpace::cap_mint(cur, src, dst, rights, badge)) {
        uart_puts("[Kernel] SYS_CAP_MINT: failed\n");
        Scheduler::instance().terminate_task(cur->scheduler.id);
        Scheduler::instance().schedule();
    }
}

void SyscallDispatcher::handle_cap_revoke(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_CAP_REVOKE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t slot = frame->arg0;
    // 用户态权限边界：无 CAP_RIGHT_GRANT 权限的客户端能力不得撤销全系统同源能力（防 DoS）。
    if (cur->privilege == static_cast<uint32_t>(TaskPrivilege::User)) {
        const Capability* src_cap = CSpace::cap_lookup(cur, slot);
        if (!src_cap || !src_cap->rights.grant) {
            uart_puts("[Kernel] SYS_CAP_REVOKE: grant right required\n");
            Scheduler::instance().terminate_task(cur->scheduler.id);
            Scheduler::instance().schedule();
            return;
        }
    }
    if (!CSpace::cap_revoke(cur, slot)) {
        uart_puts("[Kernel] SYS_CAP_REVOKE: failed\n");
        Scheduler::instance().terminate_task(cur->scheduler.id);
        Scheduler::instance().schedule();
    }
}

void SyscallDispatcher::handle_cap_grant(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_CAP_GRANT, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    const CapGrantDesc* desc = reinterpret_cast<const CapGrantDesc*>(frame->arg0);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(CapGrantDesc), cur, false)) {
        uart_puts("[Kernel] SYS_CAP_GRANT: invalid desc ptr\n");
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    TaskControlBlock* target_tcb = Scheduler::instance().get_task_by_id(desc->target_task_id);
    if (!target_tcb) {
        uart_puts("[Kernel] SYS_CAP_GRANT: target task not found\n");
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 状态校验：禁止向 Terminated/Unallocated 槽位注入能力
    // （对象引用泄漏 + TCB 复用后能力落到无辜新任务头上）。
    if (target_tcb->scheduler.state == TaskState::Terminated || target_tcb->scheduler.state == TaskState::Unallocated) {
        uart_puts("[Kernel] SYS_CAP_GRANT: target task not alive\n");
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 安全边界（AR-02）：SYS_CAP_GRANT 曾允许任意任务以全局 task_id 向
    // 任意其他任务的 cspace 任意槽位注入能力副本（可覆盖/销毁目标既有
    // 能力，并可伪造 badge 破坏来源认证）。跨任务授予必须证明对目标的
    // 处置权：持有对目标具有 Write 权限的 Thread 能力（与 SYS_KILL 对齐），
    // 内核特权任务不受此限。
    if (target_tcb != cur && cur->privilege != static_cast<uint32_t>(TaskPrivilege::Kernel)) {
        bool has_cap = false;
        for (int i = 0; i < MAX_CSPACE_SLOTS; i++) {
            const Capability* c = CSpace::cap_lookup(cur, i);
            if (c && c->type == CapType::Thread && c->rights.write && c->object == target_tcb) {
                has_cap = true;
                break;
            }
        }
        if (!has_cap) {
            uart_puts("[Kernel] SYS_CAP_GRANT: no authority over target task\n");
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
    }

    if (!CSpace::cap_grant(cur, target_tcb, desc->src_slot, desc->dst_slot, desc->new_rights, desc->badge)) {
        uart_puts("[Kernel] SYS_CAP_GRANT: failed\n");
        Scheduler::instance().terminate_task(cur->scheduler.id);
        Scheduler::instance().schedule();
    }
}

void SyscallDispatcher::handle_cap_delete(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_CAP_DELETE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t slot = frame->arg0;
    CSpace::cap_delete(cur, slot);
}

void SyscallDispatcher::handle_kill(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_KILL, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t target_id = frame->arg0;
    int sig = static_cast<int>(frame->arg1);

    if (sig < 1 || sig >= 16) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 禁止非特权任务向系统 0 号任务 (内核/Idle) 发送信号
    if (target_id == 0 && cur->privilege != static_cast<uint32_t>(TaskPrivilege::Kernel)) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    TaskControlBlock* target = Scheduler::instance().get_task_by_id(target_id);
    if (!target) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 与 Scheduler::send_signal 一致的状态校验：禁止对 Terminated/Unallocated
    // 槽位置位信号（状态机污染 + TCB 复用后信号落到无辜新任务头上）。
    if (target->scheduler.state == TaskState::Terminated || target->scheduler.state == TaskState::Unallocated) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 权能检查：非向自身发信号且非内核特权时，必须持有对目标任务具有 Write 权限的 Thread 能力
    if (target_id != cur->scheduler.id && cur->privilege != static_cast<uint32_t>(TaskPrivilege::Kernel)) {
        bool has_cap = false;
        for (int i = 0; i < MAX_CSPACE_SLOTS; i++) {
            const Capability* cap = CSpace::cap_lookup(cur, i);
            if (cap && cap->type == CapType::Thread && cap->rights.write && cap->object == target) {
                has_cap = true;
                break;
            }
        }
        if (!has_cap) {
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
    }

    // 统一经由 send_signal 投递：内部处理 Endpoint 阻塞任务的
    // cancel_waiter 摘队列逻辑，避免绕过 IPC 状态机直接唤醒。
    if (!Scheduler::instance().send_signal(target_id, sig)) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    frame->arg0 = 0;
}

void SyscallDispatcher::handle_sigaction(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_SIGACTION, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    int sig = static_cast<int>(frame->arg0);
    const SignalAction* act = reinterpret_cast<const SignalAction*>(frame->arg1);
    SignalAction* oldact = reinterpret_cast<SignalAction*>(frame->arg2);

    if (sig < 1 || sig >= 16 || sig == SIGKILL) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    if (oldact && !SyscallValidator::validate_user_ptr(oldact, sizeof(SignalAction), cur, true)) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    SignalAction new_act{};
    if (act) {
        if (!SyscallValidator::validate_user_ptr(act, sizeof(SignalAction), cur, false)) {
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
        new_act = *act;
        // 安全边界（P0）：信号 handler 由内核在 schedule()（SVC/Handler
        // 特权上下文）中同步调用。用户任务若能注册任意函数指针，等于
        // 获得以特权态执行任意地址代码的提权原语。User 特权任务注册的
        // handler 必须位于该任务自身可访问的内存区域内；Kernel 特权任务
        // （含宿主机测试任务）不受此限。
        if (cur->privilege == static_cast<uint32_t>(TaskPrivilege::User) && new_act.sa_handler != nullptr &&
            !SyscallValidator::validate_user_ptr(reinterpret_cast<const void*>(new_act.sa_handler), 1, cur, false)) {
            uart_puts("[Kernel] SYS_SIGACTION: handler outside task memory rejected\n");
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
    }

    // 全部输入校验通过后再执行输出与更新，保证失败路径原子性。
    if (oldact) {
        *oldact = cur->security.sig_actions[sig];
    }
    if (act) {
        cur->security.sig_actions[sig] = new_act;
    }

    frame->arg0 = 0;
}

void SyscallDispatcher::handle_sigprocmask(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_SIGPROCMASK, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    int how = static_cast<int>(frame->arg0);
    const uint32_t* set = reinterpret_cast<const uint32_t*>(frame->arg1);
    uint32_t* oldset = reinterpret_cast<uint32_t*>(frame->arg2);

    if (oldset && !SyscallValidator::validate_user_ptr(oldset, sizeof(uint32_t), cur, true)) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    uint32_t new_mask = 0;
    if (set) {
        if (!SyscallValidator::validate_user_ptr(set, sizeof(uint32_t), cur, false)) {
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
        if (how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) {
            frame->arg0 = static_cast<uint32_t>(-1);
            return;
        }
        new_mask = *set;
        sigdelset(&new_mask, SIGKILL);
    }

    if (oldset) {
        *oldset = cur->security.signal_mask;
    }

    if (set) {
        if (how == SIG_BLOCK) {
            cur->security.signal_mask |= new_mask;
        } else if (how == SIG_UNBLOCK) {
            cur->security.signal_mask &= ~new_mask;
        } else if (how == SIG_SETMASK) {
            cur->security.signal_mask = new_mask;
        }
    }

    frame->arg0 = 0;
}

void SyscallDispatcher::handle_ipc_call(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_IPC_CALL, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur)
        return;
    uint32_t cap_id = frame->arg0;
    void* msg = reinterpret_cast<void*>(frame->arg1);
    uint32_t len = frame->arg2;
    const IpcReplyDesc* desc = reinterpret_cast<const IpcReplyDesc*>(frame->arg3);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(IpcReplyDesc), cur, false)) {
        uart_puts("[Kernel] SYS_IPC_CALL: invalid desc ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }

    void* reply_buf = desc->buf;
    uint32_t max_reply_len = desc->max_len;
    uint32_t timeout_ms = desc->timeout_ms;

    if (len > 0 && !SyscallValidator::validate_user_ptr(msg, len, cur, false)) {
        uart_puts("[Kernel] SYS_IPC_CALL: invalid msg ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }
    if (max_reply_len > 0 && !SyscallValidator::validate_user_ptr(reply_buf, max_reply_len, cur, true)) {
        uart_puts("[Kernel] SYS_IPC_CALL: invalid reply_buf ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }

    uint32_t timeout_ticks = IPC_TIMEOUT_INFINITE;
    if (timeout_ms == 0) {
        timeout_ticks = IPC_NONBLOCK;
    } else if (timeout_ms != IPC_TIMEOUT_INFINITE) {
        // 饱和换算：TICK_RATE_HZ > 1000 时有限超时最多夹取到 IPC_TIMEOUT_INFINITE - 1，
        // 避免有限超时被静默转换成无限等待。
        uint64_t ticks64 = (static_cast<uint64_t>(timeout_ms) * Scheduler::TICK_RATE_HZ + 999u) / 1000u;
        timeout_ticks = (ticks64 >= static_cast<uint64_t>(IPC_TIMEOUT_INFINITE)) ? (IPC_TIMEOUT_INFINITE - 1u)
                                                                                 : static_cast<uint32_t>(ticks64);
    }

    int res = KernelIpc::sys_ipc_call(cur, cap_id, msg, len, reply_buf, max_reply_len, timeout_ticks);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_ipc_receive(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_IPC_RECEIVE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }
    uint32_t cap_id = frame->arg0;
    void* msg_buf = reinterpret_cast<void*>(frame->arg1);
    uint32_t max_len = frame->arg2;
    uint32_t* out_sender_id = reinterpret_cast<uint32_t*>(frame->arg3);

    if (max_len > 0 && !SyscallValidator::validate_user_ptr(msg_buf, max_len, cur, true)) {
        uart_puts("[Kernel] SYS_IPC_RECEIVE: invalid msg_buf ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }
    if (out_sender_id &&
        !SyscallValidator::validate_user_ptr(out_sender_id, sizeof(uint32_t), cur, true)) {
        uart_puts("[Kernel] SYS_IPC_RECEIVE: invalid out_sender_id ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }

    int res = KernelIpc::sys_ipc_receive(cur, cap_id, msg_buf, max_len, out_sender_id);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_ipc_reply(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_IPC_REPLY, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }
    uint32_t sender_id = frame->arg0;
    void* reply_msg = reinterpret_cast<void*>(frame->arg1);
    uint32_t len = frame->arg2;

    if (len > 0 && !SyscallValidator::validate_user_ptr(reply_msg, len, cur, false)) {
        uart_puts("[Kernel] SYS_IPC_REPLY: invalid reply_msg ptr\n");
        frame->arg0 = static_cast<uint32_t>(IpcStatus::Invalid);
        return;
    }

    int res = KernelIpc::sys_ipc_reply(cur, sender_id, reply_msg, len);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_dev_open(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_DEV_OPEN, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    const DevOpenDesc* desc = reinterpret_cast<const DevOpenDesc*>(frame->arg0);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(DevOpenDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    if (!desc->name) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    // 验证 desc->name 在 DeviceEntry::NAME_MAX_LEN (32) 字节内为合法字符串且以 \0 结尾
    bool name_valid = false;
    for (size_t i = 0; i < DeviceEntry::NAME_MAX_LEN; ++i) {
        if (!SyscallValidator::validate_user_ptr(desc->name + i, 1, cur, false)) {
            break;
        }
        if (desc->name[i] == '\0') {
            name_valid = (i > 0); // 非空且以 \0 结尾
            break;
        }
    }

    if (!name_valid) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = DeviceRegistry::instance().open_device(cur, desc->name, desc->dst_slot, desc->rights);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_dev_read(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_DEV_READ, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    const DevIoDesc* desc = reinterpret_cast<const DevIoDesc*>(frame->arg0);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(DevIoDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    if (desc->len > 0x7FFFFFFFu || desc->offset > 0x7FFFFFFFu) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    if (desc->len > 0 && !SyscallValidator::validate_user_ptr(desc->buf, desc->len, cur, true)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = DeviceRegistry::instance().device_read(cur, desc->cap_slot, static_cast<char*>(desc->buf),
                                                     static_cast<int>(desc->len), static_cast<int>(desc->offset));
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_dev_write(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_DEV_WRITE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    const DevIoDesc* desc = reinterpret_cast<const DevIoDesc*>(frame->arg0);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(DevIoDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    if (desc->len > 0x7FFFFFFFu || desc->offset > 0x7FFFFFFFu) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    if (desc->len > 0 && !SyscallValidator::validate_user_ptr(desc->buf, desc->len, cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = DeviceRegistry::instance().device_write(cur, desc->cap_slot, static_cast<const char*>(desc->buf),
                                                      static_cast<int>(desc->len), static_cast<int>(desc->offset));
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_dev_ioctl(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_DEV_IOCTL, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    const DevIoctlDesc* desc = reinterpret_cast<const DevIoctlDesc*>(frame->arg0);

    if (!SyscallValidator::validate_user_ptr(desc, sizeof(DevIoctlDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    // 安全边界（AR-03）：desc->arg 曾原样透传给驱动 ioctl。任何按 request
    // 语义解引用 arg 的驱动都会把用户提供的任意地址当作内核可写指针。
    // User 特权任务的 arg 必须指向该任务自身可访问内存；arg 为空或数值型
    // 请求由 Kernel 特权任务调用时不受影响。
    if (cur->privilege == static_cast<uint32_t>(TaskPrivilege::User) && desc->arg != nullptr &&
        !SyscallValidator::validate_user_ptr(desc->arg, 1, cur, false)) {
        uart_puts("[Kernel] SYS_DEV_IOCTL: arg outside task memory rejected\n");
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = DeviceRegistry::instance().device_ioctl(cur, desc->cap_slot, static_cast<int>(desc->request), desc->arg);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_dev_register(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_DEV_REGISTER, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    // 必须具备内核特权，禁止普通用户态任务传入伪造 vtable 对象注册设备
    if (cur->privilege != static_cast<uint32_t>(TaskPrivilege::Kernel)) {
        uart_puts("[Kernel] SYS_DEV_REGISTER: unprivileged task rejected\n");
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    Device* dev = reinterpret_cast<Device*>(frame->arg0);
    uint32_t rights = frame->arg1;
    if (!dev) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    // 检查 dev 指针不得位于任何用户特权任务的栈空间、MPU 沙盒或用户 MMU 页中。
    // 注：cur 自身为 Kernel 特权，直接调用 validate_user_ptr(..., cur, false) 会因
    // 分支 (4) 放行内核堆/Data/BSS 而反向拒绝全部合法内核设备对象。
    const int total_tasks = Scheduler::instance().get_task_count();
    for (int i = 0; i < total_tasks; ++i) {
        const TaskControlBlock* t = Scheduler::instance().get_task(i);
        if (t && t->scheduler.state != TaskState::Unallocated && t->scheduler.state != TaskState::Terminated &&
            t->privilege == static_cast<uint32_t>(TaskPrivilege::User) &&
            SyscallValidator::validate_user_ptr(dev, sizeof(Device), t, false)) {
            uart_puts("[Kernel] SYS_DEV_REGISTER: user space pointer rejected\n");
            frame->arg0 = static_cast<uint32_t>(-2);
            return;
        }
    }

    bool ok = DeviceRegistry::instance().register_device(dev, rights);
    frame->arg0 = ok ? 0 : static_cast<uint32_t>(-1);
}

void SyscallDispatcher::handle_get_time(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_GET_TIME, 0);
    uint32_t ticks = TimerManager::instance().get_current_tick();
    frame->arg0 = static_cast<uint32_t>((static_cast<uint64_t>(ticks) * 1000ULL) / Scheduler::TICK_RATE_HZ);
}

void SyscallDispatcher::handle_timer_create(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_TIMER_CREATE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    const ProcessTimerDesc* desc = reinterpret_cast<const ProcessTimerDesc*>(frame->arg0);
    if (!desc || !SyscallValidator::validate_user_ptr(desc, sizeof(ProcessTimerDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int timer_id = ProcessTimerManager::instance().create_timer(cur, desc);
    frame->arg0 = static_cast<uint32_t>(timer_id);
}

void SyscallDispatcher::handle_timer_start(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_TIMER_START, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    uint32_t timer_id = frame->arg0;
    const ProcessTimerDesc* desc = reinterpret_cast<const ProcessTimerDesc*>(frame->arg1);
    if (desc && !SyscallValidator::validate_user_ptr(desc, sizeof(ProcessTimerDesc), cur, false)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = ProcessTimerManager::instance().start_timer(cur, timer_id, desc);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_timer_stop(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_TIMER_STOP, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    uint32_t timer_id = frame->arg0;
    int res = ProcessTimerManager::instance().stop_timer(cur, timer_id);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_timer_delete(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_TIMER_DELETE, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    uint32_t timer_id = frame->arg0;
    int res = ProcessTimerManager::instance().delete_timer(cur, timer_id);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_timer_get_time(InterruptFrame* frame) {
    AUDIT_HOOK_SVC(SYS_TIMER_GET_TIME, 0);
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (!cur) {
        frame->arg0 = static_cast<uint32_t>(-1);
        return;
    }

    uint32_t timer_id = frame->arg0;
    uint32_t* out_ptr = reinterpret_cast<uint32_t*>(frame->arg1);
    if (!out_ptr || !SyscallValidator::validate_user_ptr(out_ptr, sizeof(uint32_t), cur, true)) {
        frame->arg0 = static_cast<uint32_t>(-2);
        return;
    }

    int res = ProcessTimerManager::instance().get_time(cur, timer_id, out_ptr);
    frame->arg0 = static_cast<uint32_t>(res);
}

void SyscallDispatcher::handle_unknown(InterruptFrame* /*frame*/) {
    uart_puts("[Kernel] Unknown SVC call\n");
    TaskControlBlock* cur = Scheduler::instance().get_current_tcb();
    if (cur) {
        Scheduler::instance().terminate_task(cur->scheduler.id);
        Scheduler::instance().schedule();
    }
}

} // namespace kernel
} // namespace auroraos
