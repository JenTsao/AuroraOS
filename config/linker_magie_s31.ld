/* Espressif ESP32-S31 (Magie S31 V2) RISC-V RV32IMAC Linker Script
 *
 * Models internal 512 KiB SRAM at 0x40800000 for single-image RAM bring-up
 * (e.g., esptool load_ram / 2nd-stage loader). External 16 MiB QIO Flash
 * (W25Q128JVSIQ, XIP window 0x42000000) can be split out into dedicated
 * IROM/DROM segments once ESP-IDF/esptool image-header packaging is wired.
 *
 * Exports every symbol required by arch/riscv/rv32imac/boot.S, KernelHeap,
 * and SyscallValidator:
 *   _stext, _etext, _sdata, _edata, _sidata, _sbss, _ebss,
 *   __preinit_array_start/end, __init_array_start/end, __fini_array_start/end,
 *   _heap_start, _heap_end, _estack, _flash_start, _flash_end.
 */
ENTRY(_start)

MEMORY
{
    SRAM (rwx) : ORIGIN = 0x40800000, LENGTH = 512K
}

SECTIONS
{
    .init : {
        _stext = .;
        KEEP(*(.init))
    } > SRAM

    .text : {
        *(.text .text.*)
    } > SRAM

    .rodata : {
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
    } > SRAM

    .preinit_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } > SRAM

    .init_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        KEEP(*(SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.ctors))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > SRAM

    .fini_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } > SRAM

    . = ALIGN(4);
    _etext = .;

    .data : {
        . = ALIGN(4);
        _sdata = .;
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _edata = .;
    } > SRAM

    /* RAM-loaded image: LMA == VMA, so boot.S's .data copy loop is a no-op. */
    _sidata = _sdata;

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _sbss = .;
        *(.bss .bss.*)
        *(.sbss .sbss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > SRAM

    . = ALIGN(8);
    _heap_start = .;

    _estack = ORIGIN(SRAM) + LENGTH(SRAM);
    _heap_end = _estack - 0x4000; /* 16 KiB boot stack */

    /* Read-only bounds for SyscallValidator::validate_user_ptr */
    _flash_start = ORIGIN(SRAM);
    _flash_end   = ORIGIN(SRAM) + LENGTH(SRAM);
}
