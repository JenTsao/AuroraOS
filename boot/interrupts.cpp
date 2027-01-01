#include "interrupts.hpp"
#include "uart.h"
#include "task.hpp"
#include "syscall.hpp"
#include "../kernel/core/syscall_dispatcher.hpp"
#include "../kernel/core/panic.hpp"
#include "timer.hpp"
#include "work_queue.hpp"
#include "mpu.hpp"
#include "../kernel/core/cspace.hpp"
#include "../kernel/core/ipc.hpp"
#include "../kernel/core/audit.hpp"
#include "../kernel/task/process.hpp"
using auroraos::kernel::CSpace;
#include "frame_scheduler_v2.hpp"
#include "../metrics/metrics.hpp"

volatile uint32_t isr_enter_cycle = 0;

// =====================================================================
// 软件周期计数器 — 供 Cortex-M0+ 使用（无 DWT CYCCNT）
// 在 SysTick_Handler 中每次 tick 递增，精度为 1 tick（1ms）
// =====================================================================
volatile uint32_t g_sw_cycle_count = 0;

// 供 PendSV 汇编读取的两个全局 TCB 指针
// 声明为非 volatile：汇编直接使用符号地址，编译器临界区内通过 Arch:: 保护
extern "C" {
TaskControlBlock* volatile g_current_tcb_ptr = nullptr;
TaskControlBlock* volatile g_next_tcb_ptr = nullptr;
volatile uint32_t g_switch_start_cycle = 0;

// 由 PendSV_Handler 调用的 MPU 动态沙盒 / 进程域切换
// RISC-V 不使用 ARM MPU 路径: PMP 入口由 trap.cpp 在任务切换时统一管理
void mpu_switch_sandbox(TaskControlBlock* next) {
#if !defined(ARCH_RISCV32)
    if (next && next->security.process_id != 0u) {
        auroraos::kernel::ProcessManager::instance().apply_task_isolation(next);
        return;
    }
#if defined(CONFIG_BOARD_LM3S6965_QB)
    (void)next;
#else
    // 非进程绑定的任务：清理可能由前一个用户进程遗留的 slots 4..6，并按需刷新 slot 7
    for (uint8_t slot = auroraos::kernel::ProcessDomain::FIRST_MPU_SLOT;
         slot < auroraos::kernel::ProcessDomain::LAST_MPU_SLOT; ++slot) {
        MPU::instance().disable_region(slot);
    }
    if (next && next->memory.size_pow2 > 0) {
        MPU::instance().update_user_sandbox_verified(next->memory.mpu_sandbox);
    }
#endif
#else
    (void)next;
#endif
}

void pendsv_metrics_hook() {
    if (g_switch_start_cycle > 0) {
        Metrics::record(METRIC_CTX_SWITCH, Arch::get_cycle() - g_switch_start_cycle);
        g_switch_start_cycle = 0;
    }
}
}

// 系统 Tick 计数器（全局可见，供 lwIP OSAL 等读取系统时间）
volatile uint32_t tick_count = 0;

// 供 Scheduler::compensate_ticks() 在 Tickless 唤醒后同步补偿全局时钟与帧调度器
extern "C" void kernel_compensate_global_ticks(uint32_t skipped_ticks) {
    tick_count += skipped_ticks;
    g_sw_cycle_count += skipped_ticks;
    FrameSchedulerV2::instance().on_tick(skipped_ticks);
}

// 任务入口函数返回时的安全兜底跳板（防止返回非法 LR=0xFFFFFFFD / ra=0 触发 Fault）
extern "C" [[noreturn]] void aurora_task_exit_trampoline(void) {
    sys_exit();
    while (true) {
        Arch::wait_for_interrupt();
    }
}

// 用户态信号返回跳板（位于只读可执行 .text/Flash，供非特权态 signal handler 返回后执行 SYS_SIGRETURN）
extern "C" void aurora_user_sigreturn_trampoline(void) {
    sys_sigreturn();
    sys_exit();
}

