#include "../../../boot/interrupts.hpp"
#include "../../../kernel/task/task.hpp"
#include "../../../kernel/task/process.hpp"
#include "../../../kernel/core/arch_api.hpp"
#include "../../../kernel/core/panic.hpp"
#include "../../../kernel/mm/mpu.hpp"

extern "C" {
volatile uint32_t g_rv32_in_trap = 0;
extern TaskControlBlock* volatile g_current_tcb_ptr;
extern TaskControlBlock* volatile g_next_tcb_ptr;

static void rv32_apply_next_task_protection(TaskControlBlock* next) {
    if (!next) {
        return;
    }
    // 同步恢复帧的 mstatus.MPP (bits [12:11]) 以匹配任务特权级：User -> U-mode (0), Kernel -> M-mode (3)
    if (next->stack_ptr) {
        uint32_t* next_frame = static_cast<uint32_t*>(next->stack_ptr);
        const uint32_t mpp = (next->privilege == static_cast<uint32_t>(TaskPrivilege::User)) ? 0x0000u : 0x1800u;
        next_frame[32] = (next_frame[32] & ~0x1800u) | mpp;
    }
    // 切换当前任务的 PMP 进程保护域或单区用户栈沙盒
    if (next->security.process_id != 0u) {
        auroraos::kernel::ProcessManager::instance().apply_task_isolation(next);
    } else {
        for (uint8_t slot = auroraos::kernel::ProcessDomain::FIRST_MPU_SLOT;
             slot < auroraos::kernel::ProcessDomain::LAST_MPU_SLOT; ++slot) {
            MPU::instance().disable_region(slot);
        }
        if (next->memory.size_pow2 > 0) {
            MPU::instance().update_user_sandbox_verified(next->memory.mpu_sandbox);
        }
    }
}

uint32_t* trap_handler_c(uint32_t* sp) {
    // Read mcause
    uint32_t mcause;
    __asm__ volatile("csrr %0, mcause" : "=r"(mcause));

    bool is_interrupt = (mcause & 0x80000000) != 0;
    uint32_t cause = mcause & 0x7FFFFFFF;

    // Save current sp to TCB
    if (g_current_tcb_ptr) {
        g_current_tcb_ptr->stack_ptr = sp;
    }

    if (is_interrupt) {
        g_rv32_in_trap = 1u;
        if (cause == 7) { // Machine Timer Interrupt
            // Acknowledge Timer and schedule next tick
            uint64_t now = Arch::get_mtime();
            // We use tick rate from Kconfig or 1000 Hz if not defined
            uint32_t interval = (Arch::get_cycles_per_us() * 1000000) / 1000;
            uint64_t target = now + interval;

            volatile uint32_t* mtimecmp = reinterpret_cast<volatile uint32_t*>(Arch::CLINT_MTIMECMP);
            mtimecmp[1] = 0xFFFFFFFF;
            mtimecmp[0] = static_cast<uint32_t>(target & 0xFFFFFFFF);
            mtimecmp[1] = static_cast<uint32_t>(target >> 32);

            SysTick_Handler();
        } else if (cause == 3) { // Machine Software Interrupt (Context Switch / PendSV equivalent)
            // Acknowledge MSIP
            *reinterpret_cast<volatile uint32_t*>(Arch::CLINT_MSIP) = 0;

            // SysTick_Handler or yielding tasks set g_next_tcb_ptr.
            // Update g_current_tcb_ptr, mstatus.MPP, and per-task PMP sandbox.
            if (g_next_tcb_ptr) {
                g_current_tcb_ptr = g_next_tcb_ptr;
                rv32_apply_next_task_protection(g_current_tcb_ptr);
            }
        }
        g_rv32_in_trap = 0u;
    } else {
        if (cause == 8 || cause == 11) { // ECALL from U-mode (8) or M-mode (11)
            // Move mepc past ecall instruction (4 bytes)
            sp[31] += 4; // mepc is at index 31

            // Map RISC-V arguments a0-a7 (x10-x17) to Syscall Arguments
            InterruptFrame frame;
            frame.arg0 = sp[9];     // x10 (a0)
            frame.arg1 = sp[10];    // x11 (a1)
            frame.arg2 = sp[11];    // x12 (a2)
            frame.arg3 = sp[12];    // x13 (a3)
            frame.pc = sp[31] - 4;  // PC of ecall
            frame.svc_num = sp[16]; // a7 (x17) is syscall number

            // frame 只是本函数的栈上副本，任务真正的 a0 保存在 trap 帧里（x10 →
            // sp[9]，见 trap_vector.S）。阻塞式 IPC 需要在任务被唤醒后把结果写回
            // 返回寄存器，所以返回槽必须指向这份随任务栈保留的持久位置。
            if (g_current_tcb_ptr) {
                g_current_tcb_ptr->ipc.ipc_ret_slot = &sp[9];
            }

            SVC_Handler_C(&frame);

            // 把系统调用返回值写回保存的 a0。此前 frame 是局部副本，所有 SVC 的
            // 返回值都随 trap_handler_c 的栈帧销毁而丢失，用户态永远读不到结果。
            sp[9] = frame.arg0;
        } else {
            // Other faults
            extern void uart_puts(const char*);
            uint32_t mtval = 0;
            __asm__ volatile("csrr %0, mtval" : "=r"(mtval));

            auto print_hex = [](uint32_t val) {
                char buf[11];
                buf[0] = '0';
                buf[1] = 'x';
                for (int i = 7; i >= 0; i--) {
                    uint32_t nibble = (val >> (i * 4)) & 0xF;
                    buf[2 + (7 - i)] = nibble < 10 ? '0' + nibble : 'A' + (nibble - 10);
                }
                buf[10] = '\0';
                uart_puts(buf);
            };

            uart_puts("\r\n[Fault] RISC-V Exception mcause=");
            print_hex(mcause);
            uart_puts(" mepc=");
            print_hex(sp[31]);
            uart_puts(" mtval=");
            print_hex(mtval);
            uart_puts(" mstatus=");
            print_hex(sp[32]);
            uart_puts("\r\n");

            // 若异常源自 U-mode 用户态，按进程级隔离终止违规进程（或单任务）并切换至下一就绪任务
            const bool from_umode = ((sp[32] & 0x1800u) == 0u);
            if (from_umode && g_current_tcb_ptr) {
                TaskControlBlock* offending = g_current_tcb_ptr;
                if (offending->security.process_id != 0u) {
                    auroraos::kernel::ProcessManager::instance().terminate_process(offending->security.process_id, -1,
                                                                                   mcause);
                } else {
                    Scheduler::instance().terminate_task(offending->scheduler.id);
                }
                Scheduler::instance().schedule();
                if (g_next_tcb_ptr && g_next_tcb_ptr != offending) {
                    *reinterpret_cast<volatile uint32_t*>(Arch::CLINT_MSIP) = 0;
                    g_current_tcb_ptr = g_next_tcb_ptr;
                    rv32_apply_next_task_protection(g_current_tcb_ptr);
                    return static_cast<uint32_t*>(g_current_tcb_ptr->stack_ptr);
                }
            }

            auroraos::kernel::panic("rv32", "Unrecoverable RISC-V Kernel Fault", mcause);
        }
    }

    // Return the (possibly updated) stack pointer
    if (g_current_tcb_ptr) {
        return static_cast<uint32_t*>(g_current_tcb_ptr->stack_ptr);
    }
    return sp;
}
}
