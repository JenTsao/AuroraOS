// =============================================================================
// kernel/core/signal_trampoline.cpp
//
// 用户态安全信号跳板与 SYS_SIGRETURN 实现
// =============================================================================
#include "signal_trampoline.hpp"
#include "syscall_validator.hpp"
#include "../task/process.hpp"

namespace auroraos {
namespace kernel {

namespace {

void terminate_offending_user(TaskControlBlock* tcb, uint32_t fault_code) noexcept {
    if (!tcb) {
        return;
    }
    if (tcb->security.process_id != 0u) {
        ProcessManager::instance().terminate_process(tcb->security.process_id, -1, fault_code);
    } else {
        Scheduler::instance().terminate_task(tcb->scheduler.id);
    }
}

} // namespace

bool SignalTrampoline::deliver_pending_to_frame(TaskControlBlock* tcb, InterruptFrame* frame,
                                                uintptr_t user_sp) noexcept {
    if (!tcb || !frame) {
        return false;
    }
    if (tcb->privilege != static_cast<uint32_t>(TaskPrivilege::User)) {
        return false;
    }
    if (tcb->security.pending_user_sig == 0u || tcb->security.active_sig_frame_sp != 0u) {
        return false;
    }

    const uint8_t sig = tcb->security.pending_user_sig;
    const SignalHandler handler = tcb->security.pending_user_handler;
    const uint32_t old_mask = tcb->security.pending_user_old_mask;

    // 先消费暂存槽，避免失败路径重复触发
    tcb->security.pending_user_sig = 0u;
    tcb->security.pending_user_handler = nullptr;
    tcb->security.pending_user_old_mask = 0u;

    // 二次校验 handler 代码指针（防 TOCTOU / 内存篡改）
    if (!handler || !SyscallValidator::validate_user_code_ptr(reinterpret_cast<const void*>(handler), tcb)) {
        tcb->security.signal_mask = old_mask;
        terminate_offending_user(tcb, 0x51600001u);
        return false;
    }

    // 计算向下 8 字节对齐的用户态信号帧地址（防无符号下溢）
    if (user_sp < sizeof(UserSignalFrame) + 8u) {
        tcb->security.signal_mask = old_mask;
        terminate_offending_user(tcb, 0x51600002u);
        return false;
    }
    const uintptr_t frame_addr = (user_sp - sizeof(UserSignalFrame)) & ~static_cast<uintptr_t>(7u);

    UserSignalFrame uframe{};
    uframe.magic = UserSignalFrame::MAGIC;
    uframe.signo = static_cast<int32_t>(sig);
    uframe.saved_signal_mask = old_mask;
    uframe.saved_pc = static_cast<uintptr_t>(frame->pc);
#if !defined(ARCH_RISCV32)
    uframe.saved_lr = static_cast<uintptr_t>(frame->lr);
#else
    uframe.saved_lr = 0u;
#endif
    uframe.saved_arg0 = static_cast<uintptr_t>(frame->arg0);
    uframe.saved_sp = user_sp;

    // 经 SyscallValidator 严格校验写权限、边界与 SRD 哨兵后再写入用户栈
    if (!SyscallValidator::copy_to_user(reinterpret_cast<void*>(frame_addr), &uframe, sizeof(uframe), tcb)) {
        tcb->security.signal_mask = old_mask;
        terminate_offending_user(tcb, 0x51600003u);
        return false;
    }

    tcb->security.active_sig_frame_sp = frame_addr;

    // 重写异常返回帧：恢复至用户态后执行 handler(sig)，返回地址指向只读可执行 trampoline
    const uintptr_t handler_addr = reinterpret_cast<uintptr_t>(handler);
    const uintptr_t trampoline_addr = reinterpret_cast<uintptr_t>(&aurora_user_sigreturn_trampoline);

#if defined(ARCH_AARCH64)
    frame->arg0 = static_cast<uint64_t>(sig);
    frame->pc = static_cast<uint64_t>(handler_addr);
    frame->lr = static_cast<uint64_t>(trampoline_addr);
    frame->sp_el0 = static_cast<uint64_t>(frame_addr);
#elif defined(ARCH_RISCV32)
    frame->arg0 = static_cast<uint32_t>(sig);
    frame->pc = static_cast<uint32_t>(handler_addr);
    (void)trampoline_addr;
#else
    frame->arg0 = static_cast<uint32_t>(sig);
    // Cortex-M 硬件压栈 PC 的 bit 0 必须为 0（Thumb 状态由 xPSR.T 控制），LR bit 0 为 1 表示 Thumb 返回目标
    frame->pc = static_cast<uint32_t>(handler_addr & ~static_cast<uintptr_t>(1u));
    frame->lr = static_cast<uint32_t>(trampoline_addr | static_cast<uintptr_t>(1u));
#endif
    return true;
}

bool SignalTrampoline::handle_sigreturn(TaskControlBlock* tcb, InterruptFrame* frame) noexcept {
    if (!tcb || !frame) {
        return false;
    }
    const uintptr_t frame_addr = tcb->security.active_sig_frame_sp;
    if (frame_addr == 0u) {
        // 拒绝伪造/重放 SYS_SIGRETURN
        return false;
    }
    // 立即清零防重放（即使后续失败也不允许再次消费）
    tcb->security.active_sig_frame_sp = 0u;

    UserSignalFrame uframe{};
    if (!SyscallValidator::copy_from_user(&uframe, reinterpret_cast<const void*>(frame_addr), sizeof(uframe), tcb)) {
        terminate_offending_user(tcb, 0x51600004u);
        return false;
    }

    if (uframe.magic != UserSignalFrame::MAGIC || uframe.signo < 1 || uframe.signo >= 16) {
        // 用户栈信号帧被篡改：fail-closed 终止违规进程
        terminate_offending_user(tcb, 0x51600005u);
        return false;
    }

    // 校验待恢复的 PC 仍属于合法用户可执行代码（防用户篡改 saved_pc 劫持控制流）
    if (uframe.saved_pc != 0u &&
        !SyscallValidator::validate_user_code_ptr(reinterpret_cast<const void*>(uframe.saved_pc), tcb)) {
        terminate_offending_user(tcb, 0x51600006u);
        return false;
    }

    tcb->security.signal_mask = uframe.saved_signal_mask;
#if defined(ARCH_AARCH64)
    frame->pc = static_cast<uint64_t>(uframe.saved_pc);
    frame->lr = static_cast<uint64_t>(uframe.saved_lr);
    frame->arg0 = static_cast<uint64_t>(uframe.saved_arg0);
    frame->sp_el0 = static_cast<uint64_t>(uframe.saved_sp);
#elif defined(ARCH_RISCV32)
    frame->pc = static_cast<uint32_t>(uframe.saved_pc);
    frame->arg0 = static_cast<uint32_t>(uframe.saved_arg0);
#else
    frame->pc = static_cast<uint32_t>(uframe.saved_pc);
    frame->lr = static_cast<uint32_t>(uframe.saved_lr);
    frame->arg0 = static_cast<uint32_t>(uframe.saved_arg0);
#endif
    return true;
}

} // namespace kernel
} // namespace auroraos
