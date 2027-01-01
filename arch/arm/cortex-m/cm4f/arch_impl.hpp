#ifndef AURORA_ARCH_CM4F_IMPL_HPP
#define AURORA_ARCH_CM4F_IMPL_HPP

#include <stdint.h>
#include "board.h" // 包含 SYSTEM_CORE_CLOCK
#include "../common/tickless_math.hpp"

// ========================================================
// Cortex-M4F 核心控制寄存器定义
// ========================================================
#define SCB_CPACR (*((volatile uint32_t*)0xE000ED88))   // 协处理器访问控制寄存器
#define SCB_FPCCR (*((volatile uint32_t*)0xE000EF34))   // 浮点上下文控制寄存器 (FP Context Control Register)
#define SCB_ICSR (*((volatile uint32_t*)0xE000ED04))    // 中断控制和状态寄存器
#define SHPR3_PRI_14 (*((volatile uint8_t*)0xE000ED22)) // PendSV 优先级寄存器
#define SHPR3_PRI_15 (*((volatile uint8_t*)0xE000ED23)) // SysTick 优先级寄存器

namespace Arch {

// =====================================================================
// Cortex-M4F 核心寄存器定义 (SysTick)
// =====================================================================
inline volatile uint32_t* const SYST_CSR = reinterpret_cast<volatile uint32_t*>(0xE000E010);
inline volatile uint32_t* const SYST_RVR = reinterpret_cast<volatile uint32_t*>(0xE000E014);
inline volatile uint32_t* const SYST_CVR = reinterpret_cast<volatile uint32_t*>(0xE000E018);

// =====================================================================
// Ambiq Apollo3 STIMER 寄存器定义 (运行在 32.768kHz 晶振下)
// 属于 CTIMER (0x40008000) 子块，依据 apollo3.h / am_hal_stimer.c:
//   STCFG      = +0x140 (CLKSEL[3:0]=3 XTAL 32.768kHz, bit8 COMPARE_A_EN)
//   STTMR      = +0x144 (32-bit free-running counter)
//   SCMPR0     = +0x150 (写入 delta；硬件自动装载 STTMR + delta)
//   STMINTEN   = +0x300 (bit0 COMPAREA)
//   STMINTSTAT = +0x304
//   STMINTCLR  = +0x308 (写 1 清 COMPAREA)
//   NVIC IRQ   = 23 (STIMER_CMPR0_IRQn)
// =====================================================================
namespace tickless = auroraos::arch::cm_tickless;
inline volatile uint32_t* const STIMER_STCFG = reinterpret_cast<volatile uint32_t*>(tickless::kApollo3StimerStcfgAddr);
inline volatile uint32_t* const STIMER_STTMR = reinterpret_cast<volatile uint32_t*>(tickless::kApollo3StimerSttmrAddr);
inline volatile uint32_t* const STIMER_SCMPR0 =
    reinterpret_cast<volatile uint32_t*>(tickless::kApollo3StimerScmpr0Addr);
inline volatile uint32_t* const STIMER_STMINTEN =
    reinterpret_cast<volatile uint32_t*>(tickless::kApollo3StimerStmintenAddr);
inline volatile uint32_t* const STIMER_STMINTCLR =
    reinterpret_cast<volatile uint32_t*>(tickless::kApollo3StimerStmintclrAddr);
inline volatile uint32_t* const NVIC_ISER0 = reinterpret_cast<volatile uint32_t*>(0xE000E100);
inline volatile uint32_t* const NVIC_ICER0 = reinterpret_cast<volatile uint32_t*>(0xE000E180);
inline volatile uint32_t* const NVIC_ICPR0 = reinterpret_cast<volatile uint32_t*>(0xE000E280);

static constexpr uint32_t STIMER_CLKSEL_MASK = tickless::kStimerClkselMask;
static constexpr uint32_t STIMER_CLKSEL_XTAL_32KHZ = tickless::kStimerClkselXtal32kHz;
static constexpr uint32_t STIMER_COMPARE_A_EN = tickless::kStimerCompareAEn;
static constexpr uint32_t STIMER_INT_COMPAREA = tickless::kStimerIntCompareA;
static constexpr uint32_t STIMER_CMPR0_IRQ_BIT = tickless::kApollo3StimerCmpr0IrqBit; // STIMER_CMPR0_IRQn = 23

// =====================================================================
// Cortex-M DWT 寄存器 (Cycle Counter)
// =====================================================================
inline volatile uint32_t* const DEMCR = reinterpret_cast<volatile uint32_t*>(0xE000EDFC);
inline volatile uint32_t* const DWT_CTRL = reinterpret_cast<volatile uint32_t*>(0xE0001000);
inline volatile uint32_t* const DWT_CYCCNT = reinterpret_cast<volatile uint32_t*>(0xE0001004);

// 记录进入休眠时的低频时钟绝对计数值
inline uint32_t sleep_start_cycle = 0;

// ========================================================
// 开启 M4F 硬件浮点运算单元 (FPU) 与硬件 Lazy Stacking (惰性压栈)
// ========================================================
inline void enable_fpu() {
    // 1. 设置 CP10 和 CP11 协处理器的访问权限为全权访问 (Full Access: 0b11 << 20 | 0b11 << 22)
    SCB_CPACR |= (0xF << 20);

    // 2. 开启硬件 FPU 自动状态保存与惰性压栈 (ASPEN = 1, LSPEN = 1)
    //    ASPEN (Bit 31): 异常进入时硬件自动根据 CONTROL.FPCA 分配浮点上下文空间
    //    LSPEN (Bit 30): 惰性状态保存使能，任务第一次实际执行 FPU 指令前不发生实际内存写入
    SCB_FPCCR |= (1UL << 31) | (1UL << 30);

    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

// ========================================================
// 初始化系统架构级中断与调度环境
// ========================================================
inline void init() {
    enable_fpu();

    // 将 PendSV 和 SysTick 的中断优先级设置为最低 (0xFF)
    // 确保系统的上下文切换只在没有其他 high-priority 硬件中断抢占时才发生
    SHPR3_PRI_14 = 0xFF;
    SHPR3_PRI_15 = 0xFF;

    // 启用 DWT 循环计数器，用于 get_cycle()
    *DEMCR |= 0x01000000; // TRCENA = 1
    *DWT_CYCCNT = 0;      // 清零计数器
    *DWT_CTRL |= 1;       // CYCCNTENA = 1

    // 使能 Apollo3 STIMER 32.768kHz 时钟源，确保 STTMR 自由运行
    *STIMER_STCFG = (*STIMER_STCFG & ~STIMER_CLKSEL_MASK) | STIMER_CLKSEL_XTAL_32KHZ;
}

inline uint32_t get_cycle() {
    return *DWT_CYCCNT;
}

inline uint32_t get_cycles_per_us() {
    return SYSTEM_CORE_CLOCK / 1000000;
}

// ── 最大系统调用中断优先级掩码 ───────────────────────────────
// 在 ARMv7E-M (Cortex-M4F / Apollo3) 上，BASEPRI 寄存器用于屏蔽优先级数值大于等于该值的中断。
// 数值越小优先级越高。0x50 允许更高优先级（0x00 ~ 0x4F，如 BLE 硬实时/Zero-Latency ISR）
// 在临界区内正常触发并被响应，显著降低关键中断延迟。
#ifndef CONFIG_MAX_SYSCALL_INTERRUPT_PRIORITY
#define CONFIG_MAX_SYSCALL_INTERRUPT_PRIORITY 0x50U
#endif

// ========================================================
// 底层内联汇编控制
// ========================================================
inline void disable_interrupts() {
    __asm__ volatile("cpsid i" : : : "memory");
}

inline void enable_interrupts() {
    __asm__ volatile("cpsie i" : : : "memory");
}

inline uint32_t irq_save() {
    uint32_t prev_basepri;
    // Must use earlyclobber ("=&r") on prev_basepri: %0 is written before %1 is read,
    // otherwise GCC may alias both to the same register and write 0 to BASEPRI_MAX.
    __asm__ volatile("mrs %0, basepri \n\t"
                     "msr basepri_max, %1 \n\t"
                     : "=&r"(prev_basepri)
                     : "r"(static_cast<uint32_t>(CONFIG_MAX_SYSCALL_INTERRUPT_PRIORITY))
                     : "memory");
    return prev_basepri;
}

inline void irq_restore(uint32_t flags) {
    __asm__ volatile("msr basepri, %0 \n\t" : : "r"(flags) : "memory");
}

#define ARCH_HAS_IN_INTERRUPT 1

inline bool in_interrupt() noexcept {
    uint32_t ipsr = 0;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    const uint32_t exc = ipsr & 0x1FFu;
    return (exc != 0u) && (exc != 11u);
}

inline void wait_for_interrupt() {
    // 睡眠三步曲：
    // 1. dsb (Data Synchronization Barrier): 确保所有写内存操作在睡眠前彻底完成
    // 2. wfi (Wait For Interrupt): 核心下电，进入休眠
    // 3. isb (Instruction Synchronization Barrier): 唤醒后清空流水线，防止预取指令引发错乱
    __asm__ volatile("dsb\n\t"
                     "wfi\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

// ---------------------------------------------------------------------
// SysTick 启停控制 (Tickless 的核心操作)
// ---------------------------------------------------------------------
inline void disable_systick() {
    // 清除 Bit 0 (ENABLE) 和 Bit 1 (TICKINT)，彻底掐断高频心跳中断
    *SYST_CSR &= ~0x00000003;
    // 清空当前计数器，防止恢复时产生多余的触发
    *SYST_CVR = 0;
}

inline void enable_systick() {
    // 恢复 Bit 0 (ENABLE) 和 Bit 1 (TICKINT)，使用处理器时钟 (Bit 2)
    *SYST_CSR |= 0x00000007;
}

// ---------------------------------------------------------------------
// 底层唤醒定时器配置 (连接真实物理世界的时间扭曲)
// ---------------------------------------------------------------------
inline void start_wakeup_timer(uint32_t ticks_to_sleep) {
    const uint32_t sleep_delta = tickless::ticks_to_stimer_delta(ticks_to_sleep);

    // 写 SCMPR0 前必须先关 COMPARE_A_EN，并注意 Apollo3 SCMPR0 接收的是相对增量而非绝对值
    *STIMER_STCFG = (*STIMER_STCFG & ~(STIMER_COMPARE_A_EN | STIMER_CLKSEL_MASK)) | STIMER_CLKSEL_XTAL_32KHZ;
    sleep_start_cycle = *STIMER_STTMR;
    *STIMER_SCMPR0 = sleep_delta;
    *STIMER_STMINTCLR = STIMER_INT_COMPAREA;
    *STIMER_STMINTEN |= STIMER_INT_COMPAREA;
    *STIMER_STCFG |= STIMER_COMPARE_A_EN;

    // NVIC IRQ23（默认高优先级 0 < BASEPRI 0x50）可在 BASEPRI 临界区内真正唤醒 WFI
    *NVIC_ICPR0 = STIMER_CMPR0_IRQ_BIT;
    *NVIC_ISER0 = STIMER_CMPR0_IRQ_BIT;
}

inline uint32_t stop_wakeup_timer() {
    const uint32_t wake_cycle = *STIMER_STTMR;

    *STIMER_STMINTEN &= ~STIMER_INT_COMPAREA;
    *STIMER_STCFG &= ~STIMER_COMPARE_A_EN;
    *STIMER_STMINTCLR = STIMER_INT_COMPAREA;
    *NVIC_ICER0 = STIMER_CMPR0_IRQ_BIT;
    *NVIC_ICPR0 = STIMER_CMPR0_IRQ_BIT;

    return tickless::stimer_elapsed_to_ticks(sleep_start_cycle, wake_cycle);
}

// ========================================================
// 触发软中断，请求上下文切换
// ========================================================
inline void trigger_context_switch() {
    // 直接写 PENDSVSET 位（禁止读改写 ICSR，避免并发误重挂 PENDSTSET/NMIPENDSET）
    SCB_ICSR = (1UL << 28); // 触发 PendSV 中断
    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

// ========================================================
// M4F 任务栈初始化构造器
// ========================================================
// 为新创建的线程伪造一个中断返回时的堆栈快照。
// 对于 M4F 架构，除了 R0-R12, LR, PC, xPSR 外，如果硬件使用了 FPU 延迟压栈，
// EXC_RETURN 的值必须是 0xFFFFFFFD (不带FPU压栈) 或 0xFFFFFFED (带FPU压栈)。
// 这里初始创建任务时，我们按照标准线程模式(Thread Mode + PSP + 无初始FPU快照)配置。
inline uint32_t* init_task_stack(uint32_t* stack_top, void (*entry_point)(void)) {
    uint32_t* stk = stack_top;

    // 1. 模拟硬件自动压栈的上下文 (Exception Frame: 8 words, 8-byte aligned)
    stk--;
    *stk = 0x01000000; // xPSR: 设置 Thumb 位 (T-bit)
    // Exception-return PC must clear bit 0 (Thumb state comes from xPSR.T)
    stk--;
    *stk = reinterpret_cast<uint32_t>(entry_point) & ~1u; // PC: 任务入口地址
    stk--;
    // 硬件异常帧 LR：任务函数若返回则进入安全退出跳板（软保存帧的 EXC_RETURN 仍保留 0xFFFFFFFD）
    *stk = reinterpret_cast<uint32_t>(&aurora_task_exit_trampoline) | 1u; // LR (R14)
    stk--;
    *stk = 0x12121212; // R12
    stk--;
    *stk = 0x03030303; // R3
    stk--;
    *stk = 0x02020202; // R2
    stk--;
    *stk = 0x01010101; // R1
    stk--;
    *stk = 0x00000000; // R0: 传参可以放这里

    // 2. 模拟软件手动压栈的上下文 (被调用者保存寄存器 R4-R11 + EXC_RETURN)
    // 对应 context_switch.S 中的 stmdb r0!, {r4-r11, lr}
    // EXC_RETURN = 0xFFFFFFFD (Bit 4 = 1: 无 FPU 扩展栈帧，惰性加载)
    stk--;
    *stk = 0xFFFFFFFD; // EXC_RETURN (LR) 用于 PendSV 首次恢复时识别 FPU 惰性状态
    stk--;
    *stk = 0x11111111; // R11
    stk--;
    *stk = 0x10101010; // R10
    stk--;
    *stk = 0x09090909; // R9
    stk--;
    *stk = 0x08080808; // R8
    stk--;
    *stk = 0x07070707; // R7
    stk--;
    *stk = 0x06060606; // R6
    stk--;
    *stk = 0x05050505; // R5
    stk--;
    *stk = 0x04040404; // R4

    // 最终返回当前的栈顶指针，存入 TCB 中
    return stk;
}

inline uint32_t* init_thread_stack(void (*task_entry)(void), uint32_t* stack_space, uint32_t stack_size) {
    uintptr_t top_addr = (reinterpret_cast<uintptr_t>(stack_space) + stack_size) & ~static_cast<uintptr_t>(7u);
    uint32_t* top = reinterpret_cast<uint32_t*>(top_addr);
    return init_task_stack(top, task_entry);
}

// ========================================================
// SysTick 初始化
// ========================================================
inline void systick_init(uint32_t hz) {
    *SYST_CSR = 0;                                    // 1. 禁用 SysTick
    *SYST_RVR = (SYSTEM_CORE_CLOCK / hz) - 1;         // 2. 设定重载周期
    *SYST_CVR = 0;                                    // 3. 清零当前值
    *SYST_CSR = (1UL << 2) | (1UL << 1) | (1UL << 0); // 4. 启动 (CLKSOURCE | TICKINT | ENABLE)
}

// ========================================================
// 引导第一个任务
// ========================================================
[[noreturn]] inline void start_first_task(uint32_t* stack_ptr, void (*entry_point)(), uint32_t privilege = 0) {
    __asm__ volatile("ldm  %0!, {r4-r11, lr} \n\t" // 弹出 R4-R11 和 EXC_RETURN
                     "msr  psp, %0           \n\t" // 将更新后的指针写入 PSP
                     "mov  r0, #2            \n\t" // CONTROL = 0b10: Thread mode, use PSP, FPCA=0 (FPU 惰性未激活态)
                     "orr  r0, r0, %2        \n\t" // 合并特权级 (0: Kernel->2, 1: User->3)
                     "cpsie i                \n\t" // 先在特权态开中断，再写 CONTROL 降权
                     "msr  control, r0      \n\t"
                     "isb                    \n\t" // 指令同步屏障
                     "bx   %1                \n\t" // 跳入任务入口（直接 bx，不保存 LR）
                     : "+r"(stack_ptr)
                     : "r"(reinterpret_cast<uint32_t>(entry_point)), "r"(privilege & 1u)
                     : "r0", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "lr", "memory");
    __builtin_unreachable();
}

// =====================================================================
// ARM PMSAv7 (Cortex-M3/M4/M7/M4F) 内存保护单元实现
// 寄存器模型: RNR 选区 / RBAR 地址 / RASR 属性
// =====================================================================
static constexpr uintptr_t MPU_CTRL = 0xE000ED94U;
static constexpr uintptr_t MPU_RNR = 0xE000ED98U;
static constexpr uintptr_t MPU_RBAR = 0xE000ED9CU;
static constexpr uintptr_t MPU_RASR = 0xE000EDA0U;

inline void mpu_configure_region(uint8_t idx, const MpuRegion& r) noexcept {
    auto* rnr = reinterpret_cast<volatile uint32_t*>(MPU_RNR);
    auto* rbar = reinterpret_cast<volatile uint32_t*>(MPU_RBAR);
    auto* rasr = reinterpret_cast<volatile uint32_t*>(MPU_RASR);

    *rnr = idx;
    *rbar = r.base & ~0x1Fu; // 清除低5位配置位

    uint32_t rasr_val = (1u << 0);                                        // ENABLE
    rasr_val |= ((static_cast<uint32_t>(r.size_pow2 - 1u) & 0x1Fu) << 1); // SIZE
    rasr_val |= (static_cast<uint32_t>(r.subregion_disable_mask) & 0xFFu) << 8; // SRD (Sub-Region Disable)
    rasr_val |= (r.ap & 0x7u) << 24;                                      // AP
    if (r.is_device) {
        rasr_val |= (1u << 16); // B=1, C=0 : Device
    } else {
        rasr_val |= (1u << 17) | (1u << 16); // B=1, C=1 : Normal WB
    }
    if (r.execute_never) {
        rasr_val |= (1u << 28); // XN
    }
    *rasr = rasr_val;
    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

inline void mpu_disable_region(uint8_t idx) noexcept {
    auto* rnr = reinterpret_cast<volatile uint32_t*>(MPU_RNR);
    auto* rasr = reinterpret_cast<volatile uint32_t*>(MPU_RASR);
    *rnr = idx;
    *rasr = 0u;
    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

inline void mpu_enable() noexcept {
    auto* ctrl = reinterpret_cast<volatile uint32_t*>(MPU_CTRL);
    auto* shcsr = reinterpret_cast<volatile uint32_t*>(0xE000ED24U);
    *ctrl = (1u << 2) | (1u << 0); // PRIVDEFENA | ENABLE
    *shcsr |= (1u << 16);          // MemFaultEna
    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

inline void mpu_disable() noexcept {
    auto* ctrl = reinterpret_cast<volatile uint32_t*>(MPU_CTRL);
    __asm__ volatile("dmb\n\t" : : : "memory");
    *ctrl = 0;
    __asm__ volatile("dsb\n\t"
                     "isb\n\t"
                     :
                     :
                     : "memory");
}

// =====================================================================
// 动态修改当前特权级
// =====================================================================
inline void set_privilege(uint32_t privilege) {
    uint32_t control;
    __asm__ volatile("mrs %0, control" : "=r"(control));
    if (privilege) {
        control |= 1u; // Set nPRIV
    } else {
        control &= ~1u; // Clear nPRIV
    }
    __asm__ volatile("msr control, %0 \n\t"
                     "isb             \n\t"
                     :
                     : "r"(control)
                     : "memory");
}

inline void switch_address_space(uintptr_t /*pgdir_base*/) noexcept {}

} // namespace Arch

#endif // AURORA_ARCH_CM4F_IMPL_HPP
