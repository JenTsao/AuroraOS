cmake_minimum_required(VERSION 3.20)
project(auroraOS C CXX ASM)

# =====================================================================
# 0. Global Compiler Options Overrides
# =====================================================================
# Prevent CMake from appending -O3 in Release mode, which blows up firmware size!
set(CMAKE_C_FLAGS_RELEASE "-Os -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG")
set(CMAKE_ASM_FLAGS_RELEASE "-DNDEBUG")

# Pin C++17 (strict ISO). Without this the dialect follows toolchain defaults,
# which drift across arm-none-eabi-g++ releases and can silently change semantics.
# CXX_EXTENSIONS OFF emits -std=c++17 (not gnu++17); applied per-target in section 4,
# never via CMAKE_CXX_FLAGS, so it cannot clash with per-board flags. Host tests pin
# the same standard (tests/CMakeLists.txt section 1) to keep firmware and host in sync.
set(AURORA_CXX_STANDARD 17)

# -std=c++17 defines __STRICT_ANSI__, making newlib hide usleep/strnlen that this
# codebase uses. _DEFAULT_SOURCE restores those POSIX declarations without re-enabling
# GNU language extensions (verified on arm-none-eabi-g++ 13.2.1; _POSIX_C_SOURCE alone
# leaves strnlen hidden). The host build uses glibc/MSVCRT and needs none of this.
set(AURORA_POSIX_FEATURE_DEFAULT_SOURCE -D_DEFAULT_SOURCE)

# =====================================================================
# 1. Board Resolution  (BEFORE Kconfig — genconfig.py needs --board)
# =====================================================================
# BOARD 定板后才能生成配置：genconfig.py 按 --board 强制选中对应 BOARD_*
# Kconfig 符号并重算默认值。顺序颠倒会让 --board 无从取值，或退回 Kconfig
# 默认板而与本次构建目标不符（见 DOCS/KNOWN_ISSUES.md 4b 的陈旧配置问题）。
if(NOT DEFINED BOARD)
    set(BOARD "lm3s6965-qb" CACHE STRING "Target Hardware Board")
endif()

# =====================================================================
# 2. Kconfig Integration (generation, overlay, -DCONFIG_* guard)
# =====================================================================
# 实现放在 config/kconfig.cmake，保持根 CMakeLists 精简（AGENTS.md §24）。
include(${CMAKE_SOURCE_DIR}/config/kconfig.cmake)

# =====================================================================
# 3. Board & Architecture Resolution
# =====================================================================
if(BOARD STREQUAL "lm3s6965-qb")
    set(BOARD_DIR "ti/lm3s6965-qb")
    set(ARCH_DIR  "arm/cortex-m/cm3")
    set(QEMU_MACH "lm3s6965evb")
elseif(BOARD STREQUAL "miband8")
    set(BOARD_DIR "xiaomi/miband8")
    set(ARCH_DIR  "arm/cortex-m/cm4f")
elseif(BOARD STREQUAL "qemu_rv32_virt")
    set(BOARD_DIR "qemu/rv32_virt")
    set(ARCH_DIR  "riscv/rv32imac")
    set(QEMU_MACH "virt")
elseif(BOARD STREQUAL "nucleo_l031k6")
    set(BOARD_DIR "st/nucleo-l031k6")
    set(ARCH_DIR  "arm/cortex-m/cm0plus")
elseif(BOARD STREQUAL "qemu_aarch64_virt")
    set(BOARD_DIR "qemu/aarch64_virt")
    set(ARCH_DIR  "arm/cortex-a/aarch64")
    set(QEMU_MACH "virt")
elseif(BOARD STREQUAL "qemu_mps2_an500")
    set(BOARD_DIR "qemu/mps2-an500")
    set(ARCH_DIR  "arm/cortex-m/cm7")
    set(QEMU_MACH "mps2-an500")
elseif(BOARD STREQUAL "qemu_mps2_an385")
    set(BOARD_DIR "qemu/mps2-an385")
    set(ARCH_DIR  "arm/cortex-m/cm3")
    set(QEMU_MACH "mps2-an385")
elseif(BOARD STREQUAL "qemu_mps2_an386")
    set(BOARD_DIR "qemu/mps2-an386")
    set(ARCH_DIR  "arm/cortex-m/cm4")
    set(QEMU_MACH "mps2-an386")
elseif(BOARD STREQUAL "magie_s31_v2")
    set(BOARD_DIR "espressif/magie-s31-v2")
    set(ARCH_DIR  "riscv/rv32imac")
else()
    message(FATAL_ERROR "Unsupported BOARD: ${BOARD}! Please check boards/ directory.")
