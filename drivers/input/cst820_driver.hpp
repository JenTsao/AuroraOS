// =============================================================================
// drivers/input/cst820_driver.hpp
//
// Hynitron CST820 / CST816S Capacitive Touch Driver (Magie S31 V2, addr 0x15)
//
// Register map (CST816S / CST820 compatible):
//   0x01 GestureID
//   0x02 FingerNum (0 = released, >=1 = touched)
//   0x03 XposH     ([7:6] event flag, [3:0] X[11:8])
//   0x04 XposL     (X[7:0])
//   0x05 YposH     ([3:0] Y[11:8])
//   0x06 YposL     (Y[7:0])
//   0xA7 ChipID
//
// Zero dynamic allocation; hardware accessed via II2cHal + IGpioHal.
// =============================================================================

#ifndef AURORA_INPUT_CST820_DRIVER_HPP
#define AURORA_INPUT_CST820_DRIVER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../hal/gpio_hal.hpp"
#include "../../hal/i2c_hal.hpp"

namespace auroraos {
namespace input {

struct Cst820Point {
    bool pressed = false;
    uint8_t gesture = 0;
    uint8_t finger_count = 0;
    uint16_t x = 0;
    uint16_t y = 0;
};

class Cst820Driver {
public:
    static constexpr uint8_t kDefaultAddr = 0x15;
    static constexpr uint16_t kDefaultWidth = 466;
    static constexpr uint16_t kDefaultHeight = 466;

    static constexpr uint8_t kRegGestureId = 0x01;
    static constexpr uint8_t kRegChipId = 0xA7;
    static constexpr size_t kTouchFrameLen = 6;

    void configure(hal::II2cHal* i2c,
                   hal::IGpioHal* gpio,
                   uint32_t rst_pin,
                   uint8_t addr = kDefaultAddr,
                   uint16_t width = kDefaultWidth,
                   uint16_t height = kDefaultHeight) noexcept {
        i2c_ = i2c;
        gpio_ = gpio;
        rst_pin_ = rst_pin;
        addr_ = addr;
        width_ = (width > 0u) ? width : 1u;
        height_ = (height > 0u) ? height : 1u;
    }

    void reset() const noexcept {
        if (!gpio_) {
            return;
        }
        gpio_->init_pin(rst_pin_, hal::GpioMode::Output, hal::GpioPull::None);
        gpio_->set_pin(rst_pin_, false);
        gpio_->set_pin(rst_pin_, true);
    }

    bool read_chip_id(uint8_t& chip_id) const noexcept {
        if (!i2c_) {
            return false;
        }
        return i2c_->read_reg(addr_, kRegChipId, &chip_id, 1);
    }

    bool read_touch(Cst820Point& out) const noexcept {
        if (!i2c_) {
            return false;
        }
        uint8_t frame[kTouchFrameLen] = {};
        if (!i2c_->read_reg(addr_, kRegGestureId, frame, sizeof(frame))) {
            return false;
        }

        out.gesture = frame[0];
        out.finger_count = frame[1];
        out.pressed = (frame[1] > 0u);

        if (!out.pressed) {
            out.x = 0;
            out.y = 0;
            return true;
        }

        const uint16_t raw_x = static_cast<uint16_t>((static_cast<uint16_t>(frame[2] & 0x0Fu) << 8) | frame[3]);
        const uint16_t raw_y = static_cast<uint16_t>((static_cast<uint16_t>(frame[4] & 0x0Fu) << 8) | frame[5]);
        out.x = (raw_x >= width_) ? static_cast<uint16_t>(width_ - 1u) : raw_x;
        out.y = (raw_y >= height_) ? static_cast<uint16_t>(height_ - 1u) : raw_y;
        return true;
    }

private:
    hal::II2cHal* i2c_ = nullptr;
    hal::IGpioHal* gpio_ = nullptr;
    uint32_t rst_pin_ = 17u;
    uint8_t addr_ = kDefaultAddr;
    uint16_t width_ = kDefaultWidth;
    uint16_t height_ = kDefaultHeight;
};

} // namespace input
} // namespace auroraos

#endif // AURORA_INPUT_CST820_DRIVER_HPP
