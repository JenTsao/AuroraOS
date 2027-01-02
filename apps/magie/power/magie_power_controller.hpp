// =============================================================================
// apps/magie/power/magie_power_controller.hpp
//
// 5-Level Power Management State Machine for Magie S31 V2:
//   - States: ACTIVE -> DIM -> IDLE -> SLEEP -> CRITICAL
//   - Display linkage: CO5300 wake/sleep + active/dim brightness
//   - PMIC linkage:    AXP2101/TG28-ESP VBUS plug wake, low-battery CRITICAL
//                      lock (<= 5% unplugged) and hysteresis recovery (>= 10%
//                      or VBUS plugged)
//   - IMU linkage:     QMI8658A wrist-raise wake, wrist-drop fast screen-off,
//                      and ODR scaling (62.5 Hz active vs 31.25 Hz idle/sleep)
//
// Zero dynamic allocation; mirrors AuroraOS kernel/core/power/power_manager.hpp
// semantics without pulling in MiBand8's ST7789/Apollo3 singletons.
// =============================================================================

#ifndef AURORA_MAGIE_POWER_MAGIE_POWER_CONTROLLER_HPP
#define AURORA_MAGIE_POWER_MAGIE_POWER_CONTROLLER_HPP

#include <stdint.h>

#include "../../../drivers/display/co5300_driver.hpp"
#include "../../../drivers/power/axp2101_driver.hpp"
#include "../../../drivers/sensor/qmi8658_driver.hpp"

namespace auroraos {
namespace magie {
namespace power {

enum class MagiePowerState : uint8_t {
    kActive = 0,
    kDim,
    kIdle,
    kSleep,
    kCritical,
};

enum class MagieWakeReason : uint8_t {
    kNone = 0,
    kBoot,
    kUserActivity,
    kWristRaise,
    kChargerPlug,
    kBatteryRecover,
};

class MagieWristDetector {
public:
    static constexpr uint32_t kDefaultSteadyMs = 300u;

    void reset() noexcept {
        steady_ms_ = 0u;
        looking_ = false;
    }

    void set_steady_threshold_ms(uint32_t ms) noexcept {
        steady_threshold_ms_ = ms;
    }

    bool process_accel(int32_t x_mg, int32_t y_mg, int32_t z_mg, uint32_t delta_ms) noexcept {
        const int32_t abs_x = (x_mg < 0) ? -x_mg : x_mg;
        const int32_t abs_y = (y_mg < 0) ? -y_mg : y_mg;
        if (z_mg > 800 && z_mg < 1200 && abs_x <= 700 && abs_y <= 700) {
            steady_ms_ += delta_ms;
            if (steady_ms_ >= steady_threshold_ms_ && !looking_) {
                looking_ = true;
                return true;
            }
        } else {
            steady_ms_ = 0u;
            looking_ = false;
        }
        return false;
    }

    static constexpr bool is_wrist_dropped(int32_t x_mg, int32_t y_mg, int32_t z_mg) noexcept {
        const int32_t abs_x = (x_mg < 0) ? -x_mg : x_mg;
        const int32_t abs_y = (y_mg < 0) ? -y_mg : y_mg;
        return (z_mg < 300) && (abs_x > 750 || abs_y > 750);
    }

private:
    uint32_t steady_ms_ = 0u;
    uint32_t steady_threshold_ms_ = kDefaultSteadyMs;
    bool looking_ = false;
};

class MagiePowerController {
public:
    static constexpr uint32_t kTimeoutActiveToDimMs = 5000u;
    static constexpr uint32_t kTimeoutDimToIdleMs = 3000u;
    static constexpr uint32_t kTimeoutIdleToSleepMs = 10000u;
    static constexpr uint8_t kCriticalEnterPct = 5u;
    static constexpr uint8_t kCriticalExitPct = 10u;

    static MagiePowerController& instance() noexcept {
        static MagiePowerController ctrl;
        return ctrl;
    }

