// =============================================================================
// apps/magie/ui/magie_screens.hpp
//
// 466x466 Circular AMOLED Screen Suite for Magie S31 V2:
//   1. MagieOrnamentScreen      - Pendant ornament main screen (IMG/GIF modes)
//   2. MagieWatchFaceScreen     - Circular watch face with outer battery arc
//   3. MagieAppHubScreen        - 2x2 circular-safe application hub
//   4. MagiePowerSettingsScreen - Battery/PMIC telemetry, brightness, storage/TE
//
// All coordinates derive from RoundLayout<DISPLAY_WIDTH, DISPLAY_HEIGHT> so the
// screens render safely on 466x466 firmware and under host unit tests.
// Zero dynamic memory allocation.
// =============================================================================

#ifndef AURORA_MAGIE_UI_MAGIE_SCREENS_HPP
#define AURORA_MAGIE_UI_MAGIE_SCREENS_HPP

#include <stddef.h>
#include <stdint.h>

#include "../../../drivers/power/axp2101_driver.hpp"
#include "../../../ui/font5x7_data.hpp"
#include "../../../ui/screen.hpp"
#include "../media/magie_asset_player.hpp"
#include "round_layout.hpp"

namespace auroraos {
namespace magie {
namespace ui {

namespace color {
constexpr ColorRGB565 kBlack = 0x0000;
constexpr ColorRGB565 kWhite = 0xFFFF;
constexpr ColorRGB565 kSurface = 0x10A2;
constexpr ColorRGB565 kBorder = 0x39E7;
constexpr ColorRGB565 kCyan = 0x07FF;
constexpr ColorRGB565 kMint = 0x07E8;
constexpr ColorRGB565 kAmber = 0xFD20;
constexpr ColorRGB565 kMagenta = 0xF81F;
constexpr ColorRGB565 kCoral = 0xFB2C;
constexpr ColorRGB565 kMuted = 0x8410;
} // namespace color

using MagieLayout = RoundLayout<DISPLAY_WIDTH, DISPLAY_HEIGHT>;

struct MagieUiTelemetry {
    uint8_t hour = 12;
    uint8_t minute = 0;
    uint8_t second = 0;
    uint16_t year = 2027;
    uint8_t month = 1;
    uint8_t day = 2;
    uint8_t battery_pct = 100;
    uint16_t vbat_mv = 4150;
    auroraos::power::Axp2101ChargeState charge_state = auroraos::power::Axp2101ChargeState::kNone;
    bool vbus_good = false;
    bool imu_active = false;
    bool storage_mounted = false;
    bool te_sync_enabled = true;
    uint8_t brightness = 0xC0;
};

namespace detail {

inline void fmt_2digit(char* dst, uint8_t v) noexcept {
    dst[0] = static_cast<char>('0' + ((v / 10u) % 10u));
    dst[1] = static_cast<char>('0' + (v % 10u));
}

inline size_t fmt_u32(char* dst, size_t cap, uint32_t v) noexcept {
    if (cap == 0u) {
        return 0u;
    }
    char rev[12];
    size_t n = 0u;
    if (v == 0u) {
        rev[n++] = '0';
    } else {
        while (v > 0u && n < sizeof(rev)) {
            rev[n++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        }
    }
    size_t out = 0u;
    while (n > 0u && out + 1u < cap) {
        dst[out++] = rev[--n];
    }
    dst[out] = '\0';
    return out;
}

inline void draw_centered_text(UI::UIRenderer& renderer,
                               int16_t cy,
                               const char* text,
                               uint8_t scale,
                               ColorRGB565 fg,
                               ColorRGB565 bg) noexcept {
    if (!text) {
        return;
    }
    int32_t len = 0;
    while (text[len] != '\0') {
        ++len;
    }
    const int32_t char_adv = static_cast<int32_t>(6u) * scale;
    const int32_t total_w = (len > 0) ? (len * char_adv - scale) : 0;
    const int16_t x = static_cast<int16_t>(MagieLayout::kCenterX - total_w / 2);
    renderer.draw_string(x, cy, text, scale, fg, bg, font5x7_data);
}

inline void draw_page_dots(UI::UIRenderer& renderer, uint8_t active_idx, uint8_t count) noexcept {
    const int16_t y = static_cast<int16_t>(MagieLayout::kCenterY + MagieLayout::kRadius - 20);
    const int16_t spacing = 14;
    const int16_t start_x =
        static_cast<int16_t>(MagieLayout::kCenterX - ((static_cast<int16_t>(count) - 1) * spacing) / 2);
    for (uint8_t i = 0; i < count; ++i) {
        const int16_t cx = static_cast<int16_t>(start_x + i * spacing);
        const ColorRGB565 c = (i == active_idx) ? color::kCyan : color::kBorder;
        renderer.fill_circle(cx, y, (i == active_idx) ? 4u : 3u, c);
    }
}

} // namespace detail

// =============================================================================
// 1. Pendant Ornament Main Screen (挂坠装饰主屏)
// =============================================================================
class MagieOrnamentScreen final : public UI::Screen {
public:
    enum class Mode : uint8_t {
        kImage = 0,
        kGif = 1,
    };

