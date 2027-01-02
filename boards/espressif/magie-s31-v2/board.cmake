# Magie S31 V2 (Espressif ESP32-S31, RV32IMAC, 466x466 CO5300 AMOLED)
include(${CMAKE_SOURCE_DIR}/arch/${ARCH_DIR}/arch.cmake)

set(CPU_FLAGS "${ARCH_CPU_FLAGS}")
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${CPU_FLAGS} -Os -g -include ${CMAKE_BINARY_DIR}/autoconf.h -DLUA_32BITS=1")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${CPU_FLAGS} -fno-exceptions -fno-rtti -fno-threadsafe-statics -Os -g -include ${CMAKE_BINARY_DIR}/autoconf.h -DLUA_32BITS=1")
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} ${CPU_FLAGS}")

set(BOARD_SOURCES
    ${ARCH_SOURCES}
    boards/espressif/magie-s31-v2/board.cpp
    boards/espressif/magie-s31-v2/hal_impl.cpp
    apps/magie/magie_main.cpp
    kernel/core/symbol_export.cpp
    kernel/core/ota.cpp
    3rdparty/ed25519/ed25519.c
)

set(BOARD_INCLUDE_DIRS
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/config
    ${CMAKE_SOURCE_DIR}/boot
    ${CMAKE_SOURCE_DIR}/hal
    ${CMAKE_SOURCE_DIR}/kernel
    ${CMAKE_SOURCE_DIR}/kernel/core
    ${CMAKE_SOURCE_DIR}/kernel/mm
    ${CMAKE_SOURCE_DIR}/kernel/task
    ${CMAKE_SOURCE_DIR}/kernel/scheduler
    ${CMAKE_SOURCE_DIR}/kernel/interrupt
    ${CMAKE_SOURCE_DIR}/syscall
    ${CMAKE_SOURCE_DIR}/vfs
    ${CMAKE_SOURCE_DIR}/apps
    ${CMAKE_SOURCE_DIR}/apps/magie
    ${CMAKE_SOURCE_DIR}/apps/magie/input
    ${CMAKE_SOURCE_DIR}/apps/magie/media
    ${CMAKE_SOURCE_DIR}/apps/magie/miniapp
    ${CMAKE_SOURCE_DIR}/apps/magie/power
    ${CMAKE_SOURCE_DIR}/apps/magie/proto
    ${CMAKE_SOURCE_DIR}/apps/magie/security
    ${CMAKE_SOURCE_DIR}/apps/magie/ui
    ${CMAKE_SOURCE_DIR}/3rdparty/littlefs
    ${CMAKE_SOURCE_DIR}/drivers/audio
    ${CMAKE_SOURCE_DIR}/drivers/display
    ${CMAKE_SOURCE_DIR}/drivers/input
    ${CMAKE_SOURCE_DIR}/drivers/power
    ${CMAKE_SOURCE_DIR}/drivers/rtc
    ${CMAKE_SOURCE_DIR}/drivers/sensor
    ${CMAKE_SOURCE_DIR}/drivers/storage
    ${CMAKE_SOURCE_DIR}/arch/${ARCH_DIR}
    ${CMAKE_SOURCE_DIR}/boards/${BOARD_DIR}
)

set(BOARD_LINK_OPTIONS
    -T ${CMAKE_SOURCE_DIR}/config/linker_magie_s31.ld
    -nostartfiles
    -nostdlib++
    -Wl,--gc-sections
)

set(BOARD_LINK_LIBRARIES gcc)

set(BOARD_COMPILE_DEFINITIONS
    CONFIG_BOARD_MAGIE_S31_V2=1
    AURORA_FB_CHUNK_HEIGHT=32
    AURORA_FB_HEIGHT=AURORA_UI_BAND_H
    CONFIG_OTA_DEV_MODE=1
    SOC_ESPRESSIF_ESP32S31=1
    ${ARCH_COMPILE_DEFINITIONS}
)

function(board_post_build target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${target}> ${CMAKE_BINARY_DIR}/auroraOS.bin
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/pack_esp32s31_image.py app --elf $<TARGET_FILE:${target}> --out ${CMAKE_BINARY_DIR}/auroraOS.esp.bin
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/pack_esp32s31_image.py parttable --csv ${CMAKE_SOURCE_DIR}/boards/espressif/magie-s31-v2/partitions_16mb.csv --out ${CMAKE_BINARY_DIR}/partition-table.bin
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${target}>
        COMMENT "Generating auroraOS.bin, auroraOS.esp.bin, partition-table.bin and printing size for magie_s31_v2..."
    )
endfunction()
