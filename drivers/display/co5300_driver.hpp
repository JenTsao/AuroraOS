// =============================================================================
// drivers/display/co5300_driver.hpp
//
// Chipone CO5300 466x466 Round AMOLED QSPI Driver (Magie S31 V2)
//
// Hardware constraints aligned with No-Chicken/Magie official bsp_display.c:
//   - QSPI 4-byte command opcode framing:
//       0x02 0x00 <cmd> 0x00  (single-line command + params)
//       0x32 0x00 0x2C  0x00  (quad-line RAMWR pixel burst)
//   - Refresh window (CASET 0x2A / RASET 0x2B) MUST be 2-pixel aligned
//     (start even, end odd) to avoid CO5300 column/row offset artifacts.
//   - Zero dynamic allocation; hardware accessed via ISpiHal + IGpioHal.
// =============================================================================

#ifndef AURORA_DISPLAY_CO5300_DRIVER_HPP
#define AURORA_DISPLAY_CO5300_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/gpio_hal.hpp"
#include "../../hal/spi_hal.hpp"

namespace auroraos {
namespace display {

struct Co5300Window {
    uint16_t x0 = 0;
    uint16_t y0 = 0;
    uint16_t x1 = 0;
    uint16_t y1 = 0;
};

class Co5300Driver {
public:
    static constexpr uint16_t kWidth = 466;
    static constexpr uint16_t kHeight = 466;

    static constexpr uint8_t kQspiCmdWrite = 0x02;
    static constexpr uint8_t kQspiQuadPixelWrite = 0x32;

    static constexpr uint8_t kCmdSlpIn = 0x10;
    static constexpr uint8_t kCmdSlpOut = 0x11;
    static constexpr uint8_t kCmdDispOff = 0x28;
    static constexpr uint8_t kCmdDispOn = 0x29;
    static constexpr uint8_t kCmdCaset = 0x2A;
    static constexpr uint8_t kCmdRaset = 0x2B;
    static constexpr uint8_t kCmdRamWr = 0x2C;
    static constexpr uint8_t kCmdTeOn = 0x35;
    static constexpr uint8_t kCmdColMod = 0x3A;
    static constexpr uint8_t kCmdWrDisBv = 0x51;
    static constexpr uint8_t kCmdWrCtrlD = 0x53;

    static constexpr uint8_t kColModRgb565 = 0x55;
    static constexpr uint8_t kCtrlDNormal = 0x20;

    void configure(hal::ISpiHal* spi, hal::IGpioHal* gpio, uint32_t cs_pin, uint32_t rst_pin) noexcept {
        spi_ = spi;
        gpio_ = gpio;
        cs_pin_ = cs_pin;
        rst_pin_ = rst_pin;
        initialized_ = false;
    }

    static constexpr Co5300Window align_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) noexcept {
        if (x0 >= kWidth) {
            x0 = static_cast<uint16_t>(kWidth - 2u);
        }
        if (y0 >= kHeight) {
            y0 = static_cast<uint16_t>(kHeight - 2u);
        }
        if (x1 >= kWidth) {
            x1 = static_cast<uint16_t>(kWidth - 1u);
        }
        if (y1 >= kHeight) {
            y1 = static_cast<uint16_t>(kHeight - 1u);
        }
        if (x1 < x0) {
            x1 = x0;
        }
        if (y1 < y0) {
            y1 = y0;
        }

        const uint16_t ax0 = static_cast<uint16_t>(x0 & ~1u);
        const uint16_t ay0 = static_cast<uint16_t>(y0 & ~1u);
        uint16_t ax1 = static_cast<uint16_t>(x1 | 1u);
        uint16_t ay1 = static_cast<uint16_t>(y1 | 1u);
        if (ax1 >= kWidth) {
            ax1 = static_cast<uint16_t>(kWidth - 1u);
        }
        if (ay1 >= kHeight) {
            ay1 = static_cast<uint16_t>(kHeight - 1u);
        }
        return Co5300Window{ax0, ay0, ax1, ay1};
    }