    static constexpr uint8_t kPresetCount = 4;

    void toggle_mode() noexcept {
        mode_ = (mode_ == Mode::kImage) ? Mode::kGif : Mode::kImage;
        invalidate();
    }

    Mode mode() const noexcept {
        return mode_;
    }

    void next_preset() noexcept {
        preset_ = static_cast<uint8_t>((preset_ + 1u) % kPresetCount);
        invalidate();
    }

    void prev_preset() noexcept {
        preset_ = static_cast<uint8_t>((preset_ + kPresetCount - 1u) % kPresetCount);
        invalidate();
    }

    uint8_t preset() const noexcept {
        return preset_;
    }

    void advance_anim() noexcept {
        if (mode_ == Mode::kGif) {
            anim_phase_ = static_cast<uint8_t>((anim_phase_ + 1u) & 0x1Fu);
            invalidate();
        }
    }

    void set_asset_manager(const media::MagieAssetManager* mgr) noexcept {
        asset_manager_ = mgr;
        invalidate();
    }

    static bool draw_rle565_frame(UI::UIRenderer& renderer, const media::MagieFrameDesc& frame) noexcept {
        if (!frame.data || frame.data_len == 0u || (frame.data_len % 3u) != 0u || frame.width == 0u ||
            frame.height == 0u || !frame.rle_encoded) {
            return false;
        }
        const int16_t ox = static_cast<int16_t>(MagieLayout::kCenterX - static_cast<int16_t>(frame.width / 2u));
        const int16_t oy = static_cast<int16_t>(MagieLayout::kCenterY - static_cast<int16_t>(frame.height / 2u));
        uint16_t x = 0u;
        uint16_t y = 0u;

        for (size_t i = 0u; i < frame.data_len && y < frame.height; i += 3u) {
            uint16_t rem = frame.data[i];
            if (rem == 0u) {
                return false;
            }
            const ColorRGB565 px =
                static_cast<ColorRGB565>(frame.data[i + 1u] | (static_cast<uint16_t>(frame.data[i + 2u]) << 8));
            while (rem > 0u && y < frame.height) {
                const uint16_t row_left = static_cast<uint16_t>(frame.width - x);
                const uint16_t span = (rem < row_left) ? rem : row_left;
                renderer.fill_rect(static_cast<int16_t>(ox + static_cast<int16_t>(x)),
                                   static_cast<int16_t>(oy + static_cast<int16_t>(y)), span, 1u, px);
                x = static_cast<uint16_t>(x + span);
                rem = static_cast<uint16_t>(rem - span);
                if (x >= frame.width) {
                    x = 0u;
                    ++y;
                }
            }
        }
        return true;
    }

