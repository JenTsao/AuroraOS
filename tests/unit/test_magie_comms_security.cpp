#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "apps/magie/proto/magie_acc_proto.hpp"
#include "apps/magie/proto/magie_sync_proto.hpp"
#include "apps/magie/security/magie_ota_security.hpp"
#include "apps/magie/security/magie_secure_storage.hpp"

namespace {

class MockSyncI2cHal final : public auroraos::hal::II2cHal {
public:
    std::map<std::pair<uint8_t, uint8_t>, uint8_t> regs;
    bool write(uint8_t, const uint8_t*, size_t) override {
        return true;
    }
    bool write_reg(uint8_t dev, uint8_t reg, const uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            regs[{dev, static_cast<uint8_t>(reg + i)}] = data[i];
        }
        return true;
    }
    bool read(uint8_t, uint8_t*, size_t) override {
        return true;
    }
    bool read_reg(uint8_t dev, uint8_t reg, uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            auto it = regs.find({dev, static_cast<uint8_t>(reg + i)});
            if (it == regs.end()) {
                return false;
            }
            data[i] = it->second;
        }
        return true;
    }
};

TEST(MagieCommsSecurityTest, OfficialAccProtoV1VectorsAndHandshake) {
    using namespace auroraos::magie::proto;

    // 1. Official CRC-16/CCITT-FALSE vector: crc16("123456789") == 0x29B1
    const uint8_t check_str[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    EXPECT_EQ(crc16_ccitt_false(check_str, sizeof(check_str)), 0x29B1u);

    // 2. Official INPUT_GAMEPAD inner & COBS wire vectors (seq=5, A+RIGHT, LX=127)
    AccFrame gp{};
    gp.ver = 0x01;
    gp.type = static_cast<uint8_t>(AccMsgType::kInputGamepad);
    gp.seq = 5;
    gp.len = 10;
    const uint8_t gp_payload[10] = {0x01, 0x80, 0x00, 0x00, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(gp.payload, gp_payload, sizeof(gp_payload));

    uint8_t inner[64];
    const size_t inner_len = gp.encode_inner(inner, sizeof(inner));
    const std::vector<uint8_t> kExpectedGpInner = {
        0x01, 0x10, 0x05, 0x0A, 0x01, 0x80, 0x00, 0x00, 0x7F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4B, 0x98};
    EXPECT_EQ(std::vector<uint8_t>(inner, inner + inner_len), kExpectedGpInner);

    uint8_t wire[66];
    const size_t wire_len = gp.encode_wire(wire, sizeof(wire));
    const std::vector<uint8_t> kExpectedGpWire = {
        0x07, 0x01, 0x10, 0x05, 0x0A, 0x01, 0x80, 0x01, 0x02, 0x7F, 0x01, 0x01, 0x01, 0x01, 0x03, 0x4B, 0x98, 0x00};
    EXPECT_EQ(std::vector<uint8_t>(wire, wire + wire_len), kExpectedGpWire);

    // 3. Official HELLO wire vector -> AccHostSession emits exact official WELCOME wire bytes
    const uint8_t kHelloWire[] = {0x03, 0x01, 0x01, 0x02, 0x16, 0x02, 0x01, 0x01, 0x02, 0x01,
                                  0x01, 0x04, 0x01, 0x0F, 0xF3, 0x01, 0x01, 0x01, 0x0B, 0x07,
                                  0x44, 0x49, 0x59, 0x20, 0x50, 0x61, 0x64, 0x9E, 0x95, 0x00};
    const std::vector<uint8_t> kExpectedWelcomeWire = {
        0x03, 0x01, 0x02, 0x02, 0x04, 0x01, 0x02, 0x01, 0x03, 0x39, 0xAC, 0x00};

    AccHostSession sess;
    sess.reset();
    uint8_t tx[66];
    size_t tx_len = 0;
    bool handled = false;
    for (uint8_t b : kHelloWire) {
        if (sess.feed_wire_byte(b, tx, sizeof(tx), &tx_len)) {
            handled = true;
        }
    }
    ASSERT_TRUE(handled);
    EXPECT_TRUE(sess.connected());
    EXPECT_EQ(sess.session_id(), 1u);
    EXPECT_STREQ(sess.device_info().name, "DIY Pad");
    EXPECT_EQ(std::vector<uint8_t>(tx, tx + tx_len), kExpectedWelcomeWire);

    // 4. Feed official INPUT_GAMEPAD wire bytes and verify decoded state
    handled = false;
    for (uint8_t b : kExpectedGpWire) {
        if (sess.feed_wire_byte(b, tx, sizeof(tx), &tx_len)) {
            handled = true;
        }
    }
    ASSERT_TRUE(handled);
    EXPECT_EQ(sess.gamepad().buttons, 0x00008001u);
    EXPECT_EQ(sess.gamepad().lx, 127);

    // 5. Corrupt CRC frame is silently dropped and counted
    uint8_t bad_wire[66];
    std::memcpy(bad_wire, wire, wire_len);
    bad_wire[wire_len - 2] ^= 0xFFu;
    handled = false;
    for (size_t i = 0; i < wire_len; ++i) {
        if (sess.feed_wire_byte(bad_wire[i], tx, sizeof(tx), &tx_len)) {
            handled = true;
        }
    }
    EXPECT_FALSE(handled);
    EXPECT_EQ(sess.dropped_frames(), 1u);
}

TEST(MagieCommsSecurityTest, SyncServiceWritesRtcAndChunkedAsset) {
    using namespace auroraos::magie::proto;
    using namespace auroraos::magie::media;

    MockSyncI2cHal i2c;
    constexpr uint8_t kRtcAddr = auroraos::rtc::Pcf8563Driver::kDefaultAddr;
    i2c.regs[{kRtcAddr, 0x00}] = 0x00;

    auroraos::rtc::Pcf8563Driver rtc;
    rtc.configure(&i2c, kRtcAddr);
    ASSERT_EQ(rtc.init(), auroraos::rtc::RtcError::kOk);

    MagieAssetManager assets;
    assets.reset();

    MagieSyncService sync;
    sync.bind(&rtc, &assets);

    // 1. Time sync into PCF8563
    auroraos::rtc::BrokenDownTime utc{};
    utc.year = 2027;
    utc.month = 1;
    utc.day = 2;
    utc.hour = 15;
    utc.minute = 25;
    utc.second = 30;
    ASSERT_EQ(sync.sync_time_utc(utc), auroraos::rtc::RtcError::kOk);

    auroraos::rtc::BrokenDownTime got{};
    ASSERT_EQ(rtc.get_time(got), auroraos::rtc::RtcError::kOk);
    EXPECT_EQ(got.hour, 15u);
    EXPECT_EQ(got.minute, 25u);
    EXPECT_EQ(got.second, 30u);

    // 2. Chunked RLE565 asset upload with CRC-16 check
    const uint8_t payload[6] = {2, 0x00, 0xF8, 2, 0x1F, 0x00};
    const uint16_t crc = crc16_ccitt_false(payload, sizeof(payload));
    ASSERT_TRUE(sync.begin_asset_upload("badge_sync", MagieAssetKind::kImage, 2, 2, sizeof(payload), crc));
    ASSERT_TRUE(sync.write_asset_chunk(0, payload, 3));
    ASSERT_TRUE(sync.write_asset_chunk(3, payload + 3, 3));
    ASSERT_TRUE(sync.commit_asset_upload());
    ASSERT_EQ(assets.asset_count(), 1u);
    EXPECT_STREQ(assets.current_asset()->name, "badge_sync");
}

TEST(MagieCommsSecurityTest, EfuseSecureStorageFailClosedAndValidRecord) {
    using namespace auroraos::magie::security;

    uint8_t key_out[32]{};
    uint32_t ver = 0u;

    // 1. Null backing block -> fail closed
    Esp32S31EfuseSecureStorage storage(nullptr);
    EXPECT_FALSE(storage.is_provisioned());
    EXPECT_FALSE(storage.read_softbus_key(key_out, &ver));

    // 2. Unprogrammed all-0xFF eFuse block -> fail closed
    uint8_t raw[40];
    std::memset(raw, 0xFF, sizeof(raw));
    storage.set_backing_block(raw);
    EXPECT_FALSE(storage.is_provisioned());

    // 3. Valid magic + version but all-zero key -> fail closed
    std::memset(raw, 0x00, sizeof(raw));
    raw[0] = 0x54;
    raw[1] = 0x46;
    raw[2] = 0x4F;
    raw[3] = 0x53; // "SOFT" LE (0x534F4654)
    raw[4] = 0x01; // version = 1
    EXPECT_FALSE(storage.is_provisioned());

    // 4. Valid provisioned 32-byte per-device key -> succeeds
    for (size_t i = 0; i < 32u; ++i) {
        raw[8u + i] = static_cast<uint8_t>(0xA0u + i);
    }
    EXPECT_TRUE(storage.is_provisioned());
    ASSERT_TRUE(storage.read_softbus_key(key_out, &ver));
    EXPECT_EQ(ver, 1u);
    EXPECT_EQ(key_out[0], 0xA0u);
    EXPECT_EQ(key_out[31], 0xBFu);
}

TEST(MagieCommsSecurityTest, RealEd25519OtaVerificationAndRollbackGate) {
    using namespace auroraos::magie::security;

    unsigned char seed[32];
    for (size_t i = 0; i < 32u; ++i) {
        seed[i] = static_cast<unsigned char>(i + 1u);
    }
    unsigned char pub[32]{};
    unsigned char priv[64]{};
    ed25519_create_keypair(pub, priv, seed);

    const uint8_t firmware[] = {'A', 'U', 'R', 'O', 'R', 'A', '_', 'M', 'A', 'G', 'I', 'E', '_', 'V', '2'};
    unsigned char sig[64]{};
    ed25519_sign(sig, firmware, sizeof(firmware), pub, priv);

    MagieOtaSecurity ota;
    ota.reset();
    ota.set_min_version(2u);

    // Unconfigured key fails closed
    EXPECT_FALSE(ota.verify_image(2u, firmware, sizeof(firmware), sig));

    // All-zero root key rejected
    uint8_t zero_key[32]{};
    EXPECT_FALSE(ota.set_root_public_key(zero_key));

    // Valid key + valid signature + version >= min_version -> PASS
    ASSERT_TRUE(ota.set_root_public_key(pub));
    EXPECT_TRUE(ota.verify_image(2u, firmware, sizeof(firmware), sig));

    // Anti-rollback rejects older version
    EXPECT_FALSE(ota.verify_image(1u, firmware, sizeof(firmware), sig));

    // Tampered signature fails default ed25519_verify
    unsigned char bad_sig[64];
    std::memcpy(bad_sig, sig, sizeof(sig));
    bad_sig[0] ^= 0x01u;
    EXPECT_FALSE(ota.verify_image(2u, firmware, sizeof(firmware), bad_sig));

    // Verify payload + pubkey pass-through with a payload-binding verifier
    // (catches 1-bit payload tampering when real orlp/ed25519 is linked)
    auto strict_crc_verifier = [](const uint8_t s[64], const uint8_t* msg, size_t len, const uint8_t pk[32]) -> bool {
        const uint16_t crc = auroraos::magie::proto::crc16_ccitt_false(msg, len);
        return s[0] == static_cast<uint8_t>(crc & 0xFFu) && s[1] == static_cast<uint8_t>(crc >> 8) && pk[0] == 1u;
    };
    ota.set_verifier(strict_crc_verifier);
    const uint16_t fw_crc = auroraos::magie::proto::crc16_ccitt_false(firmware, sizeof(firmware));
    uint8_t bound_sig[64]{};
    bound_sig[0] = static_cast<uint8_t>(fw_crc & 0xFFu);
    bound_sig[1] = static_cast<uint8_t>(fw_crc >> 8);
    EXPECT_TRUE(ota.verify_image(2u, firmware, sizeof(firmware), bound_sig));

    uint8_t tampered[sizeof(firmware)];
    std::memcpy(tampered, firmware, sizeof(firmware));
    tampered[0] ^= 0x01u;
    EXPECT_FALSE(ota.verify_image(2u, tampered, sizeof(tampered), bound_sig));

    // Rollback confirmation gate: PENDING_VERIFY -> confirm -> VALID
    ota.begin_pending_verify(5000u);
    EXPECT_EQ(ota.rollback_state(), MagieOtaRollbackState::kPendingVerify);
    ota.on_tick(2000u);
    ASSERT_TRUE(ota.confirm_app_valid());
    EXPECT_EQ(ota.rollback_state(), MagieOtaRollbackState::kValid);

    // Unconfirmed boot past budget -> ROLLBACK_REQUIRED (confirm then rejected)
    ota.begin_pending_verify(5000u);
    ota.on_tick(5000u);
    EXPECT_EQ(ota.rollback_state(), MagieOtaRollbackState::kRollbackRequired);
    EXPECT_FALSE(ota.confirm_app_valid());
}

} // namespace
