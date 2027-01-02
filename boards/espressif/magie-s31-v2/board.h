#ifndef AURORA_BOARD_MAGIE_S31_V2_H
#define AURORA_BOARD_MAGIE_S31_V2_H

#include <stddef.h>
#include <stdint.h>

// =============================================================================
// Magie S31 V2 Board Support Header (Espressif ESP32-S31, QFN-80, RV32IMAC)
//
// Hardware truth reconciled from:
//   1. JLCEDA Pro project: Magie-魔法挂坠 (Schematic2 / PCB2 netlist)
//   2. Official firmware BSP: No-Chicken/Magie (magie_s31_v2/board.h)
// =============================================================================

// -----------------------------------------------------------------------------
// 1. Core SoC & Clock Configuration
// -----------------------------------------------------------------------------
#define SOC_ESPRESSIF_ESP32S31 1
#define BOARD_XTAL_FREQ 40000000UL
#define BOARD_SYSCLK_FREQ 40000000UL
#define SYSTEM_CORE_CLOCK 320000000UL
#define BOARD_UART_BAUDRATE 115200UL

// NOTE: Placeholder MMIO base addresses for ESP32-S31 peripherals.
// Cross-check against final Espressif ESP32-S31 Technical Reference Manual
// (TRM) and ROM/2nd-stage bootloader configuration before flashing silicon.
#define BOARD_UART0_BASE 0x60000000UL
#define BOARD_GPIO_BASE 0x60091000UL
#define BOARD_I2C0_BASE 0x60004000UL
#define BOARD_SPI2_BASE 0x60002000UL
#define BOARD_CLINT_BASE 0x20000000UL

// Watchdog: use AuroraOS software watchdog until ESP32-S31 MWDT/RWDT MMIO
// registers are verified on physical silicon.
#define BOARD_WDT_HAS_SOFT 1

// -----------------------------------------------------------------------------
// 2. Memory & Storage (W25Q128JVSIQ 16 MiB QIO Flash @ 80 MHz + Octal PSRAM)
//    Partition offsets match boards/espressif/magie-s31-v2/partitions_16mb.csv
//    and official No-Chicken/Magie partitions_16mb_s31.csv.
// -----------------------------------------------------------------------------
#define BOARD_SRAM_BASE 0x40800000UL
#define BOARD_SRAM_SIZE (512UL * 1024UL)
#define BOARD_FLASH_XIP_BASE 0x42000000UL
#define BOARD_FLASH_TOTAL_SIZE (16UL * 1024UL * 1024UL)
#define BOARD_PSRAM_BASE 0x48000000UL
#define BOARD_PSRAM_SIZE (8UL * 1024UL * 1024UL)

#define BOARD_OTA0_OFFSET 0x00010000UL
#define BOARD_OTA0_SIZE 0x00380000UL
#define BOARD_OTA1_OFFSET 0x00390000UL
#define BOARD_OTA1_SIZE 0x00380000UL
#define BOARD_STORAGE_OFFSET 0x00710000UL
#define BOARD_STORAGE_SIZE 0x004E0000UL
#define BOARD_APP_PACKAGES_OFFSET 0x00C10000UL
#define BOARD_APP_PACKAGES_SIZE 0x003E0000UL

// -----------------------------------------------------------------------------
// 3. Display: CO5300 466x466 Round AMOLED (16-bit RGB565, QSPI SPI2_HOST)
//    Refresh window (CASET/RASET) MUST be 2-pixel aligned.
// -----------------------------------------------------------------------------
#define DISPLAY_WIDTH 466
#define DISPLAY_HEIGHT 466
#define BOARD_LCD_ROUND 1
#define BOARD_LCD_BITS_PER_PIXEL 16
#define BOARD_LCD_SPI_BUS 2
#define BOARD_LCD_QSPI_FREQ_HZ 80000000UL

#define PIN_LCD_CS 11
#define PIN_LCD_PCLK 13
#define PIN_LCD_DATA0 14
#define PIN_LCD_DATA1 10
#define PIN_LCD_DATA2 12
#define PIN_LCD_DATA3 9
#define PIN_LCD_RST 15
#define PIN_LCD_TE 8

