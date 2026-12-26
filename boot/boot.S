#include "config/autoconf.h"

.syntax unified
.cpu cortex-m4
.thumb

.global _start
.global Reset_Handler
.global g_pfnVectors

.section .isr_vector, "a", %progbits
    .type g_pfnVectors, %object
g_pfnVectors:
    .word _estack
    .word Reset_Handler
    .word NMI_Handler
    .word HardFault_Handler
    .word MemManage_Handler
    .word BusFault_Handler
    .word UsageFault_Handler
    .word 0
    .word 0
    .word 0
    .word 0
    .word SVC_Handler
    .word DebugMon_Handler
    .word 0
    .word PendSV_Handler
    .word SysTick_Handler
#if defined(CONFIG_BOARD_MIBAND8)
    /* Apollo3 Blue 外设中断向量 (IRQ 0..23, 依据 apollo3.h IRQn_Type) */
    .word Default_Handler       /* IRQ  0: BROWNOUT */
    .word Default_Handler       /* IRQ  1: WDT */
    .word Default_Handler       /* IRQ  2: CLKGEN_RTC */
    .word Default_Handler       /* IRQ  3: VCOMP */
    .word Default_Handler       /* IRQ  4: IOSLAVE */
    .word Default_Handler       /* IRQ  5: IOSLAVEACC */
    .word Default_Handler       /* IRQ  6: IOMSTR0 */
    .word Default_Handler       /* IRQ  7: IOMSTR1 */
    .word Default_Handler       /* IRQ  8: IOMSTR2 */
    .word Default_Handler       /* IRQ  9: IOMSTR3 */
    .word Default_Handler       /* IRQ 10: IOMSTR4 */
    .word Default_Handler       /* IRQ 11: IOMSTR5 */
    .word Default_Handler       /* IRQ 12: BLE */
    .word Default_Handler       /* IRQ 13: GPIO */
    .word Default_Handler       /* IRQ 14: CTIMER */
    .word Default_Handler       /* IRQ 15: UART0 */
    .word UART1_IRQHandler      /* IRQ 16: UART1 (BLE HCI) */
    .word Default_Handler       /* IRQ 17: SCARD */
    .word Default_Handler       /* IRQ 18: ADC */
    .word Default_Handler       /* IRQ 19: PDM */
    .word Default_Handler       /* IRQ 20: MSPI */
    .word Default_Handler       /* IRQ 21: Reserved */
    .word Default_Handler       /* IRQ 22: STIMER */
    .word STIMER_CMPR0_IRQHandler /* IRQ 23: STIMER_CMPR0 */
#endif
    .size g_pfnVectors, . - g_pfnVectors

    .section .text
    .thumb_func
    .weak Reset_Handler
    .type Reset_Handler, %function
