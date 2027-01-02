// =============================================================================
// apps/magie/ui/round_layout.hpp
//
// Pure constexpr geometry helpers for circular AMOLED displays (Magie S31 V2:
// 466x466 round CO5300 panel).
//
// - Inscribed safe square: side = floor(D / sqrt(2)) rounded down to even
//   (for 466x466: side = 328, bounds [69..396] x [69..396]).
// - Row chord half-width: exact integer sqrt(R^2 - (y - R)^2) for circular
//   list/header placement.
// - Circular touch hit-testing with optional inner margin.
// =============================================================================

#ifndef AURORA_MAGIE_UI_ROUND_LAYOUT_HPP
#define AURORA_MAGIE_UI_ROUND_LAYOUT_HPP

#include <stdint.h>

namespace auroraos {
namespace magie {
namespace ui {

constexpr uint32_t isqrt_u32(uint32_t n) noexcept {
    uint32_t x = n;
    uint32_t y = (x + 1u) >> 1;
    while (y < x) {
        x = y;
        y = (x + n / x) >> 1;
    }
    return x;
}

template <uint16_t Width = 466, uint16_t Height = 466> struct RoundLayout {
    static constexpr uint16_t kWidth = Width;
    static constexpr uint16_t kHeight = Height;
    static constexpr int16_t kCenterX = static_cast<int16_t>(Width / 2u);
    static constexpr int16_t kCenterY = static_cast<int16_t>(Height / 2u);
    static constexpr uint16_t kDiameter = (Width < Height) ? Width : Height;
    static constexpr uint16_t kRadius = static_cast<uint16_t>(kDiameter / 2u);

    // Inscribed square side: floor(D / sqrt(2)) rounded down to even so
    // coordinates stay 2-pixel aligned for CO5300 partial updates.
    // D^2 / 2 => isqrt(D * D / 2); for D=466: isqrt(108578) = 329 -> even 328.
    static constexpr uint16_t kSafeSquareSide =
        static_cast<uint16_t>(isqrt_u32((static_cast<uint32_t>(kDiameter) * kDiameter) / 2u) & ~1u);
    static constexpr int16_t kSafeLeft = static_cast<int16_t>(kCenterX - static_cast<int16_t>(kSafeSquareSide / 2u));
    static constexpr int16_t kSafeTop = static_cast<int16_t>(kCenterY - static_cast<int16_t>(kSafeSquareSide / 2u));
    static constexpr int16_t kSafeRight = static_cast<int16_t>(kSafeLeft + static_cast<int16_t>(kSafeSquareSide) - 1);
    static constexpr int16_t kSafeBottom = static_cast<int16_t>(kSafeTop + static_cast<int16_t>(kSafeSquareSide) - 1);

    // Horizontal half-width inside the circle at screen row y (0 if outside).
    static constexpr uint16_t chord_half_width(int16_t y, uint16_t margin = 0) noexcept {
        if (margin >= kRadius) {
            return 0;
        }
        const int32_t r = static_cast<int32_t>(kRadius - margin);
        const int32_t dy = static_cast<int32_t>(y) - static_cast<int32_t>(kCenterY);
        const int32_t dy2 = dy * dy;
        const int32_t r2 = r * r;
        if (dy2 >= r2) {
            return 0;
        }
        return static_cast<uint16_t>(isqrt_u32(static_cast<uint32_t>(r2 - dy2)));
    }

    // Returns true if (x, y) lies inside the usable circle (radius - margin).
    static constexpr bool point_in_circle(int16_t x, int16_t y, uint16_t margin = 0) noexcept {
        if (margin >= kRadius) {
            return false;
        }
        const int32_t r = static_cast<int32_t>(kRadius - margin);
        const int32_t dx = static_cast<int32_t>(x) - static_cast<int32_t>(kCenterX);
        const int32_t dy = static_cast<int32_t>(y) - static_cast<int32_t>(kCenterY);
        return (dx * dx + dy * dy) <= (r * r);
    }
};

} // namespace ui
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_UI_ROUND_LAYOUT_HPP