// -----------------------------------------------------------------------------
// 4. Shared I2C Bus 0 (LP_I2C, 400 kHz: PMIC, IMU, RTC, Codec, Touch)
// -----------------------------------------------------------------------------
#define BOARD_I2C_BUS 0
#define PIN_I2C_SCL 6
#define PIN_I2C_SDA 7
#define BOARD_I2C_CLK_HZ 400000UL

// Capacitive Touch: CST820 (CST816S register-compatible)
#define I2C_ADDR_TOUCH 0x15
#define PIN_TOUCH_INT 16
#define PIN_TOUCH_RST 17

// PMIC: X-Powers TG28-ESP (AXP2101 register-compatible)
#define BOARD_HAS_PMIC_AXP2101 1
#define I2C_ADDR_PMIC 0x34
#define PIN_PMIC_IRQ 2

// 6-Axis IMU: QMI8658A
// Official Magie BSP first-board probe confirms 0x6B despite schematic SA0 note.
// Mounted rotated 180 deg around Z relative to board coordinates -> XY_SIGN = -1.
#define BOARD_HAS_IMU_QMI8658A 1
#define I2C_ADDR_IMU 0x6B
#define PIN_IMU_INT 5
#define BOARD_IMU_XY_SIGN (-1)

// RTC: PCF8563TS (external 32.768 kHz crystal)
#define BOARD_HAS_RTC_PCF8563 1
#define I2C_ADDR_RTC 0x51
#define PIN_RTC_INT 4

// Audio Codec: ES8311 + Class-D PA NS4150B
#define BOARD_HAS_CODEC_ES8311 1
#define I2C_ADDR_CODEC 0x18
#define PIN_I2S_MCLK 38
#define PIN_I2S_BCLK 39
#define PIN_I2S_DIN 40
#define PIN_I2S_WS 42
#define PIN_I2S_DOUT 43
#define PIN_AUDIO_PA_CTRL 44

// -----------------------------------------------------------------------------
// 5. Buttons, Haptic Motor & Accessory Port (H2)
// -----------------------------------------------------------------------------
#define PIN_BUTTON_USER 61
#define BUTTON_USER_ACTIVE_LEVEL 0
#define BUTTON_USER_INTERNAL_PULL 1

#define PIN_BUTTON_POWER 3
#define BUTTON_POWER_ACTIVE_LEVEL 1
#define BUTTON_POWER_INTERNAL_PULL 0

#define PIN_HAPTIC 45

// H2 4-pin 1.27mm pogo header (PP_VBUS, UART1 TX/RX, GND).
// No external pull-down on board; firmware must hold GPIO47 internal pull-down.
#define PIN_ACC_UART_TX 46
#define PIN_ACC_UART_RX 47

// -----------------------------------------------------------------------------
// 5.1 eFuse / OTP Secure Storage (fail-closed per-device SoftBus key)
//     Placeholder base address; verify against ESP32-S31 TRM before silicon.
// -----------------------------------------------------------------------------
#define BOARD_EFUSE_SOFTBUS_KEY_ADDR 0x600B0000UL
#define BOARD_EFUSE_SOFTBUS_MAGIC 0x534F4654UL // "SOFT"

// -----------------------------------------------------------------------------
// 6. Board Initialization & HAL Accessors
// -----------------------------------------------------------------------------
#ifdef __cplusplus
extern "C" {
#endif

void board_hardware_init(void);
void board_enter_wfi(void);

#ifdef __cplusplus
}

namespace auroraos {
namespace hal {
class IGpioHal;
class II2cHal;
class ISpiHal;

IGpioHal* get_gpio_hal();
II2cHal* get_i2c_hal(int bus_id);
ISpiHal* get_spi_hal(int bus_id);
} // namespace hal
} // namespace auroraos
#endif

#endif // AURORA_BOARD_MAGIE_S31_V2_H
