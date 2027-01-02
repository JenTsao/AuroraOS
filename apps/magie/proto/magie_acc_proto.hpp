// =============================================================================
// apps/magie/proto/magie_acc_proto.hpp
//
// Magie H2 Magnetic Accessory Protocol (`acc_proto` v1, UART1 115200 8N1)
//
// Wire-compatible with No-Chicken/Magie esp32/components/acc_proto/PROTOCOL.md:
//   - Inner frame (6..64 bytes, all multi-byte integers little-endian):
//       [0]       ver   = 0x01
//       [1]       type  = message type (HELLO=0x01, WELCOME=0x02, BYE=0x03,
//                                       INPUT_GAMEPAD=0x10, ...)
//       [2]       seq   = rolling sequence number
//       [3]       len   = payload length (0..58)
//       [4..4+n)  payload
//       [4+n..+2) crc16 (CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF)
//   - UART wire framing: COBS(inner_frame) + 0x00 (max 66 bytes on wire).
//   - Zero dynamic allocation.
// =============================================================================

#ifndef AURORA_MAGIE_PROTO_MAGIE_ACC_PROTO_HPP
#define AURORA_MAGIE_PROTO_MAGIE_ACC_PROTO_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace auroraos {
namespace magie {
namespace proto {

constexpr uint8_t kAccProtoVersion = 0x01u;
constexpr size_t kAccMaxPayload = 58u;
constexpr size_t kAccMinFrameLen = 6u;
constexpr size_t kAccMaxFrameLen = 64u;
constexpr size_t kAccMaxWireLen = 66u; // COBS(64) = 65 + trailing 0x00

enum class AccMsgType : uint8_t {
    kNop = 0x00,
    kHello = 0x01,
    kWelcome = 0x02,
    kBye = 0x03,
    kInputGamepad = 0x10,
    kInputText = 0x11,
    kTextEdit = 0x12,
    kHostState = 0x20,
    kTextAck = 0x21,
    kTextPrompt = 0x22,
    kTextFocus = 0x23,
    kTextSet = 0x24,
};

// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection, xorout 0x0000).
// Official test vector: crc16_ccitt_false("123456789", 9) == 0x29B1.
inline uint16_t crc16_ccitt_false(const uint8_t* data, size_t len) noexcept {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(static_cast<uint16_t>(data[i]) << 8);
        for (int b = 0; b < 8; ++b) {
            if ((crc & 0x8000u) != 0u) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021u);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

// COBS encode: returns encoded byte count (without trailing 0x00), or 0 on error.
inline size_t cobs_encode(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap) noexcept {
    if (!src || !dst || src_len == 0u || dst_cap < src_len + 1u) {
        return 0u;
    }
    size_t code_idx = 0u;
    size_t write_idx = 1u;
    uint8_t code = 1u;

    for (size_t i = 0; i < src_len; ++i) {
        if (src[i] == 0u) {
            dst[code_idx] = code;
            code_idx = write_idx++;
            if (write_idx > dst_cap) {
                return 0u;
            }
            code = 1u;
        } else {
            if (write_idx >= dst_cap) {
                return 0u;
            }
            dst[write_idx++] = src[i];
            ++code;
            if (code == 0xFFu) {
                dst[code_idx] = code;
                code_idx = write_idx++;
                if (write_idx > dst_cap && i + 1u < src_len) {
                    return 0u;
                }
                code = 1u;
            }
        }
    }
    dst[code_idx] = code;
    return write_idx;
}

// COBS decode: src excludes trailing 0x00 delimiter; returns decoded bytes or 0 on error.
inline size_t cobs_decode(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap) noexcept {
    if (!src || !dst || src_len == 0u) {
        return 0u;
    }
    size_t read_idx = 0u;
    size_t write_idx = 0u;

    while (read_idx < src_len) {
        const uint8_t code = src[read_idx++];
        if (code == 0u) {
            return 0u;
        }
        const size_t copy_len = static_cast<size_t>(code - 1u);
        if (read_idx + copy_len > src_len || write_idx + copy_len > dst_cap) {
            return 0u;
        }
        for (size_t i = 0; i < copy_len; ++i) {
            const uint8_t b = src[read_idx++];
            if (b == 0u) {
                return 0u;
            }
            dst[write_idx++] = b;
        }
        if (code < 0xFFu && read_idx < src_len) {
            if (write_idx >= dst_cap) {
                return 0u;
            }
            dst[write_idx++] = 0u;
        }
    }
    return write_idx;
}

struct AccFrame {
    uint8_t ver = kAccProtoVersion;
    uint8_t type = 0u;
    uint8_t seq = 0u;
    uint8_t len = 0u;
    uint8_t payload[kAccMaxPayload]{};

    size_t encode_inner(uint8_t* out, size_t cap) const noexcept {
        if (!out || len > kAccMaxPayload || cap < static_cast<size_t>(len) + 6u) {
            return 0u;
        }
        out[0] = ver;
        out[1] = type;
        out[2] = seq;
        out[3] = len;
        if (len > 0u) {
            memcpy(&out[4], payload, len);
        }
        const uint16_t crc = crc16_ccitt_false(out, static_cast<size_t>(len) + 4u);
        out[4u + len] = static_cast<uint8_t>(crc & 0xFFu);
        out[5u + len] = static_cast<uint8_t>(crc >> 8);
        return static_cast<size_t>(len) + 6u;
    }

    size_t encode_wire(uint8_t* out, size_t cap) const noexcept {
        uint8_t inner[kAccMaxFrameLen];
        const size_t inner_len = encode_inner(inner, sizeof(inner));
        if (inner_len == 0u || cap < 2u) {
            return 0u;
        }
        const size_t cobs_len = cobs_encode(inner, inner_len, out, cap - 1u);
        if (cobs_len == 0u) {
            return 0u;
        }
        out[cobs_len] = 0x00u;
        return cobs_len + 1u;
    }

    static bool decode_inner(const uint8_t* raw, size_t raw_len, AccFrame& out) noexcept {
        if (!raw || raw_len < kAccMinFrameLen || raw_len > kAccMaxFrameLen) {
            return false;
        }
        const uint8_t ver = raw[0];
        const uint8_t plen = raw[3];
        if (ver != kAccProtoVersion || plen > kAccMaxPayload || (static_cast<size_t>(plen) + 6u) != raw_len) {
            return false;
        }
        const uint16_t expected_crc = crc16_ccitt_false(raw, static_cast<size_t>(plen) + 4u);
        const uint16_t got_crc =
            static_cast<uint16_t>(raw[4u + plen] | (static_cast<uint16_t>(raw[5u + plen]) << 8));
        if (expected_crc != got_crc) {
            return false;
        }

        out.ver = ver;
        out.type = raw[1];
        out.seq = raw[2];
        out.len = plen;
        if (plen > 0u) {
            memcpy(out.payload, &raw[4], plen);
        }
        return true;
    }
};

// Streaming UART COBS receiver (drops frames > 66 wire bytes until next 0x00).
class AccUartReceiver {
public:
    void reset() noexcept {
        pos_ = 0u;
        dropping_ = false;
        dropped_frames_ = 0u;
    }

    bool feed_byte(uint8_t byte, AccFrame& out) noexcept {
        if (byte == 0x00u) {
            if (dropping_) {
                dropping_ = false;
                pos_ = 0u;
                return false;
            }
            if (pos_ == 0u) {
                return false; // Legal empty delimiter flush
            }
            uint8_t inner[kAccMaxFrameLen];
            const size_t decoded = cobs_decode(buf_, pos_, inner, sizeof(inner));
            pos_ = 0u;
            if (decoded == 0u || !AccFrame::decode_inner(inner, decoded, out)) {
                ++dropped_frames_;
                return false;
            }
            return true;
        }

        if (dropping_) {
            return false;
        }
        if (pos_ >= kAccMaxWireLen - 1u) {
            dropping_ = true;
            pos_ = 0u;
            ++dropped_frames_;
            return false;
        }
        buf_[pos_++] = byte;
        return false;
    }

    uint32_t dropped_frames() const noexcept {
        return dropped_frames_;
    }

private:
    uint8_t buf_[kAccMaxWireLen]{};
    size_t pos_ = 0u;
    bool dropping_ = false;
    uint32_t dropped_frames_ = 0u;
};

struct AccDeviceInfo {
    uint16_t caps = 0u;
    uint16_t pid = 0u;
    uint16_t fw_version = 0u;
    uint32_t buttons_present = 0u;
    char name[24]{};
};

struct AccGamepadState {
    uint32_t buttons = 0u;
    int8_t lx = 0;
    int8_t ly = 0;
    int8_t rx = 0;
    int8_t ry = 0;
    uint8_t lt = 0u;
    uint8_t rt = 0u;
};

class AccHostSession {
public:
    void reset() noexcept {
        rx_.reset();
        connected_ = false;
        session_id_ = 0u;
        tx_seq_ = 0u;
        device_ = AccDeviceInfo{};
        gamepad_ = AccGamepadState{};
    }

    bool connected() const noexcept {
        return connected_;
    }

    uint16_t session_id() const noexcept {
        return session_id_;
    }

    const AccDeviceInfo& device_info() const noexcept {
        return device_;
    }

    const AccGamepadState& gamepad() const noexcept {
        return gamepad_;
    }

    uint32_t dropped_frames() const noexcept {
        return rx_.dropped_frames();
    }

    // Feed one wire byte; if a response (e.g. WELCOME) must be transmitted back,
    // writes COBS+0x00 bytes into tx_out and sets *tx_len.
    bool feed_wire_byte(uint8_t byte, uint8_t* tx_out, size_t tx_cap, size_t* tx_len) noexcept {
        if (tx_len) {
            *tx_len = 0u;
        }
        AccFrame frame{};
        if (!rx_.feed_byte(byte, frame)) {
            return false;
        }
        return handle_frame(frame, tx_out, tx_cap, tx_len);
    }

    bool handle_frame(const AccFrame& f, uint8_t* tx_out, size_t tx_cap, size_t* tx_len) noexcept {
        if (tx_len) {
            *tx_len = 0u;
        }
        switch (static_cast<AccMsgType>(f.type)) {
        case AccMsgType::kHello:
            return handle_hello(f, tx_out, tx_cap, tx_len);
        case AccMsgType::kInputGamepad:
            return handle_gamepad(f);
        case AccMsgType::kBye:
            connected_ = false;
            gamepad_ = AccGamepadState{};
            return true;
        case AccMsgType::kNop:
            return true;
        default:
            return false;
        }
    }

private:
    static uint16_t rd_u16_le(const uint8_t* p) noexcept {
        return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
    }

    static uint32_t rd_u32_le(const uint8_t* p) noexcept {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }

    // HELLO payload layout (PROTOCOL.md official test vector):
    //   [0..1]   flags/reserved or minor + caps
    //   [0..1]   u16 (big/little per vector: 00 01 00 00 01 00 00 01 0F F3 00 00 00 00 07 "DIY Pad")
    //   Minimum 15 bytes: [14]=name_len followed by name bytes.
    bool handle_hello(const AccFrame& f, uint8_t* tx_out, size_t tx_cap, size_t* tx_len) noexcept {
        if (f.len < 15u) {
            return false;
        }
        device_.caps = rd_u16_le(&f.payload[0]);
        device_.pid = rd_u16_le(&f.payload[4]);
        device_.fw_version = rd_u16_le(&f.payload[6]);
        device_.buttons_present = rd_u32_le(&f.payload[8]);

        const uint8_t name_len = f.payload[14];
        if (15u + static_cast<size_t>(name_len) > f.len) {
            return false;
        }
        const size_t copy_n = (name_len < sizeof(device_.name) - 1u) ? name_len : (sizeof(device_.name) - 1u);
        memcpy(device_.name, &f.payload[15], copy_n);
        device_.name[copy_n] = '\0';

        ++session_id_;
        if (session_id_ == 0u) {
            session_id_ = 1u;
        }
        connected_ = true;

        // Build WELCOME (type=0x02, payload=[status=0, minor=0, session_id_le16])
        AccFrame welcome{};
        welcome.ver = kAccProtoVersion;
        welcome.type = static_cast<uint8_t>(AccMsgType::kWelcome);
        welcome.seq = tx_seq_++;
        welcome.len = 4u;
        welcome.payload[0] = 0x00u; // status OK
        welcome.payload[1] = 0x00u; // minor 0
        welcome.payload[2] = static_cast<uint8_t>(session_id_ & 0xFFu);
        welcome.payload[3] = static_cast<uint8_t>(session_id_ >> 8);

        if (tx_out && tx_len) {
            *tx_len = welcome.encode_wire(tx_out, tx_cap);
        }
        return true;
    }

    bool handle_gamepad(const AccFrame& f) noexcept {
        if (f.len < 10u) {
            return false;
        }
        gamepad_.buttons = rd_u32_le(&f.payload[0]);
        gamepad_.lx = static_cast<int8_t>(f.payload[4]);
        gamepad_.ly = static_cast<int8_t>(f.payload[5]);
        gamepad_.rx = static_cast<int8_t>(f.payload[6]);
        gamepad_.ry = static_cast<int8_t>(f.payload[7]);
        gamepad_.lt = f.payload[8];
        gamepad_.rt = f.payload[9];
        return true;
    }

    AccUartReceiver rx_{};
    bool connected_ = false;
    uint16_t session_id_ = 0u;
    uint8_t tx_seq_ = 0u;
    AccDeviceInfo device_{};
    AccGamepadState gamepad_{};
};

} // namespace proto
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_PROTO_MAGIE_ACC_PROTO_HPP