    void draw(UI::UIRenderer& renderer) override {
        renderer.fill_rect(x_, y_, width_, height_, color::kBlack);

        static constexpr ColorRGB565 kPalettes[kPresetCount] = {
            color::kCyan,
            color::kMagenta,
            color::kAmber,
            color::kMint,
        };
        const ColorRGB565 accent = kPalettes[preset_ % kPresetCount];
        const int16_t cx = MagieLayout::kCenterX;
        const int16_t cy = MagieLayout::kCenterY;
        const uint16_t outer_r = (MagieLayout::kRadius > 10u) ? static_cast<uint16_t>(MagieLayout::kRadius - 10u) : 10u;

        renderer.draw_circle(cx, cy, outer_r, accent);

        bool drew_asset = false;
        const media::MagieAssetKind effective_mode =
            asset_manager_ ? asset_manager_->mode()
                           : ((mode_ == Mode::kGif) ? media::MagieAssetKind::kGif : media::MagieAssetKind::kImage);
        if (asset_manager_) {
            const media::MagieFrameDesc* frame = asset_manager_->current_frame();
            if (frame) {
                drew_asset = draw_rle565_frame(renderer, *frame);
            }
        }

        if (!drew_asset) {
            const uint16_t pulse = static_cast<uint16_t>((anim_phase_ < 16u) ? anim_phase_ : (31u - anim_phase_));
            const uint16_t orb_r = static_cast<uint16_t>((outer_r / 2u) + (pulse / 2u));
            renderer.fill_circle(cx, cy, orb_r, color::kSurface);
            renderer.draw_circle(cx, cy, orb_r, accent);
            const uint8_t title_scale = (MagieLayout::kDiameter >= 320u) ? 3u : 2u;
            detail::draw_centered_text(renderer, static_cast<int16_t>(cy - 20), "MAGIE", title_scale, color::kWhite,
                                       color::kSurface);
        }

        const char* badge = (effective_mode == media::MagieAssetKind::kImage) ? "MODE: IMG" : "MODE: GIF";
        detail::draw_centered_text(renderer, static_cast<int16_t>(cy + outer_r - 52), badge, 2u, accent, color::kBlack);

        detail::draw_page_dots(renderer, 0u, 4u);
    }

private:
    Mode mode_ = Mode::kImage;
    uint8_t preset_ = 0u;
    uint8_t anim_phase_ = 0u;
    const media::MagieAssetManager* asset_manager_ = nullptr;
};

// =============================================================================
// 2. Circular Watch Face Screen (466x466 圆屏表盘)
// =============================================================================
class MagieWatchFaceScreen final : public UI::Screen {
public:
    void update_telemetry(const MagieUiTelemetry& t) noexcept {
        if (telemetry_.hour != t.hour || telemetry_.minute != t.minute || telemetry_.second != t.second ||
            telemetry_.battery_pct != t.battery_pct || telemetry_.vbus_good != t.vbus_good ||
            telemetry_.imu_active != t.imu_active) {
            telemetry_ = t;
            invalidate();
        }
    }

    void draw(UI::UIRenderer& renderer) override {
        renderer.fill_rect(x_, y_, width_, height_, color::kBlack);

        const int16_t cx = MagieLayout::kCenterX;
        const int16_t cy = MagieLayout::kCenterY;
        const uint16_t ring_r = (MagieLayout::kRadius > 15u) ? static_cast<uint16_t>(MagieLayout::kRadius - 15u) : 12u;

        // Outer circular track + battery percentage arc starting from 12 o'clock (270 deg)
        renderer.draw_circle(cx, cy, ring_r, color::kBorder);
        const uint16_t sweep = static_cast<uint16_t>((static_cast<uint32_t>(telemetry_.battery_pct) * 360u) / 100u);
        const ColorRGB565 arc_color = (telemetry_.battery_pct <= 20u) ? color::kCoral : color::kMint;
        if (sweep >= 360u) {
            renderer.draw_circle(cx, cy, ring_r, arc_color);
        } else if (sweep > 0u) {
            renderer.draw_arc(cx, cy, ring_r, 270u, static_cast<uint16_t>((270u + sweep) % 360u), arc_color);
        }

        // Digital clock HH:MM:SS
        char time_buf[9];
        detail::fmt_2digit(&time_buf[0], telemetry_.hour);
        time_buf[2] = ':';
        detail::fmt_2digit(&time_buf[3], telemetry_.minute);
        time_buf[5] = ':';
        detail::fmt_2digit(&time_buf[6], telemetry_.second);
        time_buf[8] = '\0';

        const uint8_t time_scale = (MagieLayout::kDiameter >= 320u) ? 4u : 2u;
        detail::draw_centered_text(renderer, static_cast<int16_t>(cy - 24), time_buf, time_scale, color::kWhite,
                                   color::kBlack);

        // Date YYYY-MM-DD
        char date_buf[11];
        detail::fmt_2digit(&date_buf[0], static_cast<uint8_t>(telemetry_.year / 100u));
        detail::fmt_2digit(&date_buf[2], static_cast<uint8_t>(telemetry_.year % 100u));
        date_buf[4] = '-';
        detail::fmt_2digit(&date_buf[5], telemetry_.month);
        date_buf[7] = '-';
        detail::fmt_2digit(&date_buf[8], telemetry_.day);
        date_buf[10] = '\0';
        detail::draw_centered_text(renderer, static_cast<int16_t>(cy + 20), date_buf, 2u, color::kMuted, color::kBlack);

        // Status row: charging + IMU indicator
        const char* status = telemetry_.vbus_good ? "CHG" : (telemetry_.imu_active ? "IMU ON" : "IDLE");
        detail::draw_centered_text(renderer, static_cast<int16_t>(cy + 46), status, 2u,
                                   telemetry_.vbus_good ? color::kAmber : color::kCyan, color::kBlack);

        detail::draw_page_dots(renderer, 1u, 4u);
    }

private:
    MagieUiTelemetry telemetry_{};
};

// =============================================================================
// 3. Circular-Safe App Hub Screen (应用大厅 - 2x2 Inscribed Square Grid)
// =============================================================================
class MagieAppHubScreen final : public UI::Screen {
public:
    static constexpr uint8_t kTileCount = 4;

