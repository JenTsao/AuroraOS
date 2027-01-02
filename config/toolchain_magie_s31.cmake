# Magie S31 V2 (ESP32-S31, RV32IMAC) Cross-Compilation Toolchain
#
# Auto-detects an available RISC-V bare-metal GCC toolchain in priority order:
#   1. riscv32-esp-elf-gcc  (Espressif ESP-IDF toolchain)
#   2. riscv-none-elf-gcc   (xPack GNU RISC-V Embedded GCC, newlib)
#   3. riscv64-unknown-elf-gcc (Generic RISC-V toolchain)
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR RISC-V)

set(_MAGIE_RV_HINTS
    "J:/CODE/riscv-gnu-toolchain/bin"
    "$ENV{RISCV_TOOLCHAIN_BIN}"
)

set(_MAGIE_RV_PREFIX "")
foreach(_prefix IN ITEMS "riscv32-esp-elf" "riscv-none-elf" "riscv64-unknown-elf")
    find_program(_MAGIE_CC_${_prefix} NAMES "${_prefix}-gcc" HINTS ${_MAGIE_RV_HINTS})
    if(_MAGIE_CC_${_prefix})
        set(_MAGIE_RV_PREFIX "${_prefix}")
        set(CMAKE_C_COMPILER "${_MAGIE_CC_${_prefix}}")
        break()
    endif()
endforeach()

if(NOT _MAGIE_RV_PREFIX)
    message(FATAL_ERROR
        "No RISC-V bare-metal GCC found (tried riscv32-esp-elf-gcc, riscv-none-elf-gcc, riscv64-unknown-elf-gcc). "
        "Add the toolchain bin directory to PATH or set RISCV_TOOLCHAIN_BIN.")
endif()

find_program(CMAKE_CXX_COMPILER NAMES "${_MAGIE_RV_PREFIX}-g++" HINTS ${_MAGIE_RV_HINTS} REQUIRED)
find_program(CMAKE_ASM_COMPILER NAMES "${_MAGIE_RV_PREFIX}-gcc" HINTS ${_MAGIE_RV_HINTS} REQUIRED)
find_program(CMAKE_AR           NAMES "${_MAGIE_RV_PREFIX}-ar" HINTS ${_MAGIE_RV_HINTS} REQUIRED)
find_program(CMAKE_OBJCOPY      NAMES "${_MAGIE_RV_PREFIX}-objcopy" HINTS ${_MAGIE_RV_HINTS} REQUIRED)
find_program(CMAKE_OBJDUMP      NAMES "${_MAGIE_RV_PREFIX}-objdump" HINTS ${_MAGIE_RV_HINTS} REQUIRED)
find_program(CMAKE_SIZE         NAMES "${_MAGIE_RV_PREFIX}-size" HINTS ${_MAGIE_RV_HINTS} REQUIRED)

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_CXX_IMPLICIT_LINK_LIBRARIES "")
set(CMAKE_C_IMPLICIT_LINK_LIBRARIES "")

set(_MAGIE_RV_ARCH_FLAGS "-march=rv32imac_zicsr_zifencei -mabi=ilp32 -mcmodel=medany -ffreestanding -fno-builtin -fno-common")
set(CMAKE_C_FLAGS_INIT "${_MAGIE_RV_ARCH_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_MAGIE_RV_ARCH_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT "-march=rv32imac_zicsr_zifencei -mabi=ilp32")
