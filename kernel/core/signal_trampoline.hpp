// =============================================================================
// kernel/core/signal_trampoline.hpp
//
// 用户态安全信号跳板与 SYS_SIGRETURN 恢复机制
// 核心不变量：
//   1. User 任务注册的自定义 signal handler 绝不在内核特权态执行；
//   2. 投递时在用户私有栈上压入 UserSignalFrame（经 SyscallValidator 校验写权限与 SRD），
//      改写异常返回帧 pc=handler, arg0=sig, lr=aurora_user_sigreturn_trampoline；
//   3. 用户栈不可写/越界或信号帧被篡改时 fail-closed 终止违规进程/任务；
//   4. SYS_SIGRETURN 校验内核记录的 active_sig_frame_sp 与 MAGIC，防伪造与重放。
// =============================================================================
#ifndef AURORA_SIGNAL_TRAMPOLINE_HPP
#define AURORA_SIGNAL_TRAMPOLINE_HPP

#include <stdint.h>
#include "../task/task.hpp"
#include "../../boot/interrupts.hpp"

extern "C" void aurora_user_sigreturn_trampoline(void);

namespace auroraos {
namespace kernel {

class SignalTrampoline {
public:
    // 若用户任务存在待投递信号（pending_user_sig != 0），在用户栈 user_sp 下方构建
    // UserSignalFrame 并改写异常返回帧使其以非特权态进入 handler(sig) 并返回至 trampoline。
    // 返回 true 表示本次完成投递；false 表示无需投递或因非法用户栈/指针被 fail-closed 拒绝。
    [[nodiscard]] static bool deliver_pending_to_frame(TaskControlBlock* tcb, InterruptFrame* frame,
                                                       uintptr_t user_sp) noexcept;

    // 处理 SYS_SIGRETURN：从内核记录的 active_sig_frame_sp 安全读回 UserSignalFrame，
    // 校验 MAGIC 后恢复 signal_mask 与原始 pc/lr/arg0 并清除 active_sig_frame_sp。
    [[nodiscard]] static bool handle_sigreturn(TaskControlBlock* tcb, InterruptFrame* frame) noexcept;
};

} // namespace kernel
} // namespace auroraos

#endif // AURORA_SIGNAL_TRAMPOLINE_HPP
