#include "board.h"
#include "../../../hal/gpio_hal.hpp"

extern "C" void board_hardware_init(void) {
    using auroraos::hal::GpioMode;
    using auroraos::hal::GpioPull;
    auroraos::hal::IGpioHal* gpio = auroraos::hal::get_gpio_hal();
    if (!gpio) {
        return;
    }

    // Accessory UART1 RX (GPIO47): official Magie BSP requires internal pull-down
    // in all states because there is no external pull-down resistor on the board.
    gpio->init_pin(PIN_ACC_UART_RX, GpioMode::Input, GpioPull::PullDown);

    // User/Boot button (SW1, GPIO61): active low with internal pull-up.
    gpio->init_pin(PIN_BUTTON_USER, GpioMode::Input, GpioPull::PullUp);

    // Power button (SW2, GPIO3): active high, external pull network.
    gpio->init_pin(PIN_BUTTON_POWER, GpioMode::Input, GpioPull::None);

    // Interrupt inputs from PMIC, IMU, RTC, Touch, and Display TE.
    gpio->init_pin(PIN_PMIC_IRQ, GpioMode::Input, GpioPull::PullUp);
    gpio->init_pin(PIN_IMU_INT, GpioMode::Input, GpioPull::None);
    gpio->init_pin(PIN_RTC_INT, GpioMode::Input, GpioPull::PullUp);
    gpio->init_pin(PIN_TOUCH_INT, GpioMode::Input, GpioPull::PullUp);
    gpio->init_pin(PIN_LCD_TE, GpioMode::Input, GpioPull::None);

    // Safe output defaults: haptic motor off, audio PA disabled, LCD/Touch CS/RST idle.
    gpio->init_pin(PIN_HAPTIC, GpioMode::Output, GpioPull::None);
    gpio->set_pin(PIN_HAPTIC, false);

    gpio->init_pin(PIN_AUDIO_PA_CTRL, GpioMode::Output, GpioPull::None);
    gpio->set_pin(PIN_AUDIO_PA_CTRL, false);

    gpio->init_pin(PIN_LCD_CS, GpioMode::Output, GpioPull::None);
    gpio->set_pin(PIN_LCD_CS, true);

    gpio->init_pin(PIN_LCD_RST, GpioMode::Output, GpioPull::None);
    gpio->set_pin(PIN_LCD_RST, true);

    gpio->init_pin(PIN_TOUCH_RST, GpioMode::Output, GpioPull::None);
    gpio->set_pin(PIN_TOUCH_RST, true);
}

extern "C" void board_enter_wfi(void) {
    __asm__ volatile("wfi" ::: "memory");
}
