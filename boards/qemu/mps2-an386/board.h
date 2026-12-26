#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

// ==========================================
// QEMU MPS2 AN386 (Cortex-M4) 板级外设物理基地址
// 内存映射依据 QEMU hw/arm/mps2.c (FPGA_AN386):
//   ZBT SSRAM1   4MB @ 0x00000000 (代码区)
//   ZBT SSRAM2&3 4MB @ 0x20000000 (数据区)
//   SYSCLK = 25MHz (CMSDK 默认时钟)
// 注意: QEMU cortex-m4 CPU 模型未实现可用 VFP (实测 Undefined Instruction),
//       本板级按 Cortex-M4 纯整数/DSP 软浮点目标验证。
// ==========================================
#define BOARD_UART0_BASE 0x40004000U
#define BOARD_SYSCLK_FREQ 25000000U
#define BOARD_UART_BAUDRATE 115200U

// 与 qemu_mps2_an500 一致, 仅作为 FrameBuffer/OledDriver 模板参数
#define DISPLAY_WIDTH 128
#define DISPLAY_HEIGHT 64

#endif // BOARD_H
