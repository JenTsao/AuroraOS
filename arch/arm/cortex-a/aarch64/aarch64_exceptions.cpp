#include "../../../boot/interrupts.hpp"
#include "../../../boot/uart.h"
#include "../../../kernel/task/task.hpp"
#include "../../../kernel/task/process.hpp"
#include "../../../kernel/core/syscall_dispatcher.hpp"
#include "../../../kernel/core/panic.hpp"
#include "../../../kernel/interrupt/irq.hpp"
#include "../../../kernel/mm/mmu.hpp"
#include "../gic/gic.hpp"
#include "syscall.hpp"

using auroraos::kernel::Mmu;
using auroraos::kernel::gic::GicV2;

extern "C" {
volatile uint32_t g_aarch64_in_exception = 0;
volatile uint32_t g_aarch64_in_irq = 0;
void SysTick_Handler();
void SVC_Handler_C(InterruptFrame* frame);
}

namespace {

void print_hex64(uint64_t v) {
    uart_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        const uint32_t nibble = static_cast<uint32_t>((v >> shift) & 0xFULL);
        uart_putc(nibble < 10u ? static_cast<char>('0' + nibble) : static_cast<char>('A' + nibble - 10u));
    }
}

void sync_target_frame_privilege(TaskControlBlock* tcb) {
    if (!tcb || !tcb->stack_ptr) {
        return;
    }
    auto* target_frame = reinterpret_cast<InterruptFrame*>(tcb->stack_ptr);
    const uint64_t mode_bits = (tcb->privilege == static_cast<uint32_t>(TaskPrivilege::User)) ? 0x0ULL : 0x5ULL;
    target_frame->spsr = (target_frame->spsr & ~0xFULL) | mode_bits;
}

InterruptFrame* complete_context_switch(InterruptFrame* fallback) {
    if (g_next_tcb_ptr && g_next_tcb_ptr != g_current_tcb_ptr) {
        g_current_tcb_ptr = g_next_tcb_ptr;
        sync_target_frame_privilege(g_current_tcb_ptr);
        // 统一经由 Mmu::switch_vas 切换页表：切回内核任务 (pgdir_base == 0) 时自动恢复 kernel_vas
        Mmu::instance().switch_vas(g_current_tcb_ptr);
    }
    return g_current_tcb_ptr ? reinterpret_cast<InterruptFrame*>(g_current_tcb_ptr->stack_ptr) : fallback;
}

} // namespace

extern "C" InterruptFrame* irq_handler_c(InterruptFrame* frame) {
    g_aarch64_in_exception = 1;
    g_aarch64_in_irq = 1;
    if (g_current_tcb_ptr) {
        g_current_tcb_ptr->stack_ptr = reinterpret_cast<uint32_t*>(frame);
    }

    const uint32_t raw_iar = GicV2::acknowledge_interrupt();
    const uint32_t int_id = raw_iar & 0x3FFu;

    // ARM GICv2 §3.2.5: 中断号 >= 1020（如 1023）为伪中断，禁止写 GICC_EOIR
    if (int_id >= 1020u) {
        g_aarch64_in_irq = 0;
        g_aarch64_in_exception = 0;
        return frame;
    }

    // ID 30 is typically the generic timer (Non-secure EL1 physical timer) on ARMv8
    if (int_id == 30u) {
        // 电平触发定时器必须重装 CNTP_TVAL_EL0 才能撤销中断线，否则陷入无限中断风暴
        Arch::systick_init(1000);
        SysTick_Handler();
    } else if (!auroraos::kernel::IrqManager::instance().dispatch(int_id)) {
        if (int_id != 33u) {
            uart_puts("[AArch64] Unhandled IRQ\n");
        }
    }

    InterruptFrame* next_frame = complete_context_switch(frame);
    GicV2::end_of_interrupt(raw_iar);
    g_aarch64_in_irq = 0;
    g_aarch64_in_exception = 0;
    return next_frame;
}

extern "C" InterruptFrame* svc_handler_c(InterruptFrame* frame) {
    g_aarch64_in_exception = 1;
    if (g_current_tcb_ptr) {
        g_current_tcb_ptr->stack_ptr = reinterpret_cast<uint32_t*>(frame);
        // 装填阻塞式 IPC 返回槽（小端 AArch64 下指向 x[0] 低 32 位，先清高 32 位防脏高位残留）
        frame->x[0] &= 0xFFFFFFFFULL;
        g_current_tcb_ptr->ipc.ipc_ret_slot = reinterpret_cast<uint32_t*>(&frame->x[0]);
    }

    const uint8_t svc_num = static_cast<uint8_t>(frame->x[8]); // AArch64 passes syscall number in x8
    // 全部系统调用（含 SYS_PRINT）统一经 SyscallDispatcher 分发并接受 SyscallValidator 指针校验
    auroraos::kernel::SyscallDispatcher::dispatch(frame, svc_num);

    InterruptFrame* next_frame = complete_context_switch(frame);
    g_aarch64_in_exception = 0;
    return next_frame;
}

extern "C" InterruptFrame* sync_handler_c(InterruptFrame* frame) {
    g_aarch64_in_exception = 1;
    uint64_t esr = 0;
    uint64_t far = 0;
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
#endif
    uart_puts("[AArch64] Synchronous Exception ESR=");
    print_hex64(esr);
    uart_puts(" FAR=");
    print_hex64(far);
    uart_puts(" ELR=");
    print_hex64(frame ? frame->elr : 0ULL);
    uart_puts("\r\n");

    // 若异常源自 EL0 用户态，按进程级隔离终止违规进程（或单任务）并切走，避免拖垮内核
    const bool from_el0 = (frame != nullptr) && ((frame->spsr & 0xFULL) == 0x0ULL);
    if (from_el0 && g_current_tcb_ptr) {
        TaskControlBlock* offending = g_current_tcb_ptr;
        offending->stack_ptr = reinterpret_cast<uint32_t*>(frame);
        if (offending->security.process_id != 0u) {
            auroraos::kernel::ProcessManager::instance().terminate_process(offending->security.process_id, -1,
                                                                           static_cast<uint32_t>(esr));
        } else {
            Scheduler::instance().terminate_task(offending->scheduler.id);
        }
        Scheduler::instance().schedule();
        if (g_next_tcb_ptr && g_next_tcb_ptr != offending) {
            InterruptFrame* next_frame = complete_context_switch(frame);
            g_aarch64_in_exception = 0;
            return next_frame;
        }
    }

    auroraos::kernel::panic("aarch64", "Unrecoverable Synchronous Exception", static_cast<uint32_t>(esr));
}

extern "C" void error_handler_c(InterruptFrame* frame) {
    uint64_t esr = 0;
#if defined(__aarch64__) || defined(ARCH_AARCH64)
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
#endif
    uart_puts("[AArch64] FATAL: SError ESR=");
    print_hex64(esr);
    uart_puts(" ELR=");
    print_hex64(frame ? frame->elr : 0ULL);
    uart_puts("\r\n");
    auroraos::kernel::panic("aarch64", "SError", static_cast<uint32_t>(esr));
}