    void init(display::Co5300Driver* display,
              sensor::Qmi8658Driver* imu = nullptr,
              uint8_t user_brightness = 0xC0u) noexcept {
        display_ = display;
        imu_ = imu;
        user_brightness_ = user_brightness;
        state_ = MagiePowerState::kActive;
        last_wake_reason_ = MagieWakeReason::kBoot;
        state_elapsed_ms_ = 0u;
        last_vbus_good_ = false;
        battery_pct_ = 100u;
        wrist_.reset();
        apply_hardware_state(MagiePowerState::kActive);
    }

    MagiePowerState state() const noexcept {
        return state_;
    }

    MagieWakeReason last_wake_reason() const noexcept {
        return last_wake_reason_;
    }

    bool is_display_on() const noexcept {
        return state_ == MagiePowerState::kActive || state_ == MagiePowerState::kDim;
    }

    uint8_t target_fps() const noexcept {
        switch (state_) {
        case MagiePowerState::kActive:
            return 30u;
        case MagiePowerState::kDim:
            return 15u;
        default:
            return 0u;
        }
    }

    void set_user_brightness(uint8_t level) noexcept {
        user_brightness_ = level;
        if (state_ == MagiePowerState::kActive && display_) {
            display_->set_brightness(user_brightness_);
        }
    }

    uint8_t user_brightness() const noexcept {
        return user_brightness_;
    }

    uint8_t battery_percent() const noexcept {
        return battery_pct_;
    }

    bool vbus_connected() const noexcept {
        return last_vbus_good_;
    }

    MagieWristDetector& wrist_detector() noexcept {
        return wrist_;
    }

    bool notify_user_activity() noexcept {
        if (state_ == MagiePowerState::kCritical) {
            return false;
        }
        state_elapsed_ms_ = 0u;
        if (state_ != MagiePowerState::kActive) {
            transition_to(MagiePowerState::kActive, MagieWakeReason::kUserActivity);
        }
        return true;
    }

    void toggle_screen_sleep() noexcept {
        if (state_ == MagiePowerState::kCritical) {
            return;
        }
        if (is_display_on()) {
            transition_to(MagiePowerState::kIdle, MagieWakeReason::kNone);
        } else {
            transition_to(MagiePowerState::kActive, MagieWakeReason::kUserActivity);
        }
    }

    void enter_sleep() noexcept {
        if (state_ == MagiePowerState::kCritical) {
            return;
        }
        transition_to(MagiePowerState::kSleep, MagieWakeReason::kNone);
    }

    void on_pmic_update(const auroraos::power::Axp2101Status& status, uint8_t battery_pct) noexcept {
        battery_pct_ = (battery_pct > 100u) ? 100u : battery_pct;
        const bool vbus_plugged_edge = status.vbus_good && !last_vbus_good_;
        last_vbus_good_ = status.vbus_good;

        if (state_ == MagiePowerState::kCritical) {
            if (status.vbus_good || battery_pct_ >= kCriticalExitPct) {
                transition_to(status.vbus_good ? MagiePowerState::kActive : MagiePowerState::kIdle,
                              status.vbus_good ? MagieWakeReason::kChargerPlug : MagieWakeReason::kBatteryRecover);
            }
            return;
        }

        if (!status.vbus_good && battery_pct_ <= kCriticalEnterPct) {
            transition_to(MagiePowerState::kCritical, MagieWakeReason::kNone);
            return;
        }

        if (vbus_plugged_edge && state_ != MagiePowerState::kActive) {
            transition_to(MagiePowerState::kActive, MagieWakeReason::kChargerPlug);
        }
    }

    void on_imu_sample(const sensor::Qmi8658Sample& sample, uint32_t delta_ms) noexcept {
        if (state_ == MagiePowerState::kCritical) {
            return;
        }
        if (state_ == MagiePowerState::kIdle || state_ == MagiePowerState::kSleep) {
            if (wrist_.process_accel(sample.accel_mg_x, sample.accel_mg_y, sample.accel_mg_z, delta_ms)) {
                transition_to(MagiePowerState::kActive, MagieWakeReason::kWristRaise);
            }
        } else if (is_display_on()) {
            if (MagieWristDetector::is_wrist_dropped(sample.accel_mg_x, sample.accel_mg_y, sample.accel_mg_z)) {
                wrist_.reset();
                transition_to(MagiePowerState::kIdle, MagieWakeReason::kNone);
            }
        }
    }