    void select_tile(uint8_t idx) noexcept {
        if (idx < kTileCount && selected_ != idx) {
            selected_ = idx;
            invalidate();
        }
    }

    uint8_t selected_index() const noexcept {
        return selected_;
    }

    // Returns tile index [0..3] if (x, y) lands on a 2x2 tile inside the safe
    // inscribed square, or -1 otherwise.
    static constexpr int8_t hit_test_tile(int16_t x, int16_t y) noexcept {
        if (!MagieLayout::point_in_circle(x, y, 4u)) {
            return -1;
        }
        const int16_t left = MagieLayout::kSafeLeft;
        const int16_t top = MagieLayout::kSafeTop;
        const uint16_t side = MagieLayout::kSafeSquareSide;
        const uint16_t gap = 12u;
        const uint16_t tile_w = (side > gap) ? static_cast<uint16_t>((side - gap) / 2u) : 16u;
        const uint16_t tile_h = tile_w;

        for (uint8_t i = 0; i < kTileCount; ++i) {
            const int16_t tx = static_cast<int16_t>(left + (i & 1u) * (tile_w + gap));
            const int16_t ty = static_cast<int16_t>(top + (i >> 1) * (tile_h + gap));
            if (x >= tx && x < tx + static_cast<int16_t>(tile_w) && y >= ty && y < ty + static_cast<int16_t>(tile_h)) {
                return static_cast<int8_t>(i);
            }
        }
        return -1;
    }

    void draw(UI::UIRenderer& renderer) override {
        renderer.fill_rect(x_, y_, width_, height_, color::kBlack);

        static constexpr const char* kLabels[kTileCount] = {"ORNAMENT", "WATCH", "IMU", "POWER"};
        static constexpr ColorRGB565 kAccents[kTileCount] = {color::kMagenta, color::kCyan, color::kMint,
                                                             color::kAmber};

        const int16_t left = MagieLayout::kSafeLeft;
        const int16_t top = MagieLayout::kSafeTop;
        const uint16_t side = MagieLayout::kSafeSquareSide;
        const uint16_t gap = 12u;
        const uint16_t tile_w = (side > gap) ? static_cast<uint16_t>((side - gap) / 2u) : 16u;
        const uint16_t tile_h = tile_w;

        for (uint8_t i = 0; i < kTileCount; ++i) {
            const int16_t tx = static_cast<int16_t>(left + (i & 1u) * (tile_w + gap));
            const int16_t ty = static_cast<int16_t>(top + (i >> 1) * (tile_h + gap));
            const bool sel = (i == selected_);
            renderer.fill_round_rect(tx, ty, tile_w, tile_h, 14u, color::kSurface);
            renderer.draw_round_rect(tx, ty, tile_w, tile_h, 14u, sel ? kAccents[i] : color::kBorder);
            renderer.draw_string(static_cast<int16_t>(tx + 10), static_cast<int16_t>(ty + tile_h / 2 - 4), kLabels[i],
                                 1u, sel ? color::kWhite : kAccents[i], color::kSurface, font5x7_data);
        }

        detail::draw_page_dots(renderer, 2u, 4u);
    }

private:
    uint8_t selected_ = 0u;
};

// =============================================================================
// 4. Power & Settings Screen (电量与设置页)
// =============================================================================
class MagiePowerSettingsScreen final : public UI::Screen {
public:
    void update_telemetry(const MagieUiTelemetry& t) noexcept {
        if (telemetry_.battery_pct != t.battery_pct || telemetry_.vbat_mv != t.vbat_mv ||
            telemetry_.brightness != t.brightness || telemetry_.storage_mounted != t.storage_mounted ||
            telemetry_.te_sync_enabled != t.te_sync_enabled || telemetry_.charge_state != t.charge_state) {
            telemetry_ = t;
            invalidate();
        }
    }

