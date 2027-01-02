// =============================================================================
// apps/magie/input/magie_button.hpp
//
// Dual-Button Debounce & Gesture State Machine for Magie S31 V2:
//   - SW1 (User/Boot, GPIO61, active-low)
//   - SW2 (Power,     GPIO3,  active-high)
//
// Timings aligned with No-Chicken/Magie official bsp_button.c:
//   - 20 ms polling cadence
//   - 40 ms debounce window
//   - 300 ms double-click window
//   - 1000 ms long-press threshold
//
// One physical gesture emits exactly one event:
//   - Long-press fires immediately once held >= 1000 ms (release stays silent).
//   - Double-click fires immediately on the second confirmed press within 300 ms.
//   - Short-click fires once the 300 ms double-click window expires cleanly.
// Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_INPUT_MAGIE_BUTTON_HPP
#define AURORA_MAGIE_INPUT_MAGIE_BUTTON_HPP

#include <stddef.h>
#include <stdint.h>

namespace auroraos {
namespace magie {
namespace input {

enum class MagieButtonId : uint8_t {
    kUser = 0,
    kPower = 1,
};

enum class MagieButtonAction : uint8_t {
    kNone = 0,
    kShortClick,
    kDoubleClick,
    kLongPress,
};

struct MagieButtonEvent {
    MagieButtonId id = MagieButtonId::kUser;
    MagieButtonAction action = MagieButtonAction::kNone;
};

class MagieButtonController {
public:
    static constexpr uint32_t kDebounceMs = 40u;
    static constexpr uint32_t kDoubleClickWindowMs = 300u;
    static constexpr uint32_t kLongPressMs = 1000u;

    void reset() noexcept {
        user_ = ButtonState{};
        power_ = ButtonState{};
    }

    size_t poll(bool user_pressed,
                bool power_pressed,
                uint32_t delta_ms,
                MagieButtonEvent* out,
                size_t max_out) noexcept {
        size_t emitted = 0u;
        const MagieButtonAction u_act = step_button(user_, user_pressed, delta_ms);
        if (u_act != MagieButtonAction::kNone && out && emitted < max_out) {
            out[emitted++] = MagieButtonEvent{MagieButtonId::kUser, u_act};
        }
        const MagieButtonAction p_act = step_button(power_, power_pressed, delta_ms);
        if (p_act != MagieButtonAction::kNone && out && emitted < max_out) {
            out[emitted++] = MagieButtonEvent{MagieButtonId::kPower, p_act};
        }
        return emitted;
    }

    bool user_stable_pressed() const noexcept {
        return user_.stable;
    }

    bool power_stable_pressed() const noexcept {
        return power_.stable;
    }

private:
    struct ButtonState {
        bool stable = false;
        bool candidate = false;
        uint32_t same_ms = 0u;
        uint32_t held_ms = 0u;
        bool reported = false;
        bool click_pending = false;
        uint32_t click_wait_ms = 0u;
    };

    static MagieButtonAction step_button(ButtonState& s, bool raw_pressed, uint32_t delta_ms) noexcept {
        // 1. Debounce raw sample
        if (raw_pressed == s.candidate) {
            s.same_ms += delta_ms;
        } else {
            s.candidate = raw_pressed;
            s.same_ms = delta_ms;
        }

        const bool prev_stable = s.stable;
        if (s.same_ms >= kDebounceMs) {
            s.stable = s.candidate;
        }

        // 2. Confirmed press edge
        if (s.stable && !prev_stable) {
            s.held_ms = 0u;
            if (s.click_pending) {
                s.click_pending = false;
                s.click_wait_ms = 0u;
                s.reported = true;
                return MagieButtonAction::kDoubleClick;
            }
            s.reported = false;
            return MagieButtonAction::kNone;
        }

        // 3. Held state -> long press fires immediately once threshold reached
        if (s.stable) {
            s.held_ms += delta_ms;
            if (!s.reported && s.held_ms >= kLongPressMs) {
                s.reported = true;
                s.click_pending = false;
                s.click_wait_ms = 0u;
                return MagieButtonAction::kLongPress;
            }
            return MagieButtonAction::kNone;
        }

        // 4. Confirmed release edge -> enter double-click wait window if unreported
        if (!s.stable && prev_stable) {
            s.held_ms = 0u;
            if (!s.reported) {
                s.click_pending = true;
                s.click_wait_ms = 0u;
            }
            s.reported = false;
            return MagieButtonAction::kNone;
        }

        // 5. Idle while waiting for a possible second click
        if (s.click_pending) {
            s.click_wait_ms += delta_ms;
            if (s.click_wait_ms >= kDoubleClickWindowMs) {
                s.click_pending = false;
                s.click_wait_ms = 0u;
                return MagieButtonAction::kShortClick;
            }
        }
        return MagieButtonAction::kNone;
    }

    ButtonState user_{};
    ButtonState power_{};
};

} // namespace input
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_INPUT_MAGIE_BUTTON_HPP