extern "C" {
// ================================================================
// SVC 分发处理函数（由 boot.S 中的 SVC_Handler 调用）
// frame 是硬件自动压栈的寄存器快照，通过它读取系统调用参数
// ================================================================
void SVC_Handler_C(InterruptFrame* frame) {
    isr_enter_cycle = Arch::get_cycle();
#if defined(ARCH_RISCV32)
    const uint8_t svc_number = static_cast<uint8_t>(frame->svc_num);
#elif defined(ARCH_AARCH64)
    const uint8_t svc_number = static_cast<uint8_t>(frame->x[8]);
#else
    // 通过 PC 回溯到 SVC 指令，提取 8 位系统调用号（先校验 PC >= 2 防低地址解引用）
    if (frame->pc < 2u) {
        auroraos::kernel::SyscallDispatcher::dispatch(frame, 0xFFu);
        return;
    }
    const uint16_t svc_instr = reinterpret_cast<const uint16_t*>(frame->pc)[-1];
    const uint8_t svc_number = static_cast<uint8_t>(svc_instr & 0xFF);
#endif

#if !defined(ARCH_RISCV32) && !defined(ARCH_AARCH64)
    // 【阻塞式系统调用的返回值投递】记下本异常帧内 r0 的位置。Cortex-M 上所有
    // 任务都以 CONTROL.SPSEL=1 运行在自己的 PSP 栈上，SVC 的异常帧由硬件压入
    // PSP，所以即便任务随后被 PendSV 挂起，frame 依旧指向它自己栈上的有效快照。
    // IPC 的终态唤醒点据此把真实结果写回，任务恢复时才不会停留在 Blocked。
    // RV32/AArch64 的 frame 是 trap 入口栈上的临时副本，槽位改由各 arch 入口提供。
    TaskControlBlock* svc_caller = Scheduler::instance().get_current_tcb();
    if (svc_caller) {
        svc_caller->ipc.ipc_ret_slot = &frame->arg0;
    }
#endif

    // 获取当前任务的栈边界，用于参数指针校验
    auroraos::kernel::SyscallDispatcher::dispatch(frame, svc_number);
}

// ================================================================
// 内存管理异常处理（捕捉 MPU 违规访问；仅 Cortex-M 使用）
// ================================================================
#if !defined(ARCH_AARCH64) && !defined(ARCH_RISCV32)
static void aurora_dbg_print_hex(uint32_t v) {
    uart_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint32_t nibble = (v >> shift) & 0xF;
        uart_putc(nibble < 10 ? ('0' + nibble) : ('A' + nibble - 10));
    }
}

#if !defined(BOARD_MCU_STM32L031K6)
// ARMv7-M: MemManage 有独立异常号
void MemManage_Handler(void) {
    volatile uint32_t* cfsr = reinterpret_cast<volatile uint32_t*>(0xE000ED28U);
    volatile uint32_t* mmfar = reinterpret_cast<volatile uint32_t*>(0xE000ED34U);
    uint32_t cfsr_val = *cfsr;
    uint32_t mmfar_val = *mmfar;
    *cfsr = cfsr_val; // W1C 清除已锁存的故障位，避免污染后续故障诊断
    uart_puts("\r\n[MemManage_Handler] Memory Protection Violation Detected! \r\n");
    uart_puts("CFSR = ");
    aurora_dbg_print_hex(cfsr_val);
    uart_puts("\r\n");
    uart_puts("MMFAR= ");
    aurora_dbg_print_hex(mmfar_val);
    uart_puts("\r\n");
    uart_puts("Access Denied! Offending thread terminated by kernel.\r\n");

    TaskControlBlock* current = Scheduler::instance().get_current_tcb();
    if (!current) {
        auroraos::kernel::panic("fault", "MemManage without active task", cfsr_val);
    }
    if (current->security.process_id != 0u) {
        // 进程级故障隔离：终止违规进程内的全部线程并记录故障码，不影响其他进程
        auroraos::kernel::ProcessManager::instance().terminate_process(current->security.process_id, -1, cfsr_val);
    } else {
        Scheduler::instance().terminate_task(current->scheduler.id);
    }
    Scheduler::instance().schedule();
    // 若无可切换的其它就绪任务，必须停机而非返回原违规指令引发无限 MemManage 循环
    if (g_next_tcb_ptr == nullptr || g_next_tcb_ptr == current) {
        auroraos::kernel::panic("fault", "MemManage: no runnable task left", cfsr_val);
    }
    return;
}

// ================================================================
// 故障诊断寄存器 dump
//
// 为什么需要：HardFault 是下级故障（MemManage/BusFault/UsageFault）
// 无法处理时**升级**上来的，但升级并不会清掉 CFSR——真正的错因位和异常
// 栈帧里的 PC/LR 都还在现场。此前本函数只打一行字就死循环，等于每次都把
// 答案扔掉，CI 只能看到「红了一坨」。
// 下面把 CFSR 位域解成名字，并把硬件压栈的 8 字帧原样倒出来。
// ================================================================
static inline uint32_t aurora_fault_read_msp() {
    uint32_t v;
    __asm__ volatile("mrs %0, msp" : "=r"(v));
    return v;
}

