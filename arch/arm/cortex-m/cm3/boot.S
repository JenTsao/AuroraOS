#include "config/autoconf.h"

.syntax unified
.cpu cortex-m3
.thumb

.global _start
.global Reset_Handler

// =====================================================================
// ARMv7-M 向量表 (16 项系统异常)
// =====================================================================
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
    .size g_pfnVectors, . - g_pfnVectors

// =====================================================================
// Reset_Handler: 上电复位入口
// =====================================================================
    .section .text
    .thumb_func
    .weak Reset_Handler
    .type Reset_Handler, %function
Reset_Handler:
    ldr r0, =_estack
    mov sp, r0

    // PendSV(14)/SysTick(15) 异常优先级压到最低 (0xFF)。
    // 内核临界区 (IrqGuard) 用 BASEPRI=MAX_SYSCALL_INTERRUPT_PRIORITY 做阈值
    // 屏蔽；若两者留在复位默认的优先级 0，SysTick/PendSV 会穿透临界区并发
    // 改写就绪队列，链表撕裂后 schedule() 可能把野 TCB 装进 PSP。
    // 与 cm4f Arch::init() 的既有设定对齐。
    ldr r0, =0xE000ED22
    movs r1, #0xFF
    strb r1, [r0, #0]
    strb r1, [r0, #1]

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

// =====================================================================
// 默认异常处理 (weak, 可被 boot/interrupts.cpp 中的强符号覆盖)
// =====================================================================
    .thumb_func
    .weak Default_Handler
    .type Default_Handler, %function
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

// =====================================================================
// PendSV_Handler: 抢占式上下文切换引擎
//
// 硬件自动压栈: xPSR, PC, LR, R12, R3-R0 (8 words → PSP)
// 软件手动保存: R4-R11 (8 words → PSP)
// 总上下文: 16 words = 64 bytes (无 FPU 扩展帧)
// =====================================================================
.global PendSV_Handler
.thumb_func
.type PendSV_Handler, %function
.equ TCB_STACK_PTR_OFF, 12
.equ TCB_PRIVILEGE_OFF, 16

PendSV_Handler:
    cpsid i
    mrs r0, psp
    // PSP==0 说明首个任务尚未执行 msr psp（启动窗口内被抢占），
    // 无旧上下文可存，直接进入恢复阶段。与 cm4f/cm7 的切换代码一致。
    cbz r0, restore_context
    stmdb r0!, {r4-r11}
    ldr r1, =g_current_tcb_ptr
    ldr r1, [r1]
    str r0, [r1, #TCB_STACK_PTR_OFF]
restore_context:
    ldr r2, =g_next_tcb_ptr
    ldr r2, [r2]
    ldr r3, =g_current_tcb_ptr
    str r2, [r3]
    ldr r3, [r2, #TCB_PRIVILEGE_OFF]
    mrs r0, control
    bfi r0, r3, #0, #1
    msr control, r0
    isb
    push {r2, lr}
    mov r0, r2
    bl mpu_switch_sandbox
    pop {r2, lr}
    ldr r0, [r2, #TCB_STACK_PTR_OFF]
    ldmia r0!, {r4-r11}
    msr psp, r0

    // ── 性能度量钩子（push 2 词保持 MSP 8 字节对齐）──
    push {r0, lr}
    bl pendsv_metrics_hook
    pop {r0, lr}

    cpsie i
    bx lr

// =====================================================================
// SVC_Handler: 系统调用入口
// 通过 EXC_RETURN bit2 判断异常前使用 MSP 还是 PSP
// =====================================================================
.global SVC_Handler
.thumb_func
.type SVC_Handler, %function
SVC_Handler:
    tst lr, #4
    ite eq
    mrseq r0, msp
    mrsne r0, psp
    b SVC_Handler_C
