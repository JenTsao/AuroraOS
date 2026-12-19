/**
 * @file llm_transport.hpp
 * @brief Pluggable transport interface, HTTP/1.1 wire codec, and UART/BLE framed proxy
 *
 * Keeps HTTP framing and companion-proxy framing completely freestanding and
 * decoupled from lwIP / POSIX sockets so both MCU targets (e.g. MiBand 8 via
 * UART/BLE) and host tests compile with zero socket dependencies.
 */
#ifndef AURORA_FEBRUARY_LLM_TRANSPORT_HPP
#define AURORA_FEBRUARY_LLM_TRANSPORT_HPP

#include "llm_types.hpp"
#include "string_util.hpp"
#include <stddef.h>
#include <stdint.h>

namespace aurora {
namespace february {

/**
 * Transport vtable for exchanging a JSON Chat Completions payload.
 * Mirrors SoftBusTransportOps (function pointers, zero vtable/heap).
 */
struct LlmTransportOps {
    LlmError (*exchange)(const LlmEndpointConfig& cfg,
                         const char* req_body, unsigned req_len,
                         char* resp_body, unsigned resp_cap,
                         unsigned* out_resp_len,
                         int* out_http_status,
                         void* user) = nullptr;
    void* user = nullptr;
};

// ── HTTP/1.1 Wire Framing (CRLF-injection safe, chunked decode supported) ──

namespace detail {

inline bool has_crlf(const char* s) noexcept {
    if (!s) return false;
    for (size_t i = 0; s[i]; ++i) {
        if (s[i] == '\r' || s[i] == '\n') return true;
    }
    return false;
}

inline bool http_append(char* out, unsigned cap, unsigned& pos, const char* s) noexcept {
    if (!s) return true;
    for (unsigned i = 0; s[i]; ++i) {
        if (pos + 1u >= cap) return false;
        out[pos++] = s[i];
    }
    out[pos] = '\0';
    return true;
}

inline bool http_append_uint(char* out, unsigned cap, unsigned& pos, uint32_t v) noexcept {
    char tmp[12];
    unsigned n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        }
    }
    for (unsigned i = n; i > 0; --i) {
        if (pos + 1u >= cap) return false;
        out[pos++] = tmp[i - 1];
    }
    out[pos] = '\0';
    return true;
}

inline bool header_line_starts_ci(const char* line, unsigned len, const char* prefix) noexcept {
    unsigned i = 0;
    while (prefix[i]) {
        if (i >= len || tolower_ascii(line[i]) != tolower_ascii(prefix[i])) {
            return false;
        }
        ++i;
    }
    return true;
}

inline bool header_value_contains_ci(const char* val, unsigned len, const char* needle) noexcept {
    unsigned nlen = 0;
    while (needle[nlen]) ++nlen;
    if (nlen == 0 || nlen > len) return false;
    for (unsigned i = 0; i + nlen <= len; ++i) {
        bool ok = true;
        for (unsigned j = 0; j < nlen; ++j) {
            if (tolower_ascii(val[i + j]) != tolower_ascii(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

inline int http_hex_val(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/** Simple IEEE CRC-32 (zero table, tiny Flash footprint for framed stream proxy). */
inline uint32_t stream_crc32(const uint8_t* data, unsigned len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned i = 0; i < len; ++i) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-(static_cast<int32_t>(crc & 1u)));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

}  // namespace detail

/**
 * Build an HTTP/1.1 POST request into out[].
 * Rejects CR/LF in host/path/api_key to prevent HTTP header injection.
 */
inline LlmError llm_build_http_request(const LlmEndpointConfig& cfg,
                                       const char* body, unsigned body_len,
                                       char* out, unsigned out_cap,
                                       unsigned* out_len) noexcept {
    if (!body || !out || out_cap == 0 || !out_len) {
        return LlmError::InvalidArg;
    }
    if (!cfg.host[0] || !cfg.path[0] || cfg.path[0] != '/' || cfg.port == 0) {
        return LlmError::NotConfigured;
    }
    if (detail::has_crlf(cfg.host) || detail::has_crlf(cfg.path) || detail::has_crlf(cfg.api_key)) {
        return LlmError::InvalidArg;
    }

    unsigned pos = 0;
    if (!detail::http_append(out, out_cap, pos, "POST ") ||
        !detail::http_append(out, out_cap, pos, cfg.path) ||
        !detail::http_append(out, out_cap, pos, " HTTP/1.1\r\nHost: ") ||
        !detail::http_append(out, out_cap, pos, cfg.host) ||
        !detail::http_append(out, out_cap, pos, ":") ||
        !detail::http_append_uint(out, out_cap, pos, cfg.port) ||
        !detail::http_append(out, out_cap, pos,
                             "\r\nContent-Type: application/json\r\nAccept: application/json\r\n")) {
        return LlmError::BufferOverflow;
    }
    if (cfg.has_api_key()) {
        if (!detail::http_append(out, out_cap, pos, "Authorization: Bearer ") ||
            !detail::http_append(out, out_cap, pos, cfg.api_key) ||
            !detail::http_append(out, out_cap, pos, "\r\n")) {
            return LlmError::BufferOverflow;
        }
    }
    if (!detail::http_append(out, out_cap, pos, "Content-Length: ") ||
        !detail::http_append_uint(out, out_cap, pos, body_len) ||
        !detail::http_append(out, out_cap, pos, "\r\nConnection: close\r\n\r\n")) {
        return LlmError::BufferOverflow;
    }
    if (pos + body_len >= out_cap) {
        return LlmError::BufferOverflow;
    }
    for (unsigned i = 0; i < body_len; ++i) {
        out[pos++] = body[i];
    }
    out[pos] = '\0';
    *out_len = pos;
    return LlmError::Ok;
}

/**
 * Decode an HTTP/1.1 response (supports Content-Length, EOF, and chunked TE).
 */
inline LlmError llm_parse_http_response(const char* raw, unsigned raw_len,
                                        int* out_status,
                                        char* body_out, unsigned body_cap,
                                        unsigned* out_body_len) noexcept {
    if (!raw || raw_len < 12 || !out_status || !body_out || body_cap == 0 || !out_body_len) {
        return LlmError::InvalidArg;
    }
    *out_status = 0;
    *out_body_len = 0;
    body_out[0] = '\0';

    // 1. Locate header/body separator ("\r\n\r\n")
    unsigned header_end = 0;
    bool found_sep = false;
    for (unsigned i = 0; i + 3 < raw_len; ++i) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            header_end = i;
            found_sep = true;
            break;
        }
    }
    if (!found_sep) {
        return LlmError::ParseError;
    }

    // 2. Parse status line: "HTTP/1.x NNN ..."
    if (!(raw[0] == 'H' && raw[1] == 'T' && raw[2] == 'T' && raw[3] == 'P' && raw[4] == '/')) {
        return LlmError::ParseError;
    }
    unsigned sp = 0;
    while (sp < header_end && raw[sp] != ' ') ++sp;
    while (sp < header_end && raw[sp] == ' ') ++sp;
    if (sp + 3 > header_end ||
        raw[sp] < '0' || raw[sp] > '9' ||
        raw[sp + 1] < '0' || raw[sp + 1] > '9' ||
        raw[sp + 2] < '0' || raw[sp + 2] > '9') {
        return LlmError::ParseError;
    }
    const int status = (raw[sp] - '0') * 100 + (raw[sp + 1] - '0') * 10 + (raw[sp + 2] - '0');
    *out_status = status;

    // 3. Scan headers for Transfer-Encoding: chunked / Content-Length
    bool chunked = false;
    bool has_cl = false;
    unsigned content_len = 0;

    unsigned line_start = 0;
    while (line_start < header_end && !(raw[line_start] == '\r' && raw[line_start + 1] == '\n')) {
        ++line_start;
    }
    if (line_start + 2 <= header_end) {
        line_start += 2;
    }
    while (line_start < header_end) {
        unsigned line_end = line_start;
        while (line_end + 1 < header_end && !(raw[line_end] == '\r' && raw[line_end + 1] == '\n')) {
            ++line_end;
        }
        if (line_end + 1 == header_end && raw[line_end] != '\r') {
            line_end = header_end;
        }
        const unsigned line_len = line_end - line_start;
        const char* line = raw + line_start;
        if (detail::header_line_starts_ci(line, line_len, "transfer-encoding:")) {
            if (detail::header_value_contains_ci(line + 18, line_len - 18, "chunked")) {
                chunked = true;
            }
        } else if (detail::header_line_starts_ci(line, line_len, "content-length:")) {
            unsigned p = 15;
            while (p < line_len && (line[p] == ' ' || line[p] == '\t')) ++p;
            unsigned cl = 0;
            bool ok_digits = false;
            while (p < line_len && line[p] >= '0' && line[p] <= '9') {
                const unsigned d = static_cast<unsigned>(line[p] - '0');
                if (cl > (0x7FFFFFFFu - d) / 10u) return LlmError::BodyTooLarge;
                cl = cl * 10u + d;
                ok_digits = true;
                ++p;
            }
            if (ok_digits) {
                has_cl = true;
                content_len = cl;
            }
        }
        if (line_end + 2 > header_end) break;
        line_start = line_end + 2;
    }

    const unsigned body_off = header_end + 4;
    const unsigned avail = raw_len - body_off;
    const char* src = raw + body_off;

    if (chunked) {
        unsigned i = 0;
        unsigned w = 0;
        while (i < avail) {
            unsigned chunk_sz = 0;
            bool any_hex = false;
            while (i < avail) {
                const int hv = detail::http_hex_val(src[i]);
                if (hv < 0) break;
                if (chunk_sz > (0x7FFFFFFFu - static_cast<unsigned>(hv)) / 16u) {
                    return LlmError::BodyTooLarge;
                }
                chunk_sz = (chunk_sz << 4) | static_cast<unsigned>(hv);
                any_hex = true;
                ++i;
            }
            if (!any_hex) return LlmError::ParseError;
            // Skip optional chunk extensions up to CRLF
            while (i + 1 < avail && !(src[i] == '\r' && src[i + 1] == '\n')) ++i;
            if (i + 1 >= avail) return LlmError::ParseError;
            i += 2;
            if (chunk_sz == 0) {
                body_out[w] = '\0';
                *out_body_len = w;
                return LlmError::Ok;
            }
            if (chunk_sz > avail - i) return LlmError::ParseError;
            if (w + chunk_sz >= body_cap) return LlmError::BodyTooLarge;
            for (unsigned k = 0; k < chunk_sz; ++k) {
                body_out[w++] = src[i++];
            }
            if (i + 1 >= avail || src[i] != '\r' || src[i + 1] != '\n') {
                return LlmError::ParseError;
            }
            i += 2;
        }
        return LlmError::ParseError;
    }

    const unsigned take = (has_cl && content_len < avail) ? content_len : avail;
    if (take >= body_cap) {
        return LlmError::BodyTooLarge;
    }
    for (unsigned i = 0; i < take; ++i) {
        body_out[i] = src[i];
    }
    body_out[take] = '\0';
    *out_body_len = take;
    return LlmError::Ok;
}

// ── Framed Companion Stream Proxy Transport (UART / BLE GATT / SoftBus) ─────
// Wire format (little-endian):
//   [0..1] magic       = 0x4C4D ("LM")
//   [2]    version     = 1
//   [3]    kind        = 1 (request) | 2 (response)
//   [4..5] http_status = u16 (0 on request)
//   [6..9] payload_len = u32
//   [10..] payload     = payload_len bytes (UTF-8 JSON)
//   [last 4] crc32     = IEEE CRC-32 over header[0..10] + payload
constexpr uint16_t kStreamProxyMagic      = 0x4C4Du;
constexpr uint8_t  kStreamProxyVersion    = 1u;
constexpr uint8_t  kStreamProxyKindReq    = 1u;
constexpr uint8_t  kStreamProxyKindResp   = 2u;
constexpr unsigned kStreamProxyHeaderLen  = 10u;
constexpr unsigned kStreamProxyTrailerLen = 4u;

struct StreamProxyIo {
    /** Write exact len bytes; return bytes written or negative on error. */
    int (*write_bytes)(const uint8_t* data, unsigned len, void* user) = nullptr;
    /** Read up to cap bytes (with timeout_ms); return bytes read, 0 on timeout, <0 error. */
    int (*read_bytes)(uint8_t* buf, unsigned cap, uint32_t timeout_ms, void* user) = nullptr;
    void* user = nullptr;
};

class StreamProxyLlmTransport {
public:
    static StreamProxyLlmTransport& instance() noexcept;

    void bind_io(const StreamProxyIo& io) noexcept { io_ = io; }

    LlmTransportOps ops() noexcept {
        LlmTransportOps t{};
        t.exchange = &StreamProxyLlmTransport::exchange_static;
        t.user = this;
        return t;
    }

    static bool pack_frame(uint8_t kind, uint16_t status,
                           const uint8_t* payload, unsigned payload_len,
                           uint8_t* out, unsigned out_cap, unsigned* out_len) noexcept {
        if (!out || !out_len) return false;
        if (payload_len > 0 && !payload) return false;
        const unsigned total = kStreamProxyHeaderLen + payload_len + kStreamProxyTrailerLen;
        if (out_cap < total) return false;

        out[0] = static_cast<uint8_t>(kStreamProxyMagic & 0xFFu);
        out[1] = static_cast<uint8_t>((kStreamProxyMagic >> 8) & 0xFFu);
        out[2] = kStreamProxyVersion;
        out[3] = kind;
        out[4] = static_cast<uint8_t>(status & 0xFFu);
        out[5] = static_cast<uint8_t>((status >> 8) & 0xFFu);
        out[6] = static_cast<uint8_t>(payload_len & 0xFFu);
        out[7] = static_cast<uint8_t>((payload_len >> 8) & 0xFFu);
        out[8] = static_cast<uint8_t>((payload_len >> 16) & 0xFFu);
        out[9] = static_cast<uint8_t>((payload_len >> 24) & 0xFFu);
        for (unsigned i = 0; i < payload_len; ++i) {
            out[kStreamProxyHeaderLen + i] = payload[i];
        }
        const uint32_t crc = detail::stream_crc32(out, kStreamProxyHeaderLen + payload_len);
        const unsigned off = kStreamProxyHeaderLen + payload_len;
        out[off + 0] = static_cast<uint8_t>(crc & 0xFFu);
        out[off + 1] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
        out[off + 2] = static_cast<uint8_t>((crc >> 16) & 0xFFu);
        out[off + 3] = static_cast<uint8_t>((crc >> 24) & 0xFFu);
        *out_len = total;
        return true;
    }

    static bool unpack_frame(const uint8_t* frame, unsigned frame_len,
                             uint8_t* out_kind, uint16_t* out_status,
                             char* payload_out, unsigned payload_cap,
                             unsigned* out_payload_len) noexcept {
        if (!frame || frame_len < kStreamProxyHeaderLen + kStreamProxyTrailerLen ||
            !payload_out || payload_cap == 0 || !out_payload_len) {
            return false;
        }
        const uint16_t magic = static_cast<uint16_t>(frame[0]) |
                               static_cast<uint16_t>(static_cast<uint16_t>(frame[1]) << 8);
        if (magic != kStreamProxyMagic || frame[2] != kStreamProxyVersion) {
            return false;
        }
        const uint32_t plen = static_cast<uint32_t>(frame[6]) |
                              (static_cast<uint32_t>(frame[7]) << 8) |
                              (static_cast<uint32_t>(frame[8]) << 16) |
                              (static_cast<uint32_t>(frame[9]) << 24);
        if (plen > frame_len - kStreamProxyHeaderLen - kStreamProxyTrailerLen) {
            return false;
        }
        if (plen >= payload_cap) {
            return false;
        }
        const unsigned off = kStreamProxyHeaderLen + plen;
        const uint32_t rx_crc = static_cast<uint32_t>(frame[off + 0]) |
                                (static_cast<uint32_t>(frame[off + 1]) << 8) |
                                (static_cast<uint32_t>(frame[off + 2]) << 16) |
                                (static_cast<uint32_t>(frame[off + 3]) << 24);
        if (detail::stream_crc32(frame, off) != rx_crc) {
            return false;
        }
        if (out_kind) *out_kind = frame[3];
        if (out_status) {
            *out_status = static_cast<uint16_t>(frame[4]) |
                          static_cast<uint16_t>(static_cast<uint16_t>(frame[5]) << 8);
        }
        for (unsigned i = 0; i < plen; ++i) {
            payload_out[i] = static_cast<char>(frame[kStreamProxyHeaderLen + i]);
        }
        payload_out[plen] = '\0';
        *out_payload_len = plen;
        return true;
    }

private:
    constexpr StreamProxyLlmTransport() noexcept = default;
    static StreamProxyLlmTransport storage_;

    static LlmError read_exact(const StreamProxyIo& io, uint8_t* dst,
                               unsigned need, uint32_t timeout_ms) noexcept {
        unsigned got = 0;
        while (got < need) {
            const int r = io.read_bytes(dst + got, need - got, timeout_ms, io.user);
            if (r == 0) return LlmError::Timeout;
            if (r < 0) return LlmError::RecvFailed;
            got += static_cast<unsigned>(r);
        }
        return LlmError::Ok;
    }

    static LlmError exchange_static(const LlmEndpointConfig& cfg,
                                    const char* req_body, unsigned req_len,
                                    char* resp_body, unsigned resp_cap,
                                    unsigned* out_resp_len,
                                    int* out_http_status,
                                    void* user) noexcept {
        auto* self = static_cast<StreamProxyLlmTransport*>(user);
        if (!self || !self->io_.write_bytes || !self->io_.read_bytes) {
            return LlmError::NoTransport;
        }
        // Stream header + payload + CRC without needing a second giant buffer.
        uint8_t hdr[kStreamProxyHeaderLen]{};
        hdr[0] = static_cast<uint8_t>(kStreamProxyMagic & 0xFFu);
        hdr[1] = static_cast<uint8_t>((kStreamProxyMagic >> 8) & 0xFFu);
        hdr[2] = kStreamProxyVersion;
        hdr[3] = kStreamProxyKindReq;
        hdr[4] = 0;
        hdr[5] = 0;
        hdr[6] = static_cast<uint8_t>(req_len & 0xFFu);
        hdr[7] = static_cast<uint8_t>((req_len >> 8) & 0xFFu);
        hdr[8] = static_cast<uint8_t>((req_len >> 16) & 0xFFu);
        hdr[9] = static_cast<uint8_t>((req_len >> 24) & 0xFFu);

        uint32_t crc = 0xFFFFFFFFu;
        auto feed_crc = [&](const uint8_t* p, unsigned n) noexcept {
            for (unsigned i = 0; i < n; ++i) {
                crc ^= p[i];
                for (unsigned b = 0; b < 8; ++b) {
                    const uint32_t mask = static_cast<uint32_t>(-(static_cast<int32_t>(crc & 1u)));
                    crc = (crc >> 1) ^ (0xEDB88320u & mask);
                }
            }
        };
        feed_crc(hdr, kStreamProxyHeaderLen);
        feed_crc(reinterpret_cast<const uint8_t*>(req_body), req_len);
        crc = ~crc;

        uint8_t trl[kStreamProxyTrailerLen] = {
            static_cast<uint8_t>(crc & 0xFFu),
            static_cast<uint8_t>((crc >> 8) & 0xFFu),
            static_cast<uint8_t>((crc >> 16) & 0xFFu),
            static_cast<uint8_t>((crc >> 24) & 0xFFu),
        };

        if (self->io_.write_bytes(hdr, kStreamProxyHeaderLen, self->io_.user) !=
                static_cast<int>(kStreamProxyHeaderLen) ||
            (req_len > 0 &&
             self->io_.write_bytes(reinterpret_cast<const uint8_t*>(req_body), req_len, self->io_.user) !=
                 static_cast<int>(req_len)) ||
            self->io_.write_bytes(trl, kStreamProxyTrailerLen, self->io_.user) !=
                static_cast<int>(kStreamProxyTrailerLen)) {
            return LlmError::SendFailed;
        }

        uint8_t rx_hdr[kStreamProxyHeaderLen]{};
        LlmError err = read_exact(self->io_, rx_hdr, kStreamProxyHeaderLen, cfg.timeout_ms);
        if (err != LlmError::Ok) return err;

        const uint16_t magic = static_cast<uint16_t>(rx_hdr[0]) |
                               static_cast<uint16_t>(static_cast<uint16_t>(rx_hdr[1]) << 8);
        if (magic != kStreamProxyMagic || rx_hdr[2] != kStreamProxyVersion ||
            rx_hdr[3] != kStreamProxyKindResp) {
            return LlmError::ParseError;
        }
        const uint16_t status = static_cast<uint16_t>(rx_hdr[4]) |
                                static_cast<uint16_t>(static_cast<uint16_t>(rx_hdr[5]) << 8);
        const uint32_t plen = static_cast<uint32_t>(rx_hdr[6]) |
                              (static_cast<uint32_t>(rx_hdr[7]) << 8) |
                              (static_cast<uint32_t>(rx_hdr[8]) << 16) |
                              (static_cast<uint32_t>(rx_hdr[9]) << 24);
        if (plen >= resp_cap) {
            return LlmError::BodyTooLarge;
        }
        if (plen > 0) {
            err = read_exact(self->io_, reinterpret_cast<uint8_t*>(resp_body), plen, cfg.timeout_ms);
            if (err != LlmError::Ok) return err;
        }
        resp_body[plen] = '\0';

        uint8_t rx_trl[kStreamProxyTrailerLen]{};
        err = read_exact(self->io_, rx_trl, kStreamProxyTrailerLen, cfg.timeout_ms);
        if (err != LlmError::Ok) return err;

        crc = 0xFFFFFFFFu;
        feed_crc(rx_hdr, kStreamProxyHeaderLen);
        feed_crc(reinterpret_cast<const uint8_t*>(resp_body), plen);
        crc = ~crc;
        const uint32_t got_crc = static_cast<uint32_t>(rx_trl[0]) |
                                 (static_cast<uint32_t>(rx_trl[1]) << 8) |
                                 (static_cast<uint32_t>(rx_trl[2]) << 16) |
                                 (static_cast<uint32_t>(rx_trl[3]) << 24);
        if (crc != got_crc) {
            return LlmError::ParseError;
        }
        if (out_http_status) *out_http_status = static_cast<int>(status);
        if (out_resp_len) *out_resp_len = plen;
        return LlmError::Ok;
    }

    StreamProxyIo io_{};
};

inline StreamProxyLlmTransport StreamProxyLlmTransport::storage_{};

inline StreamProxyLlmTransport& StreamProxyLlmTransport::instance() noexcept {
    return storage_;
}

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_LLM_TRANSPORT_HPP