static inline uint32_t aurora_fault_read_psp() {
    uint32_t v;
    __asm__ volatile("mrs %0, psp" : "=r"(v));
    return v;
}

static inline uint32_t aurora_fault_read_reg(uint32_t addr) {
    return *reinterpret_cast<volatile uint32_t*>(addr);
}

// CFSR (0xE000ED28) 位域（ARMv7-M ARM §B3.2.15）：
//   [7:0]   MMFSR (MemManage)
//   [15:8]  BFSR  (BusFault)
//   [31:16] UFSR  (UsageFault)
static void aurora_dump_cfsr(uint32_t cfsr) {
    uart_puts("  CFSR bits: ");
    if (cfsr == 0) {
        uart_puts("(none)\r\n");
        return;
    }

    struct Flag {
        uint8_t bit;
        const char* name;
    };

    const Flag flags[] = {
        {0, "IACCVIOL(MM)"},      {1, "DACCVIOL(MM)"},    {3, "MUNSTKERR(MM)"},  {4, "MSTKERR(MM)"},
        {5, "MLSPERR(MM)"},       {7, "MMARVALID(MM)"},   {8, "IBUSERR(BUS)"},   {9, "PRECISERR(BUS)"},
        {10, "IMPRECISERR(BUS)"}, {11, "UNSTKERR(BUS)"},  {12, "STKERR(BUS)"},   {13, "LSPERR(BUS)"},
        {15, "BFARVALID(BUS)"},   {16, "UNDEFINSTR(US)"}, {17, "INVSTATE(US)"},  {18, "INVPC(US)"},
        {19, "NOCP(US)"},         {24, "UNALIGNED(US)"},  {25, "DIVBYZERO(US)"},
    };
    bool any = false;
    for (const Flag& f : flags) {
        if ((cfsr & (1u << f.bit)) != 0) {
            if (any) {
                uart_puts(" | ");
            }
            uart_puts(f.name);
            any = true;
        }
    }
    if (!any) {
        uart_puts("(no known bit set) ");
        aurora_dbg_print_hex(cfsr);
    }
    uart_puts("\r\n");
}

static void aurora_dump_fault_context(const InterruptFrame* frame, uint32_t exc_return) {
    constexpr uint32_t kCfsrAddr = 0xE000ED28U;
    constexpr uint32_t kHfsrAddr = 0xE000ED2CU;
    constexpr uint32_t kBfarAddr = 0xE000ED38U;
    constexpr uint32_t kMmfarAddr = 0xE000ED34U;

    const uint32_t cfsr = aurora_fault_read_reg(kCfsrAddr);
    const uint32_t hfsr = aurora_fault_read_reg(kHfsrAddr);
    const uint32_t bfar = aurora_fault_read_reg(kBfarAddr);
    const uint32_t mmfar = aurora_fault_read_reg(kMmfarAddr);

    uart_puts("  CFSR = ");
    aurora_dbg_print_hex(cfsr);
    uart_puts("\r\n");
    aurora_dump_cfsr(cfsr);

    uart_puts("  HFSR = ");
    aurora_dbg_print_hex(hfsr);
    uart_puts("\r\n");
    // ARMv7-M ARM §B3.2.16 HFSR: bit31=DEBUGEVT, bit30=FORCED, bit1=VECTTBL
    uart_puts("  HFSR bits: ");
    if ((hfsr & (1u << 31)) != 0) {
        uart_puts("DEBUGEVT ");
    }
    if ((hfsr & (1u << 30)) != 0) {
        uart_puts("FORCED(escalated from lower-priority fault) ");
    }
    if ((hfsr & (1u << 1)) != 0) {
        uart_puts("VECTTBL(read of vector table failed) ");
    }
    uart_puts("\r\n");

    uart_puts("  BFAR = ");
    aurora_dbg_print_hex(bfar);
    uart_puts("  MMFAR = ");
    aurora_dbg_print_hex(mmfar);
    uart_puts("\r\n");

    uart_puts("  MSP  = ");
    aurora_dbg_print_hex(aurora_fault_read_msp());
    uart_puts("  PSP  = ");
    aurora_dbg_print_hex(aurora_fault_read_psp());
    uart_puts("  EXC_RET = ");
    aurora_dbg_print_hex(exc_return);
    uart_puts((exc_return & 0x4u) ? " (PSP/Thread)\r\n" : " (MSP/Handler)\r\n");

    if (!frame) {
        return;
    }

    uart_puts("  --- stacked exception frame ---\r\n");
    uart_puts("  R0  = ");
    aurora_dbg_print_hex(frame->r0);
    uart_puts("  R1  = ");
    aurora_dbg_print_hex(frame->r1);
    uart_puts("\r\n");
    uart_puts("  R2  = ");
    aurora_dbg_print_hex(frame->r2);
    uart_puts("  R3  = ");
    aurora_dbg_print_hex(frame->r3);
    uart_puts("\r\n");
    uart_puts("  R12 = ");
    aurora_dbg_print_hex(frame->r12);
    uart_puts("\r\n");

    uart_puts("  LR  = ");
    aurora_dbg_print_hex(frame->lr);
    if ((frame->lr & 0xFFFFFFF0u) == 0xFFFFFFF0u) {
        uart_puts("  <EXC_RETURN: ");
        uart_puts((frame->lr & 0x4u) ? "thread/PSP, " : "handler/MSP, ");
        uart_puts((frame->lr & 0x10u) ? "no-FPU" : "FPU-active");
        uart_puts(">");
    }
    uart_puts("\r\n");

    uart_puts("  PC  = ");
    aurora_dbg_print_hex(frame->pc);
    uart_puts("\r\n");

    uart_puts("  xPSR= ");
    aurora_dbg_print_hex(frame->psr);
    uart_puts("  IPSR=");
    aurora_dbg_print_hex(frame->psr & 0x1FFu);
    uart_puts("\r\n");
}

