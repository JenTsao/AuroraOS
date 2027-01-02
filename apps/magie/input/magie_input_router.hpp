// =============================================================================
// apps/magie/input/magie_input_router.hpp
//
// Unified Touch Gesture + Dual-Button Input Router for Magie S31 V2.
//
// Connects:
//   - Cst820Driver raw touch points -> AuroraOS GestureRecognizer
//   - SW1 / SW2 physical buttons    -> MagieButtonController
//   - Outputs                       -> MagieUiApp & MagiePowerController
//
// Wake policy:
//   - When display is off (IDLE / SLEEP), the first press wakes the screen via
//     MagiePowerController::notify_user_activity() and is consumed without
//     triggering accidental UI navigation.
//   - In CRITICAL low-battery state, wake attempts are ignored until charging.
// Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_INPUT_MAGIE_INPUT_ROUTER_HPP
#define AURORA_MAGIE_INPUT_MAGIE_INPUT_ROUTER_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../../drivers/input/cst820_driver.hpp"
#include "../../../drivers/input/gesture_recognizer.hpp"
#include "../miniapp/magie_app_launcher.hpp"
#include "../power/magie_power_controller.hpp"
#include "../ui/magie_ui_app.hpp"
#include "magie_button.hpp"

namespace auroraos {
namespace magie {
namespace input {

class MagieInputRouter {
public:
    static MagieInputRouter& instance() noexcept {
        static MagieInputRouter router;
        return router;
    }

    void reset() noexcept {
        recognizer_.reset();
        buttons_.reset();
        was_pressed_ = false;
        suppress_until_release_ = false;
        last_x_ = 0u;
        last_y_ = 0u;
        last_gesture_ = GestureType::NONE;
    }

    void bind_launcher(miniapp::MagieMiniAppLauncher* launcher) noexcept {
        launcher_ = launcher;
    }

    GestureType last_gesture() const noexcept {
        return last_gesture_;
    }

    GestureEvent feed_touch(const auroraos::input::Cst820Point& raw,
                            uint32_t now_ms,
                            ui::MagieUiApp& ui,
                            power::MagiePowerController& pwr) noexcept {
        TouchPoint pt{};
        if (raw.pressed) {
            pt.x = raw.x;
            pt.y = raw.y;
            pt.state = was_pressed_ ? TouchState::MOVING : TouchState::PRESSED;
            pt.is_valid = true;
            last_x_ = raw.x;
            last_y_ = raw.y;
        } else if (was_pressed_) {
            pt.x = last_x_;
            pt.y = last_y_;
            pt.state = TouchState::RELEASED;
            pt.is_valid = true;
        } else {
            pt.x = 0u;
            pt.y = 0u;
            pt.state = TouchState::IDLE;
            pt.is_valid = false;
        }

        const bool press_edge = raw.pressed && !was_pressed_;
        const bool release_edge = !raw.pressed && was_pressed_;
        was_pressed_ = raw.pressed;

        // If display is asleep, a fresh press only wakes the screen and
        // suppresses the rest of that physical touch until finger release.
        if (press_edge && !pwr.is_display_on()) {
            pwr.notify_user_activity();
            suppress_until_release_ = true;
            recognizer_.reset();
            last_gesture_ = GestureType::NONE;
            return GestureEvent{GestureType::NONE, pt.x, pt.y};
        }

        if (suppress_until_release_) {
            if (release_edge || !raw.pressed) {
                suppress_until_release_ = false;
            }
            last_gesture_ = GestureType::NONE;
            return GestureEvent{GestureType::NONE, pt.x, pt.y};
        }

        if (!pwr.is_display_on()) {
            last_gesture_ = GestureType::NONE;
            return GestureEvent{GestureType::NONE, pt.x, pt.y};
        }

        if (pt.is_valid) {
            pwr.notify_user_activity();
        }

        const GestureEvent ev = recognizer_.feed_touch_point(pt, now_ms);
        last_gesture_ = ev.type;
        dispatch_gesture(ev, ui, pwr, launcher_);
        return ev;
    }

