#include <stdint.h>

#include "board.h"
#include "co5300_driver.hpp"
#include "cst820_driver.hpp"
#include "axp2101_driver.hpp"
#include "pcf8563_driver.hpp"
#include "qmi8658_driver.hpp"
#include "memory.hpp"
#include "uart.h"
#include "vfs.hpp"

extern "C" uint32_t _heap_start;
extern "C" uint32_t _heap_end;

namespace {

auroraos::power::Axp2101Driver g_pmic;
auroraos::rtc::Pcf8563Driver g_rtc;
auroraos::sensor::Qmi8658Driver g_imu;
auroraos::input::Cst820Driver g_touch;
auroraos::display::Co5300Driver g_display;

void probe_magie_peripherals() {
    using namespace auroraos;
    hal::IGpioHal* gpio = hal::get_gpio_hal();
    hal::II2cHal* i2c = hal::get_i2c_hal(BOARD_I2C_BUS);
    hal::ISpiHal* spi = hal::get_spi_hal(BOARD_LCD_SPI_BUS);

    g_pmic.configure(i2c, I2C_ADDR_PMIC);
    uart_puts(g_pmic.init() ? "[magie] PMIC AXP2101/TG28-ESP: OK\n"
                            : "[magie] PMIC AXP2101/TG28-ESP: deferred (I2C stub/NACK)\n");

    g_rtc.configure(i2c, I2C_ADDR_RTC);
    uart_puts(g_rtc.init() == rtc::RtcError::kOk ? "[magie] RTC PCF8563: OK\n"
                                                 : "[magie] RTC PCF8563: deferred (I2C stub/NACK)\n");

    g_imu.configure(i2c, I2C_ADDR_IMU, BOARD_IMU_XY_SIGN);
    uart_puts(g_imu.init() ? "[magie] IMU QMI8658A: OK\n"
                           : "[magie] IMU QMI8658A: deferred (I2C stub/NACK)\n");

    g_touch.configure(i2c, gpio, PIN_TOUCH_RST, I2C_ADDR_TOUCH, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    g_touch.reset();
    uint8_t touch_id = 0;
    uart_puts(g_touch.read_chip_id(touch_id) ? "[magie] Touch CST820: OK\n"
                                             : "[magie] Touch CST820: deferred (I2C stub/NACK)\n");

    g_display.configure(spi, gpio, PIN_LCD_CS, PIN_LCD_RST);
    if (g_display.init()) {
        g_display.set_window(0, 0, DISPLAY_WIDTH - 1, DISPLAY_HEIGHT - 1);
        uart_puts("[magie] Display CO5300 466x466 QSPI: initialized\n");
    }
}

} // namespace

extern "C" int main(void);

extern "C" void kernel_main(void) {
    main();
}

extern "C" int main(void) {
    KernelHeap::instance().init(&_heap_start, &_heap_end);
    uart_init();
    board_hardware_init();

    uart_puts("\n=== AuroraOS for Magie S31 V2 (ESP32-S31 RV32IMAC) ===\n");

    VfsManager::instance().init();
    probe_magie_peripherals();

    uart_puts("[magie] Boot bring-up complete; entering idle WFI loop.\n");
    for (;;) {
        board_enter_wfi();
    }
    return 0;
}
