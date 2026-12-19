/**
 * @file llm_types.hpp
 * @brief Core types for February External LLM API (OpenAI-compatible, zero-heap)
 */
#ifndef AURORA_FEBRUARY_LLM_TYPES_HPP
#define AURORA_FEBRUARY_LLM_TYPES_HPP

#include "config.hpp"
#include "string_util.hpp"
#include <stdint.h>

namespace aurora {
namespace february {

#if defined(AURORA_HOST_TEST)
constexpr unsigned kLlmMaxToolCalls    = 4;
constexpr unsigned kLlmMsgContentMax   = 256;
constexpr unsigned kLlmReplyContentMax = 384;
constexpr unsigned kLlmToolArgsMax     = 192;
#else
constexpr unsigned kLlmMaxToolCalls    = 2;
constexpr unsigned kLlmMsgContentMax   = 160;
constexpr unsigned kLlmReplyContentMax = 256;
constexpr unsigned kLlmToolArgsMax     = 128;
#endif

enum class LlmError : uint8_t {
    Ok = 0,
    NotConfigured,
    NoTransport,
    InvalidArg,
    ConnectFailed,
    SendFailed,
    RecvFailed,
    Timeout,
    HttpError,
    AuthFailed,
    RateLimited,
    BodyTooLarge,
    ParseError,
    BufferOverflow,
    Busy
};

inline const char* llm_error_str(LlmError err) noexcept {
    switch (err) {
    case LlmError::Ok:             return "ok";
    case LlmError::NotConfigured:  return "not_configured";
    case LlmError::NoTransport:    return "no_transport";
    case LlmError::InvalidArg:     return "invalid_arg";
    case LlmError::ConnectFailed:  return "connect_failed";
    case LlmError::SendFailed:     return "send_failed";
    case LlmError::RecvFailed:     return "recv_failed";
    case LlmError::Timeout:        return "timeout";
    case LlmError::HttpError:      return "http_error";
    case LlmError::AuthFailed:     return "auth_failed";
    case LlmError::RateLimited:    return "rate_limited";
    case LlmError::BodyTooLarge:   return "body_too_large";
    case LlmError::ParseError:     return "parse_error";
    case LlmError::BufferOverflow: return "buffer_overflow";
    case LlmError::Busy:           return "busy";
    default:                       return "unknown";
    }
}

enum class LlmRole : uint8_t {
    System = 0,
    User,
    Assistant,
    Tool
};

inline const char* llm_role_str(LlmRole r) noexcept {
    switch (r) {
    case LlmRole::System:    return "system";
    case LlmRole::User:      return "user";
    case LlmRole::Assistant: return "assistant";
    case LlmRole::Tool:      return "tool";
    default:                 return "user";
    }
}

struct LlmEndpointConfig {
    char     host[64]           = {'1', '0', '.', '0', '.', '2', '.', '2', '\0'};
    uint16_t port               = 8080;
    char     path[64]           = {'/', 'v', '1', '/', 'c', 'h', 'a', 't', '/',
                                   'c', 'o', 'm', 'p', 'l', 'e', 't', 'i', 'o', 'n', 's', '\0'};
    char     model[48]          = {'g', 'p', 't', '-', '4', 'o', '-', 'm', 'i', 'n', 'i', '\0'};
    char     api_key[96]        = {};
    uint32_t timeout_ms         = FEBRUARY_LLM_TIMEOUT_MS;
    uint16_t max_tokens         = 256;
    uint16_t temperature_x100   = 20;  // 0.20 (fixed-point, zero float)

    void set_host(const char* h) noexcept {
        if (h && h[0]) copy_cstr(host, sizeof(host), h);
    }
    void set_path(const char* p) noexcept {
        if (p && p[0]) copy_cstr(path, sizeof(path), p);
    }
    void set_model(const char* m) noexcept {
        if (m && m[0]) copy_cstr(model, sizeof(model), m);
    }
    void set_api_key(const char* k) noexcept {
        clear_api_key();
        if (k && k[0]) {
            copy_cstr(api_key, sizeof(api_key), k);
        }
    }
    void clear_api_key() noexcept {
        volatile char* p = api_key;
        for (size_t i = 0; i < sizeof(api_key); ++i) {
            p[i] = '\0';
        }
    }
    [[nodiscard]] bool has_api_key() const noexcept {
        return api_key[0] != '\0';
    }
    /** Produce a safe masked representation (never reveals secret material). */
    void format_redacted_key(char* out, size_t cap) const noexcept {
        if (!out || cap == 0) return;
        if (!has_api_key()) {
            copy_cstr(out, cap, "(unset)");
            return;
        }
        size_t len = safe_strlen(api_key);
        if (len <= 6) {
            copy_cstr(out, cap, "***");
            return;
        }
        size_t w = 0;
        for (size_t i = 0; i < 3 && w + 1 < cap; ++i) {
            out[w++] = api_key[i];
        }
        const char* stars = "***";
        for (size_t i = 0; stars[i] && w + 1 < cap; ++i) {
            out[w++] = stars[i];
        }
        out[w] = '\0';
    }
};

struct LlmToolSchema {
    const char* name        = nullptr;
    const char* description = nullptr;
    /** Raw JSON Schema object string for OpenAI `function.parameters`. */
    const char* params_json = nullptr;
};

struct LlmToolCall {
    char id[24]                  = {};
    char name[32]                = {};
    char arguments[kLlmToolArgsMax] = {};

    void clear() noexcept {
        id[0] = '\0';
        name[0] = '\0';
        arguments[0] = '\0';
    }
    [[nodiscard]] bool valid() const noexcept {
        return name[0] != '\0';
    }
};

struct LlmMessage {
    LlmRole     role = LlmRole::User;
    char        name[24]                   = {};
    char        tool_call_id[24]           = {};
    char        content[kLlmMsgContentMax] = {};
    LlmToolCall tool_calls[kLlmMaxToolCalls]{};
    unsigned    tool_call_count            = 0;

    void clear() noexcept {
        role = LlmRole::User;
        name[0] = '\0';
        tool_call_id[0] = '\0';
        content[0] = '\0';
        tool_call_count = 0;
        for (unsigned i = 0; i < kLlmMaxToolCalls; ++i) {
            tool_calls[i].clear();
        }
    }
};

struct LlmResponse {
    LlmError    error             = LlmError::Ok;
    int         http_status       = 0;
    char        content[kLlmReplyContentMax] = {};
    char        finish_reason[24] = {};
    LlmToolCall tool_calls[kLlmMaxToolCalls]{};
    unsigned    tool_call_count   = 0;
    uint32_t    prompt_tokens     = 0;
    uint32_t    completion_tokens = 0;

    void clear() noexcept {
        error = LlmError::Ok;
        http_status = 0;
        content[0] = '\0';
        finish_reason[0] = '\0';
        tool_call_count = 0;
        for (unsigned i = 0; i < kLlmMaxToolCalls; ++i) {
            tool_calls[i].clear();
        }
        prompt_tokens = 0;
        completion_tokens = 0;
    }

    [[nodiscard]] bool ok() const noexcept {
        return error == LlmError::Ok;
    }
};

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_LLM_TYPES_HPP