    bool init(uint8_t initial_brightness = 0xC0) noexcept {
        if (!spi_ || !gpio_) {
            return false;
        }

        gpio_->init_pin(cs_pin_, hal::GpioMode::Output, hal::GpioPull::None);
        gpio_->set_pin(cs_pin_, true);
        gpio_->init_pin(rst_pin_, hal::GpioMode::Output, hal::GpioPull::None);
        gpio_->set_pin(rst_pin_, false);
        gpio_->set_pin(rst_pin_, true);

        send_cmd(kCmdSlpOut, nullptr, 0);
        const uint8_t te_param = 0x00u;
        send_cmd(kCmdTeOn, &te_param, 1);
        const uint8_t colmod = kColModRgb565;
        send_cmd(kCmdColMod, &colmod, 1);
        const uint8_t ctrld = kCtrlDNormal;
        send_cmd(kCmdWrCtrlD, &ctrld, 1);
        send_cmd(kCmdWrDisBv, &initial_brightness, 1);
        send_cmd(kCmdDispOn, nullptr, 0);

        brightness_ = initial_brightness;
        initialized_ = true;
        return true;
    }

    bool initialized() const noexcept {
        return initialized_;
    }

    uint8_t brightness() const noexcept {
        return brightness_;
    }

    bool set_brightness(uint8_t level) noexcept {
        if (!spi_ || !gpio_) {
            return false;
        }
        send_cmd(kCmdWrDisBv, &level, 1);
        brightness_ = level;
        return true;
    }

    Co5300Window set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) const noexcept {
        const Co5300Window w = align_window(x0, y0, x1, y1);
        if (!spi_ || !gpio_) {
            return w;
        }
        const uint8_t col[4] = {
            static_cast<uint8_t>(w.x0 >> 8),
            static_cast<uint8_t>(w.x0 & 0xFFu),
            static_cast<uint8_t>(w.x1 >> 8),
            static_cast<uint8_t>(w.x1 & 0xFFu),
        };
        const uint8_t row[4] = {
            static_cast<uint8_t>(w.y0 >> 8),
            static_cast<uint8_t>(w.y0 & 0xFFu),
            static_cast<uint8_t>(w.y1 >> 8),
            static_cast<uint8_t>(w.y1 & 0xFFu),
        };
        send_cmd(kCmdCaset, col, sizeof(col));
        send_cmd(kCmdRaset, row, sizeof(row));
        return w;
    }

    void write_pixels(const uint8_t* rgb565_bytes, size_t byte_len) const noexcept {
        if (!spi_ || !gpio_ || !rgb565_bytes || byte_len == 0u) {
            return;
        }
        const uint8_t hdr[4] = {kQspiQuadPixelWrite, 0x00u, kCmdRamWr, 0x00u};
        gpio_->set_pin(cs_pin_, false);
        spi_->transmit(hdr, sizeof(hdr));
        spi_->transmit_dma(rgb565_bytes, byte_len);
        spi_->wait_transmit_complete();
        gpio_->set_pin(cs_pin_, true);
    }

    void sleep() const noexcept {
        if (!spi_ || !gpio_) {
            return;
        }
        send_cmd(kCmdDispOff, nullptr, 0);
        send_cmd(kCmdSlpIn, nullptr, 0);
    }

    void wake() const noexcept {
        if (!spi_ || !gpio_) {
            return;
        }
        send_cmd(kCmdSlpOut, nullptr, 0);
        send_cmd(kCmdDispOn, nullptr, 0);
    }

private:
    void send_cmd(uint8_t cmd, const uint8_t* params, size_t len) const noexcept {
        const uint8_t hdr[4] = {kQspiCmdWrite, 0x00u, cmd, 0x00u};
        gpio_->set_pin(cs_pin_, false);
        spi_->transmit(hdr, sizeof(hdr));
        if (params && len > 0u) {
            spi_->transmit(params, len);
        }
        gpio_->set_pin(cs_pin_, true);
    }

    hal::ISpiHal* spi_ = nullptr;
    hal::IGpioHal* gpio_ = nullptr;
    uint32_t cs_pin_ = 11u;
    uint32_t rst_pin_ = 15u;
    uint8_t brightness_ = 0;
    bool initialized_ = false;
};

} // namespace display
} // namespace auroraos

#endif // AURORA_DISPLAY_CO5300_DRIVER_HPP
