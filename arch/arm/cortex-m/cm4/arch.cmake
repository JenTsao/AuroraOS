# Cortex-M4 Architecture Configuration (soft-float, non-FPU)
# cm4/arch_impl.hpp 使用 8+8 词非 FPU 栈帧与 ldm {r4-r11} 启动序列，与
# cm3/boot.S 的 PendSV_Handler（stmdb/ldmia {r4-r11}）契约一致，故直接复用。
# 注意：QEMU mps2-an386 的 cortex-m4 CPU 模型不支持 VFP（实测 CPACR 开后执行
# FPU 指令仍抛 Undefined Instruction），因此使用 -mfloat-abi=soft 纯整数/DSP。
set(ARCH_CPU_FLAGS "-mcpu=cortex-m4 -mthumb -mfloat-abi=soft -ffreestanding -fno-builtin -fno-common -Wall -Wextra -ffunction-sections -fdata-sections")

set(ARCH_SOURCES
    ${CMAKE_SOURCE_DIR}/arch/arm/cortex-m/cm3/boot.S
    ${CMAKE_SOURCE_DIR}/boot/interrupts.cpp
)