    size_t feed_buttons(bool user_pressed,
                        bool power_pressed,
                        uint32_t delta_ms,
                        ui::MagieUiApp& ui,
                        power::MagiePowerController& pwr) noexcept {
        MagieButtonEvent events[2];
        const size_t n = buttons_.poll(user_pressed, power_pressed, delta_ms, events, 2u);
        for (size_t i = 0; i < n; ++i) {
            dispatch_button(events[i], ui, pwr);
        }
        return n;
    }

private:
    static void dispatch_gesture(const GestureEvent& ev,
                                 ui::MagieUiApp& ui,
                                 power::MagiePowerController& pwr,
                                 miniapp::MagieMiniAppLauncher* launcher) noexcept {
        switch (ev.type) {
        case GestureType::SWIPE_LEFT:
            ui.next_page();
            break;
        case GestureType::SWIPE_RIGHT:
            ui.prev_page();
            break;
        case GestureType::LONG_PRESS:
            if (ui.current_page() == ui::MagiePage::kOrnament) {
                ui.ornament_screen().toggle_mode();
            } else if (ui.current_page() == ui::MagiePage::kPowerSettings) {
                const uint8_t next_b = ui.power_screen().step_brightness();
                pwr.set_user_brightness(next_b);
                ui.set_brightness(next_b);
            }
            break;
        case GestureType::TAP:
            if (ui.current_page() == ui::MagiePage::kAppHub) {
                const int8_t tile = ui::MagieAppHubScreen::hit_test_tile(static_cast<int16_t>(ev.x),
                                                                         static_cast<int16_t>(ev.y));
                if (tile >= 0 && tile < static_cast<int8_t>(ui::MagiePage::kCount)) {
                    ui.app_hub_screen().select_tile(static_cast<uint8_t>(tile));
                    if (!launcher || launcher->launch_tile(static_cast<uint8_t>(tile)) == miniapp::LaunchResult::kNotFound) {
                        ui.switch_page(static_cast<ui::MagiePage>(tile));
                    }
                }
            } else if (ui.current_page() == ui::MagiePage::kPowerSettings) {
                const uint8_t next_b = ui.power_screen().step_brightness();
                pwr.set_user_brightness(next_b);
                ui.set_brightness(next_b);
            }
            break;
        default:
            break;
        }
    }

    static void dispatch_button(const MagieButtonEvent& ev,
                                ui::MagieUiApp& ui,
                                power::MagiePowerController& pwr) noexcept {
        // Consume wake button event without firing UI navigation while asleep.
        if (!pwr.is_display_on()) {
            pwr.notify_user_activity();
            return;
        }

        if (ev.id == MagieButtonId::kUser) {
            pwr.notify_user_activity();
            switch (ev.action) {
            case MagieButtonAction::kShortClick:
                ui.next_page();
                break;
            case MagieButtonAction::kDoubleClick:
                ui.ornament_screen().toggle_mode();
                break;
            case MagieButtonAction::kLongPress:
                ui.ornament_screen().next_preset();
                break;
            default:
                break;
            }
        } else if (ev.id == MagieButtonId::kPower) {
            switch (ev.action) {
            case MagieButtonAction::kShortClick:
                pwr.toggle_screen_sleep();
                break;
            case MagieButtonAction::kLongPress:
                pwr.enter_sleep();
                break;
            default:
                break;
            }
        }
    }

    GestureRecognizer recognizer_{};
    MagieButtonController buttons_{};
    miniapp::MagieMiniAppLauncher* launcher_ = nullptr;
    bool was_pressed_ = false;
    bool suppress_until_release_ = false;
    uint16_t last_x_ = 0u;
    uint16_t last_y_ = 0u;
    GestureType last_gesture_ = GestureType::NONE;
};

} // namespace input
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_INPUT_MAGIE_INPUT_ROUTER_HPP
