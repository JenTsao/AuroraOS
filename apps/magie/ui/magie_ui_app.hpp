// =============================================================================
// apps/magie/ui/magie_ui_app.hpp
//
// Magie S31 V2 UI Application & CO5300 Banded Rendering Pipeline
//
// Connects AuroraOS UI::UiManager + UI::ScreenNavigator + FrameSchedulerV2 to
// Co5300Driver via UI::IBandSink:
//   - Banded framebuffer: FrameBuffer<DISPLAY_WIDTH, AURORA_UI_BAND_H>
//     (on magie_s31_v2: 466x32 RGB565 = 29,824 B in internal SRAM, 15 bands of
//     32/18 even rows satisfying CO5300's 2-pixel alignment constraint).
//   - Optional tearing-effect (TE) sync on PIN_LCD_TE before pushing band 0
//     with a bounded poll guard so stubbed/disconnected GPIO never hangs.
//   - Zero dynamic allocation: all 4 circular screens, framebuffer, and
//     renderer live statically inside MagieUiApp.
// =============================================================================

#ifndef AURORA_MAGIE_UI_MAGIE_UI_APP_HPP
#define AURORA_MAGIE_UI_MAGIE_UI_APP_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../../drivers/display/co5300_driver.hpp"
#include "../../../hal/gpio_hal.hpp"
#include "../../../ui/ui_config.hpp"
#include "../../../ui/ui_manager.hpp"
#include "magie_screens.hpp"

namespace auroraos {
namespace magie {
namespace ui {

enum class MagiePage : uint8_t {
    kOrnament = 0,
    kWatchFace = 1,
    kAppHub = 2,
    kPowerSettings = 3,
    kCount = 4,
};

class MagieUiApp final : public UI::IBandSink {
public:
    static constexpr uint32_t kDefaultTePin = 8u; // PIN_LCD_TE on Magie S31 V2
    static constexpr uint32_t kTePollMaxIter = 64u;

    static MagieUiApp& instance() noexcept {
        static MagieUiApp app;
        return app;
    }

    bool init(display::Co5300Driver* display,
              hal::IGpioHal* gpio = nullptr,
              uint32_t te_pin = kDefaultTePin) noexcept {
        display_ = display;
        gpio_ = gpio;
        te_pin_ = te_pin;
        bands_flushed_ = 0u;
        frames_rendered_ = 0u;
        current_page_ = MagiePage::kOrnament;

        UI::UiManager& ui = UI::UiManager::instance();
        ui.set_renderer(&renderer_);
        ui.set_band_sink(this);

        // Static screens (zero heap allocation): mount directly on UiManager
        // instead of ScreenNavigator::replace(), which calls `delete` on old screens.
        ornament_screen_.on_create();
        watch_screen_.on_create();
        app_hub_screen_.on_create();
        power_screen_.on_create();

        active_screen_ = &ornament_screen_;
        ui.set_root_view(active_screen_);
        active_screen_->on_show();
        active_screen_->invalidate();
        initialized_ = true;
        return true;
    }

    bool initialized() const noexcept {
        return initialized_;
    }

    void set_te_sync_enabled(bool enabled) noexcept {
        te_sync_enabled_ = enabled;
        telemetry_.te_sync_enabled = enabled;
        power_screen_.update_telemetry(telemetry_);
    }

    bool te_sync_enabled() const noexcept {
        return te_sync_enabled_;
    }

    bool set_brightness(uint8_t level) noexcept {
        telemetry_.brightness = level;
        power_screen_.update_telemetry(telemetry_);
        if (display_) {
            return display_->set_brightness(level);
        }
        return false;
    }

    void sync_telemetry(const MagieUiTelemetry& t) noexcept {
        telemetry_ = t;
        telemetry_.te_sync_enabled = te_sync_enabled_;
        watch_screen_.update_telemetry(telemetry_);
        power_screen_.update_telemetry(telemetry_);
    }

    void switch_page(MagiePage page) noexcept {
        const uint8_t idx = static_cast<uint8_t>(page);
        if (idx >= static_cast<uint8_t>(MagiePage::kCount)) {
            return;
        }
        UI::Screen* target = screen_for(page);
        if (!target) {
            return;
        }
        if (active_screen_ && active_screen_ != target) {
            active_screen_->on_hide();
        }
        current_page_ = page;
        active_screen_ = target;
        UI::UiManager::instance().set_root_view(active_screen_);
        active_screen_->on_show();
        active_screen_->invalidate();
    }

