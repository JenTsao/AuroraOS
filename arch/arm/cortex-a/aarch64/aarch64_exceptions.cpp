#include "../../../boot/interrupts.hpp"
#include "../../../boot/uart.h"
#include "../../../kernel/task/task.hpp"
#include "../../../kernel/core/syscall_dispatcher.hpp"
#include "../gic/gic.hpp"
#include "syscall.hpp"

using auroraos::kernel::gic::GicV2;

extern "C" {
void SysTick_Handler();
void SVC_Handler_C(InterruptFrame* frame);
}

extern "C" InterruptFrame* irq_handler_c(InterruptFrame* frame) {
    if (g_current_tcb_ptr) {
        g_current_tcb_ptr->stack_ptr = reinterpret_cast<uint32_t*>(frame);
    }

    const uint32_t raw_iar = GicV2::acknowledge_interrupt();
    const uint32_t int_id = raw_iar & 0x3FFu;

    // ARM GICv2 §3.2.5: 中断号 >= 1020（如 1023）为伪中断，禁止写 GICC_EOIR
    if (int_id >= 1020u) {
        return frame;
    }

    // ID 30 is typically the generic timer (Non-secure EL1 physical timer) on ARMv8
    if (int_id == 30u) {
        // 电平触发定时器必须重装 CNTP_TVAL_EL0 才能撤销中断线，否则陷入无限中断风暴
        Arch::systick_init(1000);
        SysTick_Handler();
    } else if (int_id == 33u) { // PL011 UART on QEMU virt is SPI 1 (32+1=33)
        // UART handler
    } else {
        // Unhandled interrupt
        uart_puts("[AArch64] Unhandled IRQ\n");
    }

    if (g_next_tcb_ptr && g_next_tcb_ptr != g_current_tcb_ptr) {
        g_current_tcb_ptr = g_next_tcb_ptr;
        if (g_current_tcb_ptr->memory.pgdir_base != 0) {
            Arch::switch_address_space(g_current_tcb_ptr->memory.pgdir_base);
        }
    }

    GicV2::end_of_interrupt(raw_iar);
    return g_current_tcb_ptr ? reinterpret_cast<InterruptFrame*>(g_current_tcb_ptr->stack_ptr) : frame;
}

extern "C" InterruptFrame* svc_handler_c(InterruptFrame* frame) {
    if (g_current_tcb_ptr) {
        g_current_tcb_ptr->stack_ptr = reinterpret_cast<uint32_t*>(frame);
        // 装填阻塞式 IPC 返回槽（对应异常帧中的 x[0]）
        g_current_tcb_ptr->ipc.ipc_ret_slot = reinterpret_cast<uint32_t*>(&frame->x[0]);
    }

    const uint8_t svc_num = static_cast<uint8_t>(frame->x[8]); // AArch64 passes syscall number in x8
    // 全部系统调用（含 SYS_PRINT）统一经 SyscallDispatcher 分发并接受 SyscallValidator 指针校验
    auroraos::kernel::SyscallDispatcher::dispatch(frame, svc_num);

    if (g_next_tcb_ptr && g_next_tcb_ptr != g_current_tcb_ptr) {
        g_current_tcb_ptr = g_next_tcb_ptr;
        if (g_current_tcb_ptr->memory.pgdir_base != 0) {
            Arch::switch_address_space(g_current_tcb_ptr->memory.pgdir_base);
        }
    }
    return g_current_tcb_ptr ? reinterpret_cast<InterruptFrame*>(g_current_tcb_ptr->stack_ptr) : frame;
}

extern "C" void sync_handler_c(InterruptFrame* frame) {
    (void)frame;
    uart_puts("[AArch64] FATAL: Synchronous Exception (Data/Prefetch Abort / MMU Fault)\n");
    while (1)
        ;
}

extern "C" void error_handler_c(InterruptFrame* frame) {
    (void)frame;
    uart_puts("[AArch64] FATAL: SError (System Error)\n");
    while (1)
        ;
}
