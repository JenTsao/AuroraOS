#ifndef ARCH_IMPL_HPP
#define ARCH_IMPL_HPP

#include <stdint.h>
#include "board.h"
#include "../common/tickless_math.hpp"

// 软件周期计数器 — 供 M0+ 使用（无 DWT CYCCNT）
// 定义在 interrupts.cpp（全局作用域）
extern volatile uint32_t g_sw_cycle_count;

// =====================================================================
// ARMv6-M (Cortex-M0+) 架构抽象层
//
// 与 M4 (ARMv7E-M) 的关键差异：
//   - 仅 Thumb 指令集（无 Thumb-2 32位指令）
//   - 只能访问低寄存器 r0-r7（STM/LDM 仅 r4-r7）
//   - 无 ITE 条件块、无 BFI 位域插入
//   - 无 ISB/DSB 屏障（DMB 可用）
//   - 无 DWT 周期计数器（用软件计数替代）
//   - CONTROL 寄存器仅 bit 0 (nPRIV) 可写
//   - MemManage/BusFault/UsageFault 全部合并到 HardFault
//   - MPU 为 PMSAv6-SC（本实现暂不启用）
// =====================================================================
namespace Arch {

// ── Cortex-M0+ 核心寄存器地址 ──────────────────────────────────
// NVIC/SCB 寄存器在 M0+ 上地址相同（ARMv6-M 兼容子集）
namespace tickless = auroraos::arch::cm_tickless;
static constexpr uintptr_t ICSR_ADDR = tickless::kIcsrAddr;
static constexpr uint32_t ICSR_PENDSVSET = tickless::kIcsrPendsvset;
static constexpr uint32_t ICSR_PENDSTCLR = tickless::kIcsrPendstclr;

// SysTick 寄存器（ARMv6-M 与 ARMv7-M 相同）
static constexpr uintptr_t SYST_CSR_ADDR = tickless::kSystCsrAddr;
static constexpr uintptr_t SYST_RVR_ADDR = tickless::kSystRvrAddr;
static constexpr uintptr_t SYST_CVR_ADDR = tickless::kSystCvrAddr;
static constexpr uint32_t SYST_CSR_ENABLE = tickless::kSystCsrEnable;
static constexpr uint32_t SYST_CSR_TICKINT = tickless::kSystCsrTickint;
static constexpr uint32_t SYST_CSR_CLKSOURCE = tickless::kSystCsrClksource;
static constexpr uint32_t SYST_CSR_COUNTFLAG = tickless::kSystCsrCountflag;

// EXC_RETURN 常量
static constexpr uint32_t EXC_RETURN_PSP = 0xFFFFFFFDU;
static constexpr uint32_t XPSR_THUMB = 0x01000000U;

// =====================================================================
// 底层内联汇编 — 中断控制
// M0+ 支持 CPSID I / CPSIE I（与 M4 相同）
// =====================================================================
inline void disable_interrupts() {
    __asm__ volatile("cpsid i" : : : "memory");
}

inline void enable_interrupts() {
    __asm__ volatile("cpsie i" : : : "memory");
}

inline uint32_t irq_save() {
    uint32_t flags;
    __asm__ volatile("mrs %0, primask \n\t"
                     "cpsid i         \n\t"
                     : "=r"(flags)
                     :
                     : "memory");
    return flags;
}

inline void irq_restore(uint32_t flags) {
    __asm__ volatile("msr primask, %0 \n\t" : : "r"(flags) : "memory");
}

#define ARCH_HAS_IN_INTERRUPT 1

inline bool in_interrupt() noexcept {
    uint32_t ipsr = 0;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    const uint32_t exc = ipsr & 0x3Fu;
    return (exc != 0u) && (exc != 11u);
}

inline void wait_for_interrupt() {
    __asm__ volatile("wfi" : : : "memory");
}

// =====================================================================
// 性能度量 — 基于 SysTick 的软件+硬件混合周期计数器
// M0+ 无 DWT CYCCNT，利用 g_sw_cycle_count (1ms tick) + SysTick CVR
// 合成真实 CPU 周期计数，与 get_cycles_per_us() 量纲完全一致。
// =====================================================================

inline uint32_t get_cycle() {
    constexpr uint32_t cycles_per_ms = BOARD_SYSCLK_FREQ / 1000U;
    volatile uint32_t* syst_rvr = reinterpret_cast<volatile uint32_t*>(SYST_RVR_ADDR);
    volatile uint32_t* syst_cvr = reinterpret_cast<volatile uint32_t*>(SYST_CVR_ADDR);
    const uint32_t ticks = g_sw_cycle_count;
    const uint32_t reload = *syst_rvr;
    const uint32_t cvr = *syst_cvr;
    const uint32_t elapsed = (reload >= cvr) ? (reload - cvr) : 0u;
    return ticks * cycles_per_ms + elapsed;
}

inline uint32_t get_cycles_per_us() {
    constexpr uint32_t mhz = BOARD_SYSCLK_FREQ / 1000000U;
    return (mhz > 0u) ? mhz : 1u;
}

// =====================================================================
// SysTick 初始化 — 与 M4 相同的寄存器，无 DWT 初始化
// =====================================================================
inline void systick_init(uint32_t hz) {
    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(SYST_CSR_ADDR);
    volatile uint32_t* syst_rvr = reinterpret_cast<volatile uint32_t*>(SYST_RVR_ADDR);
    volatile uint32_t* syst_cvr = reinterpret_cast<volatile uint32_t*>(SYST_CVR_ADDR);

    *syst_csr = 0;                                                       // 1. 禁用
    *syst_rvr = (BOARD_SYSCLK_FREQ / hz) - 1;                            // 2. 重载值
    *syst_cvr = 0;                                                       // 3. 清零
    *syst_csr = SYST_CSR_CLKSOURCE | SYST_CSR_TICKINT | SYST_CSR_ENABLE; // 4. 启动
    // 注意：M0+ 无 DWT，跳过 init_dwt()
}

inline void disable_systick() {
    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(SYST_CSR_ADDR);
    *syst_csr &= ~SYST_CSR_ENABLE;
}

inline void enable_systick() {
    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(SYST_CSR_ADDR);
    *syst_csr |= SYST_CSR_ENABLE;
}

// =====================================================================
// Tickless Idle: 唤醒定时器
// M0+ 无 DWT，使用 SysTick 重载与 COUNTFLAG/CVR 计算经过的 tick 数
// =====================================================================
inline uint32_t sleep_reload_cycles = 0;

inline void start_wakeup_timer(uint32_t ticks) {
    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(SYST_CSR_ADDR);
    volatile uint32_t* syst_rvr = reinterpret_cast<volatile uint32_t*>(SYST_RVR_ADDR);
    volatile uint32_t* syst_cvr = reinterpret_cast<volatile uint32_t*>(SYST_CVR_ADDR);

    constexpr uint32_t ticks_per_ms = BOARD_SYSCLK_FREQ / 1000U;
    constexpr uint32_t max_ticks = 0xFFFFFFU / ticks_per_ms;

    if (ticks == 0U) {
        ticks = 1U;
    } else if (ticks > max_ticks) {
        ticks = max_ticks;
    }

    sleep_reload_cycles = ticks * ticks_per_ms;
    *syst_rvr = sleep_reload_cycles - 1U;
    *syst_cvr = 0U; // 同时清 COUNTFLAG 与 CVR
    // disable_systick() 已清 ENABLE，这里必须重新置位 ENABLE 才能在 WFI 期间计数并唤醒
    *syst_csr |= SYST_CSR_ENABLE | SYST_CSR_TICKINT;
}

inline uint32_t stop_wakeup_timer() {
    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(SYST_CSR_ADDR);
    volatile uint32_t* syst_rvr = reinterpret_cast<volatile uint32_t*>(SYST_RVR_ADDR);
    volatile uint32_t* syst_cvr = reinterpret_cast<volatile uint32_t*>(SYST_CVR_ADDR);
    volatile uint32_t* icsr = reinterpret_cast<volatile uint32_t*>(ICSR_ADDR);

    // 先读 CSR 快照 COUNTFLAG，再关闭 ENABLE 冻结 CVR
    const uint32_t csr = *syst_csr;
    *syst_csr = csr & ~SYST_CSR_ENABLE;
    const uint32_t cvr = *syst_cvr;

    if ((csr & SYST_CSR_COUNTFLAG) != 0U) {
        // 避免 PowerManager 补偿 sleep tick 后，irq_restore 时 SysTick_Handler 再重复计 1 tick
        *icsr = ICSR_PENDSTCLR;
    }

    constexpr uint32_t ticks_per_ms = BOARD_SYSCLK_FREQ / 1000U;
    // 恢复正常 1ms 心跳
    *syst_rvr = ticks_per_ms - 1U;
    *syst_cvr = 0U;

    return tickless::calc_systick_wakeup_elapsed_ticks(sleep_reload_cycles, csr, cvr, ticks_per_ms);
}

// =====================================================================
// 上下文切换触发 — 与 M4 相同（ICSR 寄存器地址相同）
// =====================================================================
inline void trigger_context_switch() {
    *reinterpret_cast<volatile uint32_t*>(ICSR_ADDR) = ICSR_PENDSVSET;
}

// =====================================================================
// 硬件线程初始栈帧伪造
//
// ARMv6-M 异常返回时硬件自动从 PSP 弹出 8 个 word:
//   r0, r1, r2, r3, r12, lr, pc, xPSR
//
// PendSV_Handler 手动保存/恢复 r4-r7（仅低寄存器）。
// 栈帧布局:
//   [top]  xPSR  (Thumb bit 必须置位)
//          PC    (任务入口)
//          LR    (EXC_RETURN)
//          r12   (占位，保持 8 word 对齐)
//          r3, r2, r1, r0  (硬件自动弹出)
//   ──── PendSV 软件保存边界 ────
//          r7, r6, r5, r4  (PendSV 手动弹出)
// =====================================================================
inline uint32_t* init_thread_stack(void (*task_entry)(void), uint32_t* stack_space, uint32_t stack_size) {
    // AAPCS 8 字节栈顶对齐
    uintptr_t top_addr = (reinterpret_cast<uintptr_t>(stack_space) + stack_size) & ~static_cast<uintptr_t>(7u);
    uint32_t* top = reinterpret_cast<uint32_t*>(top_addr);

    // 硬件自动弹出的 8 个 word
    top--;
    *top = XPSR_THUMB; // xPSR
    top--;
    // Exception-return PC must clear bit 0 (Thumb state comes from xPSR.T)
    *top = reinterpret_cast<uint32_t>(task_entry) & ~1u; // PC
    top--;
    // 任务入口返回时跳转安全退出跳板（Thumb bx lr 需要 bit0=1）
    *top = reinterpret_cast<uint32_t>(&aurora_task_exit_trampoline) | 1u; // LR
    top--;
    *top = 0x12121212; // R12 (占位)
    top--;
    *top = 0x03030303; // R3
    top--;
    *top = 0x02020202; // R2
    top--;
    *top = 0x01010101; // R1
    top--;
    *top = 0x00000000; // R0

    // PendSV 手动保存的 8 个 callee-saved 寄存器：高地址 r11..r8，低地址 r7..r4
    top--;
    *top = 0x11111111; // R11
    top--;
    *top = 0x10101010; // R10
    top--;
    *top = 0x09090909; // R9
    top--;
    *top = 0x08080808; // R8
    top--;
    *top = 0x07070707; // R7
    top--;
    *top = 0x06060606; // R6
    top--;
    *top = 0x05050505; // R5
    top--;
    *top = 0x04040404; // R4

    return top;
}

// =====================================================================
// 引导第一个任务
//
// M0+ 限制与修正：
//   - 必须设置 CONTROL.SPSEL (bit1 = 2) 切换到 PSP，否则任务跑在 MSP 上
//   - 必须在 msr control 降权之前执行 cpsie i（非特权态下 cpsie i 为静默 NOP）
//   - 恢复全部 callee-saved 寄存器 r4-r11，保持 .syntax unified 不外泄
// =====================================================================
[[noreturn]] __attribute__((naked)) inline void start_first_task(uint32_t* stack_ptr, void (*entry_point)(),
                                                                 uint32_t privilege = 0) {
    (void)stack_ptr;
    (void)entry_point;
    (void)privilege;
    __asm__ volatile(".syntax unified     \n\t"
                     "ldr    r4, [r0, #16]\n\t"
                     "ldr    r5, [r0, #20]\n\t"
                     "ldr    r6, [r0, #24]\n\t"
                     "ldr    r7, [r0, #28]\n\t"
                     "mov    r8, r4       \n\t"
                     "mov    r9, r5       \n\t"
                     "mov    r10, r6      \n\t"
                     "mov    r11, r7      \n\t"
                     "ldr    r4, [r0, #0] \n\t"
                     "ldr    r5, [r0, #4] \n\t"
                     "ldr    r6, [r0, #8] \n\t"
                     "ldr    r7, [r0, #12]\n\t"
                     "adds   r0, r0, #32  \n\t"
                     "msr    psp, r0      \n\t" // 将更新后的指针写入 PSP
                     "movs   r0, r2       \n\t" // r0 = privilege (arg2)
                     "movs   r3, #1       \n\t"
                     "ands   r0, r3       \n\t" // r0 = privilege & 1
                     "movs   r3, #2       \n\t"
                     "orrs   r0, r3       \n\t" // CONTROL = SPSEL(2) | nPRIV
                     "cpsie  i            \n\t" // 先在特权态开中断，再写 CONTROL 降权
                     "msr    control, r0  \n\t"
                     "nop                 \n\t" // 等效 ISB
                     "bx     r1           \n\t" // 跳入任务入口 (r1 = entry_point)
    );
    __builtin_unreachable();
}

// =====================================================================
// ARM PMSAv6-SC (Cortex-M0+) 内存保护单元实现
//
// PMSAv6-SC 与 PMSAv7 寄存器地址相同，但 RBAR 有 VALID 位 (bit4)
// 用于直接指定区域号，无需先写 RNR。
// 寄存器模型: RBAR (VALID|ADDR) / RASR (AP|SIZE|XN|B|C)
// =====================================================================
static constexpr uintptr_t MPU_CTRL = 0xE000ED94U;
static constexpr uintptr_t MPU_RNR = 0xE000ED98U;
static constexpr uintptr_t MPU_RBAR = 0xE000ED9CU;
static constexpr uintptr_t MPU_RASR = 0xE000EDA0U;

// AP 常量 (PMSAv6-SC Table B3-15, same as PMSAv7)
static constexpr uint32_t AP_PRIV_RW = 0b001;
static constexpr uint32_t AP_ALL_RW = 0b011;
static constexpr uint32_t AP_PRIV_RO = 0b101;
static constexpr uint32_t AP_ALL_RO = 0b110;

inline void mpu_configure_region(uint8_t idx, const MpuRegion& r) noexcept {
    // ARMv6-M PMSAv6-SC 最小区域大小为 256 字节 (size_pow2 >= 8)，且不支持 SRD 子区域禁用位
    if (r.size_pow2 < 8u || r.size_pow2 > 31u) {
        return;
    }
    volatile uint32_t* rnr = reinterpret_cast<volatile uint32_t*>(MPU_RNR);
    volatile uint32_t* rbar = reinterpret_cast<volatile uint32_t*>(MPU_RBAR);
    volatile uint32_t* rasr = reinterpret_cast<volatile uint32_t*>(MPU_RASR);

    *rnr = idx;
    // PMSAv6-SC: RBAR VALID bit (bit4) = 1 时必须同时把 REGION[3:0] 设为 idx，
    // 否则硬件会忽略 RNR 并将区域 0 覆写。
    *rbar = (r.base & ~0x1Fu) | (1u << 4) | (static_cast<uint32_t>(idx) & 0xFu);

    uint32_t rasr_val = (1u << 0);                                        // ENABLE
    rasr_val |= ((static_cast<uint32_t>(r.size_pow2 - 1u) & 0x1Fu) << 1); // SIZE
    // 注意：ARMv6-M PMSAv6-SC 的 RASR[15:8] 为 RAZ/SBZP（无 SRD），不得写入 subregion_disable_mask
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
    __asm__ volatile("dmb\n\t" : : : "memory"); // M0+ 有 DMB 但无 ISB
}

inline void mpu_disable_region(uint8_t idx) noexcept {
    volatile uint32_t* rnr = reinterpret_cast<volatile uint32_t*>(MPU_RNR);
    volatile uint32_t* rasr = reinterpret_cast<volatile uint32_t*>(MPU_RASR);
    *rnr = idx;
    *rasr = 0u;
    __asm__ volatile("dmb\n\t" : : : "memory");
}

inline void mpu_enable() noexcept {
    volatile uint32_t* ctrl = reinterpret_cast<volatile uint32_t*>(MPU_CTRL);
    // ARMv6-M 不存在 MemManage 独立异常（无 SHCSR.MEMFAULTENA 位），MPU 违规统一升级至 HardFault。
    *ctrl = (1u << 2) | (1u << 0); // PRIVDEFENA | ENABLE
    __asm__ volatile("dmb\n\t" : : : "memory");
}

inline void mpu_disable() noexcept {
    volatile uint32_t* ctrl = reinterpret_cast<volatile uint32_t*>(MPU_CTRL);
    __asm__ volatile("dmb\n\t" : : : "memory");
    *ctrl = 0;
    __asm__ volatile("dmb\n\t" : : : "memory");
}

// =====================================================================
// 动态修改当前特权级
// =====================================================================
inline void set_privilege(uint32_t privilege) {
    uint32_t control;
    __asm__ volatile("mrs %0, control" : "=r"(control));
    if (privilege) {
        control |= 1u;
    } else {
        control &= ~1u;
    }
    __asm__ volatile("msr control, %0 \n\t"
                     "nop             \n\t"
                     :
                     : "r"(control)
                     : "memory");
}

inline void switch_address_space(uintptr_t /*pgdir_base*/) noexcept {}
} // namespace Arch

#endif // ARCH_IMPL_HPP