Reset_Handler:
    ldr r0, =_estack
    mov sp, r0

    @ 将 PendSV(14)/SysTick(15) 优先级压到最低 (0xFF)，防止穿透 BASEPRI 临界区
    ldr r0, =0xE000ED22
    movs r1, #0xFF
    strb r1, [r0, #0]
    strb r1, [r0, #1]

#if defined(CONFIG_BOARD_MIBAND8)
    @ 硬浮点 ABI (-mfloat-abi=hard) 下必须在进入 C++ kernel_main 前开启 CP10/CP11 与惰性压栈
    ldr r0, =0xE000ED88
    ldr r1, [r0]
    orr r1, r1, #(0xF << 20)
    str r1, [r0]
    ldr r0, =0xE000EF34
    ldr r1, [r0]
    orr r1, r1, #(0x3 << 30)
    str r1, [r0]
    dsb
    isb
#endif

    ldr r0, =_sidata
    ldr r1, =_sdata
    ldr r2, =_edata
copy_data:
    cmp r1, r2
    bge zero_bss
    ldr r3, [r0]
    str r3, [r1]
    adds r0, r0, #4
    adds r1, r1, #4
    b copy_data

zero_bss:
    ldr r0, =_sbss
    ldr r1, =_ebss
    movs r2, #0
zero_loop:
    cmp r0, r1
    bge kernel_entry
    str r2, [r0]
    adds r0, r0, #4
    b zero_loop

kernel_entry:
    bl kernel_main
    b .

    .thumb_func
    .weak Default_Handler
Default_Handler:
    b .

    .weak NMI_Handler
    .thumb_set NMI_Handler, Default_Handler

    .weak HardFault_Handler
    .thumb_set HardFault_Handler, Default_Handler

    .weak MemManage_Handler
    .thumb_set MemManage_Handler, Default_Handler

    .weak BusFault_Handler
    .thumb_set BusFault_Handler, Default_Handler

    .weak UsageFault_Handler
    .thumb_set UsageFault_Handler, Default_Handler

    .weak DebugMon_Handler
    .thumb_set DebugMon_Handler, Default_Handler

#if defined(CONFIG_BOARD_MIBAND8)
    .weak UART1_IRQHandler
    .thumb_set UART1_IRQHandler, Default_Handler

    .weak STIMER_CMPR0_IRQHandler
    .thumb_set STIMER_CMPR0_IRQHandler, Default_Handler
#endif

.weak PendSV_Handler
.global PendSV_Handler
.thumb_func
.type PendSV_Handler, %function
PendSV_Handler:
    cpsid i                     @ 1. 切换期间关闭中断，保证安全
    
    @ --- 保存当前旧线程的上下文 ---
    mrs r0, psp                 @ 获取当前运行线程的线程栈指针 (PSP)
    cbz r0, restore_context     @ PSP==0: 系统刚启动，无旧上下文可存
    
    @ 手动将 r4-r11 压入旧线程的栈中 (Cortex-M4 硬件不自动压这几个)
    stmdb r0!, {r4-r11}
    
    @ 将更新后的栈指针 (SP) 写入旧线程的 TCB
    ldr r1, =g_current_tcb_ptr
    ldr r1, [r1]                @ r1 = *g_current_tcb_ptr
    str r0, [r1, #12]           @ [tcb+12] = task.stack_ptr (PendSV ABI, 见 task.hpp 契约)

restore_context:
    @ --- 切换 TCB 指针 ---
    ldr r2, =g_next_tcb_ptr
    ldr r2, [r2]                @ r2 = *g_next_tcb_ptr
    
    ldr r3, =g_current_tcb_ptr
    str r2, [r3]                @ *g_current_tcb_ptr = *g_next_tcb_ptr (同步 C++ 的选择)

    @ --- 动态更新特权级 (CONTROL.nPRIV) ---
    ldr r3, [r2, #16]           @ 读取新任务的 privilege ([tcb+16], PendSV ABI)
    mrs r0, control
    bfi r0, r3, #0, #1          @ 将 r3 的最低位插入 control 的第 0 位 (nPRIV)
    msr control, r0
    isb                         @ 指令同步屏障

    @ --- 动态更新 MPU 沙盒 ---
    push {r2, lr}               @ 保存 r2 (新 TCB 指针) 和 lr (EXC_RETURN)，8字节对齐
    mov r0, r2                  @ r0 = 参数 next_tcb
    bl mpu_switch_sandbox       @ 调用 C 函数 mpu_switch_sandbox
    pop {r2, lr}                @ 恢复 r2 和 lr

    @ --- 恢复新线程的上下文 ---
    ldr r0, [r2, #12]           @ r0 = tcb_next->task.stack_ptr (获取新线程的栈顶)

    @ 从新线程的栈中弹出 r4-r11 恢复给 CPU
    ldmia r0!, {r4-r11}
    
    msr psp, r0                 @ 将新栈顶指针恢复给线程栈指针 (PSP)
    
    push {r0, lr}               @ 保持 MSP 8 字节对齐
    bl pendsv_metrics_hook
    pop {r0, lr}
    
    cpsie i                     @ 2. 重新开启全局中断
    bx lr                       @ 3. 硬件自动弹出剩下寄存器，并跳转回新线程的 PC 处继续执行！


.global SVC_Handler
.thumb_func
.type SVC_Handler, %function
SVC_Handler:
    @ 判断异常前使用的是 MSP 还是 PSP
    tst lr, #4
    ite eq
    mrseq r0, msp
    mrsne r0, psp
    @ 跳转到 C 函数，r0 即为传入的上下文帧指针
    b SVC_Handler_C
