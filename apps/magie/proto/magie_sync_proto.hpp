// =============================================================================
// apps/magie/proto/magie_sync_proto.hpp
//
// Transport-Agnostic Sync Service for Magie S31 V2 (USB-Serial/EEDB or BLE)
//
// Supports:
//   - UTC wall-clock synchronization -> writes validated time into PCF8563 RTC
//   - Chunked RLE565 image/GIF asset upload into a bounded static staging
//     buffer with CRC-16/CCITT-FALSE integrity check -> MagieAssetManager
// Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_PROTO_MAGIE_SYNC_PROTO_HPP
#define AURORA_MAGIE_PROTO_MAGIE_SYNC_PROTO_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../../drivers/rtc/pcf8563_driver.hpp"
#include "../media/magie_asset_player.hpp"
#include "magie_acc_proto.hpp"

namespace auroraos {
namespace magie {
namespace proto {

class MagieSyncService {
public:
    static constexpr size_t kMaxAssetStagingBytes = 4096u;

    void bind(rtc::Pcf8563Driver* rtc, media::MagieAssetManager* assets) noexcept {
        rtc_ = rtc;
        assets_ = assets;
        uploading_ = false;
        expected_len_ = 0u;
        received_len_ = 0u;
    }

    rtc::RtcError sync_time_utc(const rtc::BrokenDownTime& utc) noexcept {
        if (!rtc_) {
            return rtc::RtcError::kNotInitialized;
        }
        return rtc_->set_time(utc);
    }

    bool begin_asset_upload(const char* name,
                            media::MagieAssetKind kind,
                            uint16_t width,
                            uint16_t height,
                            size_t total_len,
                            uint16_t expected_crc16) noexcept {
        if (!name || total_len == 0u || total_len > kMaxAssetStagingBytes || (total_len % 3u) != 0u) {
            return false;
        }
        size_t i = 0u;
        while (name[i] != '\0' && i + 1u < sizeof(staged_name_)) {
            staged_name_[i] = name[i];
            ++i;
        }
        staged_name_[i] = '\0';

        staged_kind_ = kind;
        staged_w_ = width;
        staged_h_ = height;
        expected_len_ = total_len;
        expected_crc16_ = expected_crc16;
        received_len_ = 0u;
        uploading_ = true;
        return true;
    }

    bool write_asset_chunk(size_t offset, const uint8_t* data, size_t len) noexcept {
        if (!uploading_ || !data || len == 0u || offset != received_len_ || offset + len > expected_len_) {
            return false;
        }
        memcpy(&staging_buf_[offset], data, len);
        received_len_ += len;
        return true;
    }

    bool commit_asset_upload() noexcept {
        if (!uploading_ || !assets_ || received_len_ != expected_len_) {
            uploading_ = false;
            return false;
        }
        uploading_ = false;

        const uint16_t actual_crc = crc16_ccitt_false(staging_buf_, expected_len_);
        if (actual_crc != expected_crc16_) {
            return false;
        }

        staged_frame_.width = staged_w_;
        staged_frame_.height = staged_h_;
        staged_frame_.delay_ms = 100u;
        staged_frame_.rle_encoded = true;
        staged_frame_.data = staging_buf_;
        staged_frame_.data_len = expected_len_;

        media::MagieAssetDesc desc{};
        desc.name = staged_name_;
        desc.kind = staged_kind_;
        desc.frames = &staged_frame_;
        desc.frame_count = 1u;
        return assets_->register_asset(desc);
    }

    size_t staged_bytes() const noexcept {
        return received_len_;
    }

private:
    rtc::Pcf8563Driver* rtc_ = nullptr;
    media::MagieAssetManager* assets_ = nullptr;
    uint8_t staging_buf_[kMaxAssetStagingBytes]{};
    char staged_name_[24]{};
    media::MagieFrameDesc staged_frame_{};
    media::MagieAssetKind staged_kind_ = media::MagieAssetKind::kImage;
    uint16_t staged_w_ = 0u;
    uint16_t staged_h_ = 0u;
    size_t expected_len_ = 0u;
    size_t received_len_ = 0u;
    uint16_t expected_crc16_ = 0u;
    bool uploading_ = false;
};

} // namespace proto
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_PROTO_MAGIE_SYNC_PROTO_HPP