endif()

message(STATUS "---------------------------------------------")
message(STATUS "  auroraOS Build Configuration")
message(STATUS "  Target Board : ${BOARD} (${BOARD_DIR})")
message(STATUS "  Target Arch  : ${ARCH_DIR}")
message(STATUS "---------------------------------------------")

# Load modular board configuration (CPU flags, compiler options, sources, link flags)
include(${CMAKE_SOURCE_DIR}/boards/${BOARD_DIR}/board.cmake)

# =====================================================================
# 3. Kernel Core & Subsystem Sources
# =====================================================================
set(SOURCES
    boot/uart.c
    kernel/mm/memory.cpp
    kernel/mm/mmu.cpp
    kernel/core/libc.cpp
    kernel/core/mutex.cpp
    kernel/core/posix.cpp
    kernel/core/semaphore.cpp
    kernel/core/process_timer.cpp
    kernel/core/ipc.cpp
    kernel/core/cspace.cpp
    kernel/core/device.cpp
    kernel/core/syscalls.c
    kernel/core/syscall_dispatcher.cpp
    kernel/core/syscall_validator.cpp
    kernel/core/signal_trampoline.cpp
    kernel/core/watchdog_stub.cpp
    kernel/task/wait_queue.cpp
    kernel/task/process.cpp
    kernel/scheduler/frame_scheduler_v2.cpp
    drivers/gpu/soft_gpu.cpp
    metrics/metrics.cpp
    hal/secure_storage_stub.cpp
    ${BOARD_SOURCES}
)

# 扫描器/无线 Lua 绑定是否参与本次链接。默认 FALSE，仅在 root CMakeLists.txt
# 的“完整网络栈 + 扫描器源集合 + Lua”分支里置 TRUE。必须用这个显式事实，
# 不能用 CONFIG_NETWORKING：QEMU 板有网络栈但没有扫描器源码。
set(AURORA_HAS_SCAN_LUA_BINDINGS FALSE)

if(CONFIG_VFS)
    list(APPEND SOURCES vfs/vfs.cpp services/vfs/vfs_service.cpp)
    if(NOT BOARD STREQUAL "nucleo_l031k6")
        list(APPEND SOURCES vfs/softbus.cpp)
    endif()
    if(CONFIG_FS_RAMFS AND NOT BOARD STREQUAL "nucleo_l031k6")
        list(APPEND SOURCES vfs/ramfs.cpp)
    endif()
    if(NOT BOARD STREQUAL "nucleo_l031k6")
        list(APPEND SOURCES 3rdparty/littlefs/lfs.c 3rdparty/littlefs/lfs_util.c)
    endif()
endif()

# 射频频谱感知守护任务（drivers/rf/）：依赖 VFS/ProcFS 与 SecurityMonitor。
# 排除 RAM 最紧张的目标（nucleo_l031k6 仅 8KB、miband8），其余目标编译进镜像。
if(CONFIG_VFS AND NOT BOARD STREQUAL "nucleo_l031k6" AND NOT BOARD STREQUAL "miband8")
    list(APPEND SOURCES drivers/rf/spectrum_monitor.cpp)
endif()

# 主机入侵检测（HIDS）监控任务（security/hids/）：依赖 VFS/ProcFS 与 SecurityMonitor。
if(CONFIG_VFS AND NOT BOARD STREQUAL "nucleo_l031k6" AND NOT BOARD STREQUAL "miband8")
    list(APPEND SOURCES security/hids/hids_monitor_task.cpp)
endif()

# 自动响应监控任务（security/response/）：依赖防火墙（动态规则）+ VFS/ProcFS + NIDS/HIDS。
if(CONFIG_NETWORKING AND CONFIG_NET_LWIP AND CONFIG_VFS AND NOT BOARD STREQUAL "nucleo_l031k6" AND NOT BOARD STREQUAL "miband8")
    list(APPEND SOURCES security/response/response_monitor_task.cpp)
endif()

