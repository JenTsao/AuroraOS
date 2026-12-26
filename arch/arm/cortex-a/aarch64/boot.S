    .section .text.boot
    .global _start

_start:
    // Read CPU ID, stop slave cores
    mrs     x1, mpidr_el1
    and     x1, x1, #3
    cbz     x1, 2f
1:  wfe
    b       1b
2:
    // Setup stack using linker-provided __stack_top (not _start which is bottom of RAM)
    ldr     x1, =__stack_top
    mov     sp, x1

    // Clear BSS (use b.hs so non-8-byte-aligned __bss_end never overshoots into RAM)
    ldr     x1, =__bss_start
    ldr     x2, =__bss_end
3:  cmp     x1, x2
    b.hs    4f
    str     xzr, [x1], #8
    b       3b
4:
    // Set up exception vector table and synchronize instruction stream
    ldr     x0, =vector_table
    msr     vbar_el1, x0
    // Enable FP/SIMD at EL1 and EL0 (CPACR_EL1.FPEN = 0b11, bits [21:20])
    mov     x0, #(3 << 20)
    msr     cpacr_el1, x0
    isb

    // Jump to kernel main
    bl      kernel_main
    b       1b
