// =============================================================================
// apps/magie/security/magie_secure_storage.hpp
//
// Fail-Closed ESP32-S31 eFuse / OTP Secure Storage HAL for Magie S31 V2
//
// Implements auroraos::hal::ISecureStorageHal. Reads a 40-byte factory record:
//   [0..3]   magic   = 0x534F4654 ("SOFT", little-endian)
//   [4..7]   version = uint32_t monotonic key version (> 0)
//   [8..39]  key     = 32-byte per-device SoftBus HMAC-SHA256 key
//
// Fail-closed guarantees:
//   - Returns false if eFuse/OTP backing pointer is null, magic does not match,
//     version == 0, or the 32-byte key is all-0x00 or all-0xFF.
//   - Never falls back to a default, zero, or shared key.
// =============================================================================

#ifndef AURORA_MAGIE_SECURITY_MAGIE_SECURE_STORAGE_HPP
#define AURORA_MAGIE_SECURITY_MAGIE_SECURE_STORAGE_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../../hal/secure_storage_hal.hpp"

namespace auroraos {
namespace magie {
namespace security {

struct EfuseSoftBusKeyRecord {
    uint32_t magic;
    uint32_t version;
    uint8_t key[32];
};

static_assert(sizeof(EfuseSoftBusKeyRecord) == 40u, "EfuseSoftBusKeyRecord must be 40 bytes");

class Esp32S31EfuseSecureStorage final : public auroraos::hal::ISecureStorageHal {
public:
    static constexpr uint32_t kSoftBusKeyMagic = 0x534F4654UL; // "SOFT"

    explicit Esp32S31EfuseSecureStorage(const volatile uint8_t* efuse_block = nullptr) noexcept
        : efuse_block_(efuse_block) {}

    void set_backing_block(const volatile uint8_t* efuse_block) noexcept {
        efuse_block_ = efuse_block;
    }

    bool is_provisioned() override {
        uint8_t tmp[32];
        uint32_t ver = 0u;
        const bool ok = read_softbus_key(tmp, &ver);
        volatile uint8_t* p = tmp;
        for (size_t i = 0; i < sizeof(tmp); ++i) {
            p[i] = 0u;
        }
        return ok;
    }

    bool read_softbus_key(uint8_t key[32], uint32_t* version) override {
        if (!efuse_block_ || !key) {
            return false;
        }

        uint8_t raw[sizeof(EfuseSoftBusKeyRecord)];
        for (size_t i = 0; i < sizeof(raw); ++i) {
            raw[i] = efuse_block_[i];
        }

        const uint32_t magic = rd_u32_le(&raw[0]);
        const uint32_t ver = rd_u32_le(&raw[4]);
        if (magic != kSoftBusKeyMagic || ver == 0u || ver == 0xFFFFFFFFu) {
            wipe(raw, sizeof(raw));
            return false;
        }

        bool all_zero = true;
        bool all_ff = true;
        for (size_t i = 0; i < 32u; ++i) {
            if (raw[8u + i] != 0x00u) {
                all_zero = false;
            }
            if (raw[8u + i] != 0xFFu) {
                all_ff = false;
            }
        }
        if (all_zero || all_ff) {
            wipe(raw, sizeof(raw));
            return false;
        }

        memcpy(key, &raw[8], 32u);
        if (version) {
            *version = ver;
        }
        wipe(raw, sizeof(raw));
        return true;
    }

private:
    static uint32_t rd_u32_le(const uint8_t* p) noexcept {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }

    static void wipe(uint8_t* buf, size_t len) noexcept {
        volatile uint8_t* p = buf;
        for (size_t i = 0; i < len; ++i) {
            p[i] = 0u;
        }
    }

    const volatile uint8_t* efuse_block_ = nullptr;
};

} // namespace security
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_SECURITY_MAGIE_SECURE_STORAGE_HPP