if(CONFIG_NETWORKING AND CONFIG_NET_LWIP)
    file(GLOB LWIP_SOURCES 
        "3rdparty/lwip/src/api/*.c" "3rdparty/lwip/src/core/*.c"
        "3rdparty/lwip/src/core/ipv4/*.c" "3rdparty/lwip/src/netif/ethernet.c")
    list(APPEND SOURCES
        adapter/net/sys_arch.cpp adapter/net/aurora_dhcp_opts.c net/net_client.cpp ${LWIP_SOURCES}
        net/firewall/rule_table.cpp net/firewall/stateful_inspector.cpp net/firewall/traffic_shaper.cpp
        net/firewall/firewall_engine.cpp net/firewall/rule_parser.cpp
        services/firewall/firewall_service.cpp services/firewall/firewall_client.cpp services/firewall/firewall_audit.cpp
        runtime/app_base.cpp runtime/aurora_runtime.cpp runtime/app_sandbox.cpp net/ble/ble_signature.cpp)
    if(BOARD STREQUAL "qemu_rv32_virt" OR BOARD STREQUAL "qemu_aarch64_virt")
        list(APPEND SOURCES services/net/net_service.cpp)
    endif()
    if(CONFIG_BLE_ENABLED)
        list(APPEND SOURCES
            net/ble/hal_ble_impl.cpp net/ble/hci/hci_uart_transport.cpp net/ble/nimble_bridge.cpp)
    endif()
    if(NOT BOARD STREQUAL "qemu_rv32_virt" AND NOT BOARD STREQUAL "miband8" AND NOT BOARD STREQUAL "qemu_aarch64_virt" AND NOT BOARD STREQUAL "qemu_mps2_an500" AND NOT BOARD STREQUAL "qemu_mps2_an385" AND NOT BOARD STREQUAL "qemu_mps2_an386")
        list(APPEND SOURCES
            net/eth_driver.cpp net/packet_capture.cpp adapter/net/ethernetif.cpp drivers/usb/usb_host.cpp
            net/wireless/rtl8187l_monitor.cpp net/wireless/rtl8812au_monitor.cpp net/wireless/wifi_monitor_task.cpp
            net/scanner/host_discovery.cpp net/scanner/port_scanner.cpp net/scanner/scan_engine.cpp
            net/scanner/service_detector.cpp net/scanner/vuln_probe.cpp)
        if(CONFIG_LUA_VM)
            list(APPEND SOURCES net/wireless/wireless_lua_binding.cpp net/scanner/scan_lua_binding.cpp)
            # 只有这里真的把绑定源文件加进镜像。mini_program_engine.hpp 过去用
            # CONFIG_NETWORKING 猜测绑定是否存在，于是“有网络但没有扫描器源文件”
            # 的板（rv32/aarch64/MPS2 打开 Lua 时）会在链接期报未定义符号。
            # 用显式变量把“源集合事实”传给编译期，避免两处条件再次漂移。
            set(AURORA_HAS_SCAN_LUA_BINDINGS TRUE)
        endif()
    endif()
endif()

if(CONFIG_LUA_VM AND NOT BOARD STREQUAL "miband8")
    file(GLOB LUA_SOURCES "3rdparty/lua/*.c")
    list(REMOVE_ITEM LUA_SOURCES 
        "${CMAKE_SOURCE_DIR}/3rdparty/lua/lua.c" "${CMAKE_SOURCE_DIR}/3rdparty/lua/luac.c"
        "${CMAKE_SOURCE_DIR}/3rdparty/lua/loslib.c" "${CMAKE_SOURCE_DIR}/3rdparty/lua/liolib.c"
        "${CMAKE_SOURCE_DIR}/3rdparty/lua/lmathlib.c" "${CMAKE_SOURCE_DIR}/3rdparty/lua/loadlib.c"
        "${CMAKE_SOURCE_DIR}/3rdparty/lua/lstrlib.c" "${CMAKE_SOURCE_DIR}/3rdparty/lua/linit.c")
    list(APPEND SOURCES ${LUA_SOURCES})
endif()