static bool aurora_try_isolate_user_fault(uint32_t exc_return) {
    // 仅当故障源自 Thread/PSP 且当前任务为非特权 User 任务时允许隔离终止，
    // 内核/Handler 态故障必须走 panic 停机，禁止带病继续运行。
    if ((exc_return & 0x4u) == 0u) {
        return false;
    }
    TaskControlBlock* current = Scheduler::instance().get_current_tcb();
    if (!current || current->privilege != static_cast<uint32_t>(TaskPrivilege::User)) {
        return false;
    }
    Scheduler::instance().terminate_task(current->scheduler.id);
    Scheduler::instance().schedule();
    return (g_next_tcb_ptr != nullptr && g_next_tcb_ptr != current);
}

extern "C" __attribute__((used)) void HardFault_Handler_C(const InterruptFrame* frame, uint32_t exc_return) {
    uart_puts("\r\n[HardFault_Handler] Hard Fault Detected!\r\n");
    aurora_dump_fault_context(frame, exc_return);
    auroraos::kernel::panic("fault", "HardFault", frame ? frame->pc : 0u);
}

__attribute__((naked)) void HardFault_Handler(void) {
    __asm__ volatile("tst lr, #4 \n\t"
                     "ite eq \n\t"
                     "mrseq r0, msp \n\t"
                     "mrsne r0, psp \n\t"
                     "mov r1, lr \n\t"
                     "b HardFault_Handler_C \n\t");
}

extern "C" __attribute__((used)) void BusFault_Handler_C(const InterruptFrame* frame, uint32_t exc_return) {
    volatile uint32_t* cfsr = reinterpret_cast<volatile uint32_t*>(0xE000ED28U);
    const uint32_t cfsr_val = *cfsr;
    *cfsr = cfsr_val; // W1C 清除故障锁存位
    uart_puts("\r\n[BusFault_Handler] Bus Fault Detected!\r\n");
    aurora_dump_fault_context(frame, exc_return);
    if (aurora_try_isolate_user_fault(exc_return)) {
        uart_puts("Offending user task terminated by kernel.\r\n");
        return;
    }
    auroraos::kernel::panic("fault", "BusFault", cfsr_val);
}

__attribute__((naked)) void BusFault_Handler(void) {
    __asm__ volatile("tst lr, #4 \n\t"
                     "ite eq \n\t"
                     "mrseq r0, msp \n\t"
                     "mrsne r0, psp \n\t"
                     "mov r1, lr \n\t"
                     "b BusFault_Handler_C \n\t");
}

