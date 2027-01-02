// =============================================================================
// apps/magie/media/magie_asset_player.hpp
//
// Pendant Image / Multi-Frame GIF Asset Engine for Magie S31 V2
//
// Provides:
//   - Bounds-checked RLE565 frame decoder: each packet is 3 bytes
//     [run_len: 1..255, pixel_lo, pixel_hi] -> run_len RGB565 pixels.
//   - Multi-frame animation timing (per-frame delay_ms, looping).
//   - Dual-mode asset playlist manager (IMG vs GIF) with up to 8 static slots,
//     next/prev cycling, and mode toggling.
// Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_MEDIA_MAGIE_ASSET_PLAYER_HPP
#define AURORA_MAGIE_MEDIA_MAGIE_ASSET_PLAYER_HPP

#include <stddef.h>
#include <stdint.h>

namespace auroraos {
namespace magie {
namespace media {

enum class MagieAssetKind : uint8_t {
    kImage = 0,
    kGif = 1,
};

struct MagieFrameDesc {
    uint16_t width = 0u;
    uint16_t height = 0u;
    uint16_t delay_ms = 100u;
    bool rle_encoded = true;
    const uint8_t* data = nullptr;
    size_t data_len = 0u;
};

struct MagieAssetDesc {
    const char* name = "";
    MagieAssetKind kind = MagieAssetKind::kImage;
    const MagieFrameDesc* frames = nullptr;
    uint8_t frame_count = 0u;
};

// Decode RLE565 byte stream into RGB565 pixel buffer.
// Format: repeated 3-byte tuples [count (1..255), rgb565_lo, rgb565_hi].
// Returns decoded pixel count, or 0 on malformed/truncated/overflow input.
inline size_t decode_rle565(const uint8_t* src, size_t src_len, uint16_t* dst, size_t dst_capacity) noexcept {
    if (!src || !dst || src_len == 0u || (src_len % 3u) != 0u) {
        return 0u;
    }

    size_t out_idx = 0u;
    for (size_t i = 0u; i < src_len; i += 3u) {
        const uint8_t count = src[i];
        if (count == 0u || out_idx + count > dst_capacity) {
            return 0u;
        }
        const uint16_t px = static_cast<uint16_t>(src[i + 1u] | (static_cast<uint16_t>(src[i + 2u]) << 8));
        for (uint8_t k = 0u; k < count; ++k) {
            dst[out_idx++] = px;
        }
    }
    return out_idx;
}

class MagieAssetManager {
public:
    static constexpr size_t kMaxAssets = 8u;

    void reset() noexcept {
        asset_count_ = 0u;
        mode_ = MagieAssetKind::kImage;
        active_slot_ = 0u;
        frame_index_ = 0u;
        frame_elapsed_ms_ = 0u;
    }

    bool register_asset(const MagieAssetDesc& desc) noexcept {
        if (asset_count_ >= kMaxAssets || !desc.frames || desc.frame_count == 0u) {
            return false;
        }
        assets_[asset_count_++] = desc;
        if (asset_count_ == 1u) {
            mode_ = desc.kind;
            active_slot_ = 0u;
            frame_index_ = 0u;
            frame_elapsed_ms_ = 0u;
        }
        return true;
    }

    size_t asset_count() const noexcept {
        return asset_count_;
    }

    MagieAssetKind mode() const noexcept {
        return mode_;
    }

    bool set_mode(MagieAssetKind kind) noexcept {
        mode_ = kind;
        frame_index_ = 0u;
        frame_elapsed_ms_ = 0u;
        for (size_t i = 0u; i < asset_count_; ++i) {
            if (assets_[i].kind == mode_) {
                active_slot_ = i;
                return true;
            }
        }
        return false;
    }

    bool toggle_mode() noexcept {
        return set_mode(mode_ == MagieAssetKind::kImage ? MagieAssetKind::kGif : MagieAssetKind::kImage);
    }

    bool next_asset() noexcept {
        if (asset_count_ == 0u) {
            return false;
        }
        for (size_t step = 1u; step <= asset_count_; ++step) {
            const size_t cand = (active_slot_ + step) % asset_count_;
            if (assets_[cand].kind == mode_) {
                active_slot_ = cand;
                frame_index_ = 0u;
                frame_elapsed_ms_ = 0u;
                return true;
            }
        }
        return false;
    }

    bool prev_asset() noexcept {
        if (asset_count_ == 0u) {
            return false;
        }
        for (size_t step = 1u; step <= asset_count_; ++step) {
            const size_t cand = (active_slot_ + asset_count_ - step) % asset_count_;
            if (assets_[cand].kind == mode_) {
                active_slot_ = cand;
                frame_index_ = 0u;
                frame_elapsed_ms_ = 0u;
                return true;
            }
        }
        return false;
    }

    const MagieAssetDesc* current_asset() const noexcept {
        if (asset_count_ == 0u || active_slot_ >= asset_count_) {
            return nullptr;
        }
        if (assets_[active_slot_].kind != mode_) {
            return nullptr;
        }
        return &assets_[active_slot_];
    }

    const MagieFrameDesc* current_frame() const noexcept {
        const MagieAssetDesc* asset = current_asset();
        if (!asset || frame_index_ >= asset->frame_count) {
            return nullptr;
        }
        return &asset->frames[frame_index_];
    }

    uint8_t current_frame_index() const noexcept {
        return frame_index_;
    }

    // Advance animation timer; returns true if the active frame changed.
    bool advance_time(uint32_t delta_ms) noexcept {
        const MagieAssetDesc* asset = current_asset();
        if (!asset || asset->frame_count <= 1u) {
            return false;
        }
        frame_elapsed_ms_ += delta_ms;
        bool changed = false;
        while (true) {
            const uint16_t delay = asset->frames[frame_index_].delay_ms;
            const uint32_t threshold = (delay > 0u) ? delay : 100u;
            if (frame_elapsed_ms_ < threshold) {
                break;
            }
            frame_elapsed_ms_ -= threshold;
            frame_index_ = static_cast<uint8_t>((frame_index_ + 1u) % asset->frame_count);
            changed = true;
        }
        return changed;
    }

private:
    MagieAssetDesc assets_[kMaxAssets]{};
    size_t asset_count_ = 0u;
    MagieAssetKind mode_ = MagieAssetKind::kImage;
    size_t active_slot_ = 0u;
    uint8_t frame_index_ = 0u;
    uint32_t frame_elapsed_ms_ = 0u;
};

} // namespace media
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_MEDIA_MAGIE_ASSET_PLAYER_HPP