if(CONFIG_QUICKJS_ENGINE)
    set(QUICKJS_ENGINE_SOURCES
        3rdparty/quickjs/quickjs.c 3rdparty/quickjs/libbf.c
        3rdparty/quickjs/cutils.c 3rdparty/quickjs/libregexp.c
        3rdparty/quickjs/libunicode.c)
    list(APPEND SOURCES ${QUICKJS_ENGINE_SOURCES})
    # KI-015 (P0): QuickJS 2024-01-13 (quickjs.c / libregexp.c) calls alloca()
    # without including <alloca.h>. With -ffreestanding -fno-builtin GCC no
    # longer treats alloca as a builtin, producing an undefined external
    # `alloca` symbol that newlib does not provide once QuickJS is linked.
    # Fix at the build adapter layer (per AGENTS.md §26, vendored sources
    # untouched): force-include config/quickjs_compat.h (provides <alloca.h>
    # or __builtin_alloca fallback) for QuickJS C sources only.
    set_source_files_properties(${QUICKJS_ENGINE_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-include;${CMAKE_SOURCE_DIR}/config/quickjs_compat.h")
endif()

# Optional 3rdparty NimBLE port for targets with BLE
if(CONFIG_BLE_ENABLED OR (NOT BOARD STREQUAL "lm3s6965-qb" AND NOT BOARD STREQUAL "qemu_aarch64_virt" AND NOT BOARD STREQUAL "nucleo_l031k6" AND NOT BOARD STREQUAL "magie_s31_v2"))
    add_subdirectory(3rdparty/nimble_port)
endif()

# =====================================================================
# 4. Target Definition & Configuration
# =====================================================================
# UI 子系统：header-only INTERFACE 库（见 ui/CMakeLists.txt），不产出目标文件。
add_subdirectory(ui)

add_executable(auroraOS.elf ${SOURCES})

# 显式钉住 C++17（严格 ISO，关闭 GNU 扩展），理由见第 0 节。
# 用 target 属性而非 CMAKE_CXX_FLAGS，避免与各板型自带 flags 打架。
# aurora_ui（INTERFACE）已在 ui/CMakeLists.txt 中自行钉住 cxx_std_17。
set_target_properties(auroraOS.elf PROPERTIES
    CXX_STANDARD ${AURORA_CXX_STANDARD}
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(auroraOS.elf PRIVATE ${CMAKE_BINARY_DIR} ${BOARD_INCLUDE_DIRS})
target_link_libraries(auroraOS.elf PRIVATE aurora_ui)
target_link_options(auroraOS.elf PRIVATE ${BOARD_LINK_OPTIONS})

# newlib 在 __STRICT_ANSI__（即 -std=c++17）下隐藏 POSIX 声明，
# 而本工程确实使用 usleep/strnlen 等接口。显式打开 _DEFAULT_SOURCE 以恢复，
# 理由与实测数据见第 0 节。
target_compile_definitions(auroraOS.elf PRIVATE ${AURORA_POSIX_FEATURE_DEFAULT_SOURCE})

if(BOARD_LINK_LIBRARIES)
    target_link_libraries(auroraOS.elf PRIVATE ${BOARD_LINK_LIBRARIES})
endif()

if(CONFIG_BLE_ENABLED OR (NOT BOARD STREQUAL "lm3s6965-qb" AND NOT BOARD STREQUAL "qemu_aarch64_virt" AND NOT BOARD STREQUAL "nucleo_l031k6" AND NOT BOARD STREQUAL "magie_s31_v2"))
    target_link_libraries(auroraOS.elf PRIVATE nimble_host)
endif()

target_compile_definitions(auroraOS.elf PRIVATE
    LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR LFS_NO_ASSERT
    ${BOARD_COMPILE_DEFINITIONS}
    "AURORA_EXPECT_BOARD=\"${BOARD}\""
)

if(AURORA_HAS_SCAN_LUA_BINDINGS)
    target_compile_definitions(auroraOS.elf PRIVATE AURORA_HAVE_SCAN_LUA_BINDINGS=1)
endif()

if(CONFIG_QUICKJS_ENGINE)
    target_include_directories(auroraOS.elf PRIVATE ${CMAKE_SOURCE_DIR}/3rdparty/quickjs)
    target_compile_definitions(auroraOS.elf PRIVATE CONFIG_NO_PTHREAD "CONFIG_VERSION=\"2024-01-13\"" __STDC_FORMAT_MACROS)
    if(CONFIG_QUICKJS_BIGNUM)
        target_compile_definitions(auroraOS.elf PRIVATE CONFIG_BIGNUM)
    endif()
endif()

# Optional Bootloader Target (Secure Boot with Ed25519)
if(BOARD STREQUAL "lm3s6965-qb")
    add_executable(bootloader.elf bootloader/boot_main.cpp bootloader/bootloader_boot.S 3rdparty/ed25519/ed25519.c)
    target_include_directories(bootloader.elf PRIVATE
        ${CMAKE_BINARY_DIR}
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/config
    )
    target_compile_definitions(bootloader.elf PRIVATE CONFIG_OTA_DEV_MODE=1)
    # 同样钉住 C++17，保持与主固件一致（见第 0 节）
    set_target_properties(bootloader.elf PROPERTIES
        CXX_STANDARD ${AURORA_CXX_STANDARD}
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
    )
    target_compile_definitions(bootloader.elf PRIVATE ${AURORA_POSIX_FEATURE_DEFAULT_SOURCE})
    target_link_options(bootloader.elf PRIVATE
        -T ${CMAKE_SOURCE_DIR}/config/linker_bootloader.ld
        -nostartfiles
        -Wl,--gc-sections
        -flto
        --specs=nosys.specs
    )
    add_dependencies(auroraOS.elf bootloader.elf)
endif()

# Post-build artifacts generation
if(COMMAND board_post_build)
    board_post_build(auroraOS.elf)
endif()
