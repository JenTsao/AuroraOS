/**
 * @file llm_transport_socket.hpp
 * @brief lwIP / BSD TCP HTTP/1.1 transport for external LLM gateway (zero-heap)
 *
 * Connects over TCP via auroraos::net::net_* (lwIP sockets or NetService IPC)
 * to a local OpenAI-compatible HTTP/1.1 gateway (e.g. Ollama or the companion
 * TLS proxy scripts/llm_proxy.py running on QEMU host 10.0.2.2:8080).
 *
 * Intentionally separated from llm_transport.hpp so boards without networking
 * (e.g. MiBand 8) never pull in lwIP socket headers.
 */
#ifndef AURORA_FEBRUARY_LLM_TRANSPORT_SOCKET_HPP
#define AURORA_FEBRUARY_LLM_TRANSPORT_SOCKET_HPP

#include "config.hpp"
#include "llm_transport.hpp"

#if FEBRUARY_ENABLE_LLM

#include "../../net/net_client.hpp"
#include <string.h>

namespace aurora {
namespace february {

class SocketLlmTransport {
public:
    static constexpr unsigned kWireBufCap = FEBRUARY_LLM_MAX_BODY + 512u;

    static SocketLlmTransport& instance() noexcept;

    LlmTransportOps ops() noexcept {
        LlmTransportOps t{};
        t.exchange = &SocketLlmTransport::exchange_static;
        t.user = this;
        return t;
    }

    static bool parse_ipv4_be(const char* host, uint32_t* out_be) noexcept {
        if (!host || !out_be) return false;
        uint8_t oct[4]{};
        int part = 0;
        const char* p = host;
        while (part < 4) {
            if (*p < '0' || *p > '9') return false;
            unsigned v = 0;
            int d = 0;
            while (*p >= '0' && *p <= '9') {
                v = v * 10u + static_cast<unsigned>(*p - '0');
                if (v > 255u || ++d > 3) return false;
                ++p;
            }
            oct[part++] = static_cast<uint8_t>(v);
            if (part < 4) {
                if (*p != '.') return false;
                ++p;
            }
        }
        if (*p != '\0') return false;
        const uint32_t h = (static_cast<uint32_t>(oct[0]) << 24) |
                           (static_cast<uint32_t>(oct[1]) << 16) |
                           (static_cast<uint32_t>(oct[2]) << 8) |
                           static_cast<uint32_t>(oct[3]);
        *out_be = htonl(h);
        return true;
    }

private:
    constexpr SocketLlmTransport() noexcept = default;
    static SocketLlmTransport storage_;

    static LlmError exchange_static(const LlmEndpointConfig& cfg,
                                    const char* req_body, unsigned req_len,
                                    char* resp_body, unsigned resp_cap,
                                    unsigned* out_resp_len,
                                    int* out_http_status,
                                    void* user) noexcept {
        auto* self = static_cast<SocketLlmTransport*>(user);
        if (!self) return LlmError::NoTransport;

        uint32_t ip_be = 0;
        if (!parse_ipv4_be(cfg.host, &ip_be)) {
            return LlmError::InvalidArg;
        }

        unsigned wire_req_len = 0;
        const LlmError berr = llm_build_http_request(
            cfg, req_body, req_len, self->wire_buf_, sizeof(self->wire_buf_), &wire_req_len);
        if (berr != LlmError::Ok) {
            return berr;
        }

        const int fd = auroraos::net::net_socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return LlmError::ConnectFailed;
        }

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(cfg.port);
        addr.sin_addr.s_addr = ip_be;

        if (auroraos::net::net_connect(fd, reinterpret_cast<struct sockaddr*>(&addr),
                                       static_cast<socklen_t>(sizeof(addr))) < 0) {
            auroraos::net::net_close(fd);
            return LlmError::ConnectFailed;
        }

        unsigned sent = 0;
        while (sent < wire_req_len) {
            const int n = auroraos::net::net_send(fd, self->wire_buf_ + sent, wire_req_len - sent, 0);
            if (n <= 0) {
                auroraos::net::net_close(fd);
                return LlmError::SendFailed;
            }
            sent += static_cast<unsigned>(n);
        }

        unsigned rx_total = 0;
        const uint32_t timeout_ms = cfg.timeout_ms ? cfg.timeout_ms : 10000u;
        while (rx_total + 1u < sizeof(self->wire_buf_)) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv{};
            tv.tv_sec = static_cast<long>(timeout_ms / 1000u);
            tv.tv_usec = static_cast<long>((timeout_ms % 1000u) * 1000u);
            const int ready = auroraos::net::net_select(fd + 1, &rfds, nullptr, nullptr, &tv);
            if (ready == 0) {
                auroraos::net::net_close(fd);
                return (rx_total == 0) ? LlmError::Timeout : LlmError::RecvFailed;
            }
            if (ready < 0) {
                auroraos::net::net_close(fd);
                return LlmError::RecvFailed;
            }
            const int r = auroraos::net::net_recv(
                fd, self->wire_buf_ + rx_total, sizeof(self->wire_buf_) - 1u - rx_total, 0);
            if (r == 0) {
                break;  // Server closed connection (Connection: close)
            }
            if (r < 0) {
                auroraos::net::net_close(fd);
                return LlmError::RecvFailed;
            }
            rx_total += static_cast<unsigned>(r);
        }
        auroraos::net::net_close(fd);

        self->wire_buf_[rx_total] = '\0';
        if (rx_total == 0) {
            return LlmError::RecvFailed;
        }
        if (rx_total + 1u >= sizeof(self->wire_buf_)) {
            return LlmError::BodyTooLarge;
        }

        return llm_parse_http_response(
            self->wire_buf_, rx_total, out_http_status, resp_body, resp_cap, out_resp_len);
    }

    char wire_buf_[kWireBufCap]{};
};

inline SocketLlmTransport SocketLlmTransport::storage_{};

inline SocketLlmTransport& SocketLlmTransport::instance() noexcept {
    return storage_;
}

}  // namespace february
}  // namespace aurora

#endif  // FEBRUARY_ENABLE_LLM
#endif  // AURORA_FEBRUARY_LLM_TRANSPORT_SOCKET_HPP