extern "C" __attribute__((used)) void UsageFault_Handler_C(const InterruptFrame* frame, uint32_t exc_return) {
    volatile uint32_t* cfsr = reinterpret_cast<volatile uint32_t*>(0xE000ED28U);
    const uint32_t cfsr_val = *cfsr;
    *cfsr = cfsr_val;
    uart_puts("\r\n[UsageFault_Handler] Usage Fault Detected!\r\n");
    aurora_dump_fault_context(frame, exc_return);
    if (aurora_try_isolate_user_fault(exc_return)) {
        uart_puts("Offending user task terminated by kernel.\r\n");
        return;
    }
    auroraos::kernel::panic("fault", "UsageFault", cfsr_val);
}

__attribute__((naked)) void UsageFault_Handler(void) {
    __asm__ volatile("tst lr, #4 \n\t"
                     "ite eq \n\t"
                     "mrseq r0, msp \n\t"
                     "mrsne r0, psp \n\t"
                     "mov r1, lr \n\t"
                     "b UsageFault_Handler_C \n\t");
}

void NMI_Handler(void) {
    auroraos::kernel::panic("fault", "Non-Maskable Interrupt");
}
#else
// ARMv6-M (Cortex-M0+): MemManage/BusFault/UsageFault 全部合并到 HardFault
// 由 cm0plus/boot.S 中的 HardFault_Handler 汇编入口传入真实异常栈帧与 EXC_RETURN
extern "C" __attribute__((used)) void MemManage_Handler_C(const InterruptFrame* frame, uint32_t exc_return) {
    uart_puts("\r\n[HardFault] Fault on Cortex-M0+\r\n");
    if (frame) {
        uart_puts("  PC = ");
        aurora_dbg_print_hex(frame->pc);
        uart_puts("  LR = ");
        aurora_dbg_print_hex(frame->lr);
        uart_puts("\r\n");
    }

    // 仅当故障发生于 Thread/PSP 用户任务时隔离终止；内核/MSP 故障直接 panic
    TaskControlBlock* current = Scheduler::instance().get_current_tcb();
    if ((exc_return & 0x4u) != 0u && current && current->privilege == static_cast<uint32_t>(TaskPrivilege::User)) {
        uart_puts("Access Denied! Offending user thread terminated by kernel.\r\n");
        Scheduler::instance().terminate_task(current->scheduler.id);
        Scheduler::instance().schedule();
        if (g_next_tcb_ptr != nullptr && g_next_tcb_ptr != current) {
            return;
        }
    }
    auroraos::kernel::panic("fault", "Unrecoverable Cortex-M0+ HardFault", frame ? frame->pc : 0u);
}
#endif
#endif // !ARCH_AARCH64 && !ARCH_RISCV32
}

// ================================================================
// SysTick 中断：系统心跳，驱动两件事：
//   1. tick_update()  — 将到期的休眠任务唤醒（设为 Ready）
//   2. schedule()     — 每 10ms 触发一次调度：
//                       * 高优先级任务唤醒后立即抢占低优先级
//                       * 同级任务轮转时间片
// ================================================================

#ifdef CONFIG_WATCHDOG
#include "../kernel/core/watchdog_manager.hpp"
#endif

void SysTick_Handler(void) {
    isr_enter_cycle = Arch::get_cycle();
    g_sw_cycle_count++; // 软件周期计数器递增（M0+ 无 DWT 时用此替代）
    tick_count++;

    // 1. 驱动软件定时器引擎
    TimerManager::instance().on_tick();

    // 2. 【核心注入】驱动蓝河帧感知时钟窗 (计算 33ms 边界)
    FrameSchedulerV2::instance().on_tick(1); // 1 tick = 1ms at 1000Hz

    Scheduler& sched = Scheduler::instance();
    sched.tick_update();

#ifdef CONFIG_WATCHDOG
    // 3. 软件看门狗 tick 驱动（硬件 WDT 由硬件独立计时，此处无操作）
    //    软件 WDT（QEMU 等无物理看门狗平台）在此递减计数器
    {
        WatchdogDriver* wdt = WatchdogManager::instance().get_driver();
        if (wdt && wdt->on_tick()) {
            WatchdogManager::instance().disable();
            auroraos::kernel::panic("watchdog", "Software watchdog timeout");
        }
    }
#endif

    // 移除 5ms 强制约束，改为每个 SysTick 周期 (1ms) 都触发时间片重新评估
    // 保障蓝河帧感知时钟窗等硬实时机制在边界处 0ms 延迟立即抢占
    sched.schedule();
}
