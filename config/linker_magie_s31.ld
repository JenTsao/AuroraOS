/* Espressif ESP32-S31 (Magie S31 V2) RISC-V RV32IMAC Linker Script
 *
 * Memory map aligned with Magie S31 V2 (W25Q128JVSIQ 16 MiB QIO Flash,
 * 512 KiB internal SRAM, 8 MiB Octal PSRAM):
 *   - FLASH (XIP IROM/DROM): 0x42000000, 3.5 MiB (ota_0 slot)
 *   - SRAM  (Data/BSS/Heap): 0x40800000, 512 KiB internal SRAM
 *   - PSRAM (NOLOAD pool)  : 0x48000000, 8 MiB Octal PSRAM (framebuffers/media)
 *
 * NOTE: Verify exact MMU/XIP virtual window bases against the final ESP32-S31
 * TRM and 2nd-stage bootloader before flashing silicon.
 *
 * Exports every symbol required by arch/riscv/rv32imac/boot.S, KernelHeap,
 * and SyscallValidator:
 *   _stext, _etext, _sdata, _edata, _sidata, _sbss, _ebss,
 *   __preinit_array_start/end, __init_array_start/end, __fini_array_start/end,
 *   _heap_start, _heap_end, _estack, _flash_start, _flash_end,
 *   _psram_start, _psram_used_end, _psram_end.
 */
ENTRY(_start)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x42000000, LENGTH = 3584K
    SRAM  (rwx) : ORIGIN = 0x40800000, LENGTH = 512K
    PSRAM (rw)  : ORIGIN = 0x48000000, LENGTH = 8192K
}

SECTIONS
{
    .init : {
        _stext = .;
        KEEP(*(.init))
    } > FLASH

    .text : {
        . = ALIGN(4);
        *(.text .text.*)
    } > FLASH

    .rodata : {
        . = ALIGN(4);
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
    } > FLASH

    .preinit_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
    } > FLASH

    .init_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array))
        KEEP(*(SORT_BY_INIT_PRIORITY(.ctors.*)))
        KEEP(*(.ctors))
        PROVIDE_HIDDEN(__init_array_end = .);
    } > FLASH

    .fini_array : {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*)))
        KEEP(*(.fini_array))
        PROVIDE_HIDDEN(__fini_array_end = .);
    } > FLASH

    . = ALIGN(4);
    _etext = .;

    /* Initialized data lives in internal SRAM with load image in FLASH XIP.
     * arch/riscv/rv32imac/boot.S copies [_sidata ..) into [_sdata, _edata). */
    .data : {
        . = ALIGN(4);
        _sdata = .;
        *(.data .data.*)
        *(.sdata .sdata.*)
        . = ALIGN(4);
        _edata = .;
    } > SRAM AT> FLASH

    _sidata = LOADADDR(.data);

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _sbss = .;
        *(.bss .bss.*)
        *(.sbss .sbss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > SRAM AT> SRAM

    . = ALIGN(8);
    _heap_start = .;

    _estack = ORIGIN(SRAM) + LENGTH(SRAM);
    _heap_end = _estack - 0x4000; /* 16 KiB boot stack */

    /* Octal PSRAM pool (NOLOAD): large framebuffers, GIF/image asset cache */
    .psram (NOLOAD) : {
        . = ALIGN(16);
        _psram_start = .;
        *(.psram .psram.*)
        . = ALIGN(16);
        _psram_used_end = .;
    } > PSRAM

    _psram_end = ORIGIN(PSRAM) + LENGTH(PSRAM);

    /* Flash XIP bounds for SyscallValidator::validate_user_ptr */
    _flash_start = ORIGIN(FLASH);
    _flash_end   = ORIGIN(FLASH) + LENGTH(FLASH);
}
