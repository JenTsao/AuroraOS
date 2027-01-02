// =============================================================================
// apps/magie/media/magie_haptic.hpp
//
// Non-blocking Tick-Driven Haptic Waveform Service for Magie S31 V2
// (GPIO45 -> Q1 AO3400A N-MOSFET -> Vibration Motor H1)
//
// Guarantees motor GPIO is always driven LOW on init(), stop(), and pattern
// completion. Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_MEDIA_MAGIE_HAPTIC_HPP
#define AURORA_MAGIE_MEDIA_MAGIE_HAPTIC_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../../hal/gpio_hal.hpp"

namespace auroraos {
namespace magie {
namespace media {

enum class HapticPattern : uint8_t {
    kClick = 0,       // Single crisp 25 ms pulse
    kDoubleClick = 1, // 25 ms ON, 40 ms OFF, 25 ms ON
    kConfirm = 2,     // 60 ms pulse
    kAlert = 3,       // 100 ms ON, 60 ms OFF, 100 ms ON
};

class MagieHapticService {
public:
    static constexpr uint32_t kDefaultHapticPin = 45u;

    void init(hal::IGpioHal* gpio, uint32_t pin = kDefaultHapticPin) noexcept {
        gpio_ = gpio;
        pin_ = pin;
        active_ = false;
        step_index_ = 0u;
        step_count_ = 0u;
        elapsed_ms_ = 0u;
        motor_on_ = false;
        if (gpio_) {
            gpio_->init_pin(pin_, hal::GpioMode::Output, hal::GpioPull::None);
            gpio_->set_pin(pin_, false);
        }
    }

    bool trigger(HapticPattern pattern) noexcept {
        if (!gpio_) {
            return false;
        }
        switch (pattern) {
        case HapticPattern::kClick:
            steps_[0] = {true, 25u};
            step_count_ = 1u;
            break;
        case HapticPattern::kDoubleClick:
            steps_[0] = {true, 25u};
            steps_[1] = {false, 40u};
            steps_[2] = {true, 25u};
            step_count_ = 3u;
            break;
        case HapticPattern::kConfirm:
            steps_[0] = {true, 60u};
            step_count_ = 1u;
            break;
        case HapticPattern::kAlert:
            steps_[0] = {true, 100u};
            steps_[1] = {false, 60u};
            steps_[2] = {true, 100u};
            step_count_ = 3u;
            break;
        default:
            return false;
        }

        step_index_ = 0u;
        elapsed_ms_ = 0u;
        active_ = true;
        set_motor(steps_[0].on);
        return true;
    }

    void on_tick(uint32_t delta_ms) noexcept {
        if (!active_ || step_index_ >= step_count_) {
            return;
        }
        elapsed_ms_ += delta_ms;
        while (active_ && step_index_ < step_count_ && elapsed_ms_ >= steps_[step_index_].duration_ms) {
            elapsed_ms_ -= steps_[step_index_].duration_ms;
            ++step_index_;
            if (step_index_ < step_count_) {
                set_motor(steps_[step_index_].on);
            } else {
                stop();
            }
        }
    }

    void stop() noexcept {
        active_ = false;
        step_index_ = 0u;
        step_count_ = 0u;
        elapsed_ms_ = 0u;
        set_motor(false);
    }

    bool is_active() const noexcept {
        return active_;
    }

    bool motor_on() const noexcept {
        return motor_on_;
    }

private:
    struct Step {
        bool on = false;
        uint16_t duration_ms = 0u;
    };

    void set_motor(bool on) noexcept {
        motor_on_ = on;
        if (gpio_) {
            gpio_->set_pin(pin_, on);
        }
    }

    hal::IGpioHal* gpio_ = nullptr;
    uint32_t pin_ = kDefaultHapticPin;
    Step steps_[4]{};
    uint8_t step_index_ = 0u;
    uint8_t step_count_ = 0u;
    uint32_t elapsed_ms_ = 0u;
    bool active_ = false;
    bool motor_on_ = false;
};

} // namespace media
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_MEDIA_MAGIE_HAPTIC_HPP
