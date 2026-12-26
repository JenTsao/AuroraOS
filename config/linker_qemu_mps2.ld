/* QEMU MPS2+ AN385 / AN386 链接脚本
 * 内存映射依据 QEMU hw/arm/mps2.c (FPGA_AN385 / FPGA_AN386):
 *   ZBT SSRAM1  4MB @ 0x00000000 (代码区)
 *   ZBT SSRAM2&3 4MB @ 0x20000000 (数据区)
 * 与 linker_qemu_m7.ld 布局一致，独立文件供非 M7 目标引用。
 */
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}

_stack_size = 0x800;

/* Flash region bounds, used by the kernel's SYS_PRINT pointer validator
   (boot/interrupts.cpp) to accept string literals living in .rodata. */
_flash_start = ORIGIN(FLASH);
_flash_end   = ORIGIN(FLASH) + LENGTH(FLASH);

SECTIONS
{
    .isr_vector : {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text : {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    .ARM.exidx : {
        __exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __exidx_end = .;
    } > FLASH

    _sidata = LOADADDR(.data);

    .data : {
        . = ALIGN(8);
        _sdata = .;
        *(.fastram.data)
        *(.dtcm.data)
        *(.data)
        *(.data*)
        . = ALIGN(8);
        _edata = .;
    } > RAM AT> FLASH

    .bss : {
        . = ALIGN(8);
        _sbss = .;
        __bss_start__ = _sbss;
        *(.fastram)
        *(.fastram*)
        *(.dtcm)
        *(.dtcm*)
        *(.ccmram)
        *(.ccmram*)
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(8);
        _ebss = .;
        __bss_end__ = _ebss;
    } > RAM

    . = ALIGN(4);
    end = .;
    _end = .;
    __end__ = .;
    _heap_start = .;

    _estack = ORIGIN(RAM) + LENGTH(RAM);
    _heap_end = _estack - _stack_size;
}