    void next_page() noexcept {
        const uint8_t next = static_cast<uint8_t>((static_cast<uint8_t>(current_page_) + 1u) %
                                                  static_cast<uint8_t>(MagiePage::kCount));
        switch_page(static_cast<MagiePage>(next));
    }

    void prev_page() noexcept {
        const uint8_t count = static_cast<uint8_t>(MagiePage::kCount);
        const uint8_t prev = static_cast<uint8_t>((static_cast<uint8_t>(current_page_) + count - 1u) % count);
        switch_page(static_cast<MagiePage>(prev));
    }

    MagiePage current_page() const noexcept {
        return current_page_;
    }

    MagieOrnamentScreen& ornament_screen() noexcept {
        return ornament_screen_;
    }

    MagieWatchFaceScreen& watch_screen() noexcept {
        return watch_screen_;
    }

    MagieAppHubScreen& app_hub_screen() noexcept {
        return app_hub_screen_;
    }

    MagiePowerSettingsScreen& power_screen() noexcept {
        return power_screen_;
    }

    uint32_t bands_flushed() const noexcept {
        return bands_flushed_;
    }

    uint32_t frames_rendered() const noexcept {
        return frames_rendered_;
    }

    void on_frame_render() noexcept {
        if (!initialized_) {
            return;
        }
        if (current_page_ == MagiePage::kOrnament) {
            ornament_screen_.advance_anim();
        }
        UI::UiManager::instance().render();
        ++frames_rendered_;
    }

    // -------------------------------------------------------------------------
    // UI::IBandSink implementation
    // -------------------------------------------------------------------------
    UI::UIRenderer& begin_band(int16_t /*logical_top*/, uint16_t /*rows*/) noexcept override {
        fb_.clear(color::kBlack);
        return renderer_;
    }

    void end_band(int16_t logical_top, uint16_t rows) noexcept override {
        if (!display_ || rows == 0u || logical_top < 0) {
            return;
        }

        if (te_sync_enabled_ && logical_top == 0 && gpio_) {
            wait_te_pulse();
        }

        const uint16_t y0 = static_cast<uint16_t>(logical_top);
        const uint16_t y1 = static_cast<uint16_t>(y0 + rows - 1u);
        const display::Co5300Window win =
            display_->set_window(0u, y0, static_cast<uint16_t>(DISPLAY_WIDTH - 1u), y1);
        const uint16_t win_rows = static_cast<uint16_t>(win.y1 - win.y0 + 1u);
        const uint16_t clamped_rows = (win_rows <= AURORA_UI_BAND_H) ? win_rows : AURORA_UI_BAND_H;
        const size_t byte_len = static_cast<size_t>(DISPLAY_WIDTH) * clamped_rows * sizeof(ColorRGB565);

        display_->write_pixels(reinterpret_cast<const uint8_t*>(fb_.get_raw_buffer()), byte_len);
        ++bands_flushed_;
    }

private:
    MagieUiApp() : fb_(), renderer_(fb_) {}

    UI::Screen* screen_for(MagiePage page) noexcept {
        switch (page) {
        case MagiePage::kOrnament:
            return &ornament_screen_;
        case MagiePage::kWatchFace:
            return &watch_screen_;
        case MagiePage::kAppHub:
            return &app_hub_screen_;
        case MagiePage::kPowerSettings:
            return &power_screen_;
        default:
            return &ornament_screen_;
        }
    }

    void wait_te_pulse() const noexcept {
        // Bounded poll for tearing-effect rising signal on PIN_LCD_TE.
        for (uint32_t i = 0; i < kTePollMaxIter; ++i) {
            if (gpio_->read_pin(te_pin_)) {
                break;
            }
        }
    }

    FrameBuffer<DISPLAY_WIDTH, AURORA_UI_BAND_H> fb_;
    UI::UIRenderer renderer_;

    MagieOrnamentScreen ornament_screen_;
    MagieWatchFaceScreen watch_screen_;
    MagieAppHubScreen app_hub_screen_;
    MagiePowerSettingsScreen power_screen_;
    UI::Screen* active_screen_ = nullptr;

    display::Co5300Driver* display_ = nullptr;
    hal::IGpioHal* gpio_ = nullptr;
    uint32_t te_pin_ = kDefaultTePin;
    bool te_sync_enabled_ = true;
    bool initialized_ = false;
    MagiePage current_page_ = MagiePage::kOrnament;
    MagieUiTelemetry telemetry_{};
    uint32_t bands_flushed_ = 0u;
    uint32_t frames_rendered_ = 0u;
};

} // namespace ui
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_UI_MAGIE_UI_APP_HPP