    void on_tick(uint32_t delta_ms) noexcept {
        if (state_ == MagiePowerState::kCritical || state_ == MagiePowerState::kSleep) {
            return;
        }
        state_elapsed_ms_ += delta_ms;
        if (state_ == MagiePowerState::kActive && state_elapsed_ms_ >= kTimeoutActiveToDimMs) {
            transition_to(MagiePowerState::kDim, MagieWakeReason::kNone);
        } else if (state_ == MagiePowerState::kDim && state_elapsed_ms_ >= kTimeoutDimToIdleMs) {
            transition_to(MagiePowerState::kIdle, MagieWakeReason::kNone);
        } else if (state_ == MagiePowerState::kIdle && state_elapsed_ms_ >= kTimeoutIdleToSleepMs) {
            transition_to(MagiePowerState::kSleep, MagieWakeReason::kNone);
        }
    }

    static const char* state_name(MagiePowerState s) noexcept {
        switch (s) {
        case MagiePowerState::kActive:
            return "ACTIVE";
        case MagiePowerState::kDim:
            return "DIM";
        case MagiePowerState::kIdle:
            return "IDLE";
        case MagiePowerState::kSleep:
            return "SLEEP";
        case MagiePowerState::kCritical:
            return "CRITICAL";
        default:
            return "UNKNOWN";
        }
    }

    static const char* wake_reason_name(MagieWakeReason r) noexcept {
        switch (r) {
        case MagieWakeReason::kBoot:
            return "BOOT";
        case MagieWakeReason::kUserActivity:
            return "USER_ACTIVITY";
        case MagieWakeReason::kWristRaise:
            return "WRIST_RAISE";
        case MagieWakeReason::kChargerPlug:
            return "CHARGER_PLUG";
        case MagieWakeReason::kBatteryRecover:
            return "BATTERY_RECOVER";
        default:
            return "NONE";
        }
    }

private:
    void transition_to(MagiePowerState next, MagieWakeReason reason) noexcept {
        if (reason != MagieWakeReason::kNone) {
            last_wake_reason_ = reason;
        }
        const bool changed = (state_ != next);
        state_ = next;
        state_elapsed_ms_ = 0u;
        if (changed) {
            apply_hardware_state(next);
        }
    }

    void apply_hardware_state(MagiePowerState s) noexcept {
        if (display_) {
            if (s == MagiePowerState::kActive) {
                display_->wake();
                display_->set_brightness(user_brightness_);
            } else if (s == MagiePowerState::kDim) {
                display_->wake();
                const uint8_t dim_level = static_cast<uint8_t>((static_cast<uint16_t>(user_brightness_) * 30u) / 100u);
                display_->set_brightness(dim_level > 0u ? dim_level : 1u);
            } else {
                display_->sleep();
            }
        }

        if (imu_ && imu_->initialized()) {
            const auto rate = (s == MagiePowerState::kActive || s == MagiePowerState::kDim)
                                  ? sensor::Qmi8658Rate::kNormal62Hz
                                  : sensor::Qmi8658Rate::kLow31Hz;
            imu_->set_rate(rate);
        }
    }

    display::Co5300Driver* display_ = nullptr;
    sensor::Qmi8658Driver* imu_ = nullptr;
    MagiePowerState state_ = MagiePowerState::kActive;
    MagieWakeReason last_wake_reason_ = MagieWakeReason::kBoot;
    uint32_t state_elapsed_ms_ = 0u;
    uint8_t user_brightness_ = 0xC0u;
    uint8_t battery_pct_ = 100u;
    bool last_vbus_good_ = false;
    MagieWristDetector wrist_{};
};

} // namespace power
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_POWER_MAGIE_POWER_CONTROLLER_HPP
