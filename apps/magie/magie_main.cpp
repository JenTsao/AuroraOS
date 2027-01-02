#include <stdint.h>

#include "board.h"
#include "device.hpp"
#include "flash_device.hpp"
#include "littlefs_vnode.hpp"
#include "magie_kernel.hpp"
#include "memory.hpp"
#include "photon_cache.hpp"
#include "ramfs.hpp"
#include "uart.h"
#include "vfs.hpp"

extern "C" uint32_t _heap_start;
extern "C" uint32_t _heap_end;

extern "C" int main(void);

extern "C" void kernel_main(void) {
    main();
}

extern "C" int main(void) {
    // 1. Initialize Kernel Heap over internal SRAM [_heap_start, _heap_end)
    KernelHeap::instance().init(&_heap_start, &_heap_end);

    // 2. Early UART0 console
    uart_init();
    uart_puts("\n=== AuroraOS for Magie S31 V2 (ESP32-S31 RV32IMAC) ===\n");

    // 3. Initialize VFS and mount /tmp (RamFile) + /storage (LittleFS)
    VfsManager::instance().init();

    static RamFile g_tmp_ramfile(4096);
    VfsManager::instance().mount("/tmp", &g_tmp_ramfile);

    static FlashBlockDevice g_magie_flash("magie_flash", 4096, 4); // 16 KiB SRAM backing store
    static PhotonCacheLayer g_photon_cache(g_magie_flash);
    static LittleFsAdapter g_magie_lfs(g_photon_cache, 4096, 4);

    DeviceRegistry::instance().register_device(&g_magie_flash);
    if (g_magie_lfs.mount()) {
        auroraos::magie::system_state().storage_mounted = true;
        uart_puts("[magie] LittleFS mounted at /storage\n");
    } else {
        uart_puts("[magie] LittleFS mount failed\n");
    }

    // 4. Hand off to microkernel scheduler (never returns)
    magie_kernel_main();

    for (;;) {
        board_enter_wfi();
    }
    return 0;
}