    uint8_t step_brightness() noexcept {
        static constexpr uint8_t kLevels[4] = {0x40, 0x80, 0xC0, 0xFF};
        for (uint8_t i = 0; i < 4u; ++i) {
            if (telemetry_.brightness < kLevels[i]) {
                telemetry_.brightness = kLevels[i];
                invalidate();
                return telemetry_.brightness;
            }
        }
        telemetry_.brightness = kLevels[0];
        invalidate();
        return telemetry_.brightness;
    }

    void draw(UI::UIRenderer& renderer) override {
        renderer.fill_rect(x_, y_, width_, height_, color::kBlack);

        const int16_t top = MagieLayout::kSafeTop;
        const int16_t left = MagieLayout::kSafeLeft;
        const uint16_t side = MagieLayout::kSafeSquareSide;

        detail::draw_centered_text(renderer, static_cast<int16_t>(top + 8), "POWER & SYS", 2u, color::kAmber,
                                   color::kBlack);

        // Battery line: BAT: XX% XXXXmV
        char line[24];
        size_t p = 0;
        const char* prefix = "BAT ";
        while (prefix[p] != '\0') {
            line[p] = prefix[p];
            ++p;
        }
        p += detail::fmt_u32(&line[p], sizeof(line) - p, telemetry_.battery_pct);
        if (p + 2u < sizeof(line)) {
            line[p++] = '%';
            line[p++] = ' ';
        }
        p += detail::fmt_u32(&line[p], sizeof(line) - p, telemetry_.vbat_mv);
        if (p + 3u < sizeof(line)) {
            line[p++] = 'm';
            line[p++] = 'V';
            line[p] = '\0';
        }
        detail::draw_centered_text(renderer, static_cast<int16_t>(top + 44), line, 2u, color::kMint, color::kBlack);

        // Brightness bar inside inscribed square
        const int16_t bar_y = static_cast<int16_t>(top + 84);
        const uint16_t bar_w = (side > 24u) ? static_cast<uint16_t>(side - 24u) : side;
        const int16_t bar_x = static_cast<int16_t>(left + 12);
        renderer.draw_rect(bar_x, bar_y, bar_w, 16u, color::kBorder);
        const uint16_t fill_w = static_cast<uint16_t>((static_cast<uint32_t>(bar_w - 2u) * telemetry_.brightness) / 255u);
        if (fill_w > 0u) {
            renderer.fill_rect(static_cast<int16_t>(bar_x + 1), static_cast<int16_t>(bar_y + 1), fill_w, 14u,
                               color::kCyan);
        }

        detail::draw_centered_text(renderer, static_cast<int16_t>(bar_y + 28),
                                   telemetry_.storage_mounted ? "FS: /storage OK" : "FS: UNMOUNTED", 1u, color::kWhite,
                                   color::kBlack);
        detail::draw_centered_text(renderer, static_cast<int16_t>(bar_y + 46),
                                   telemetry_.te_sync_enabled ? "TE SYNC: ON" : "TE SYNC: OFF", 1u, color::kMuted,
                                   color::kBlack);

        detail::draw_page_dots(renderer, 3u, 4u);
    }

private:
    MagieUiTelemetry telemetry_{};
};

} // namespace ui
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_UI_MAGIE_SCREENS_HPP
