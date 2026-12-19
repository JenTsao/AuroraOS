/**
 * @file llm_client.hpp
 * @brief External OpenAI-compatible LLM Chat Completions client for February
 *
 * Zero heap allocation, guard-free singleton, freestanding C++17.
 * Supports standard chat completions + OpenAI function tool_calls round-trips.
 * API keys live only in memory and are never written to logs.
 */
#ifndef AURORA_FEBRUARY_LLM_CLIENT_HPP
#define AURORA_FEBRUARY_LLM_CLIENT_HPP

#include "config.hpp"
#include "crit.hpp"
#include "json_codec.hpp"
#include "llm_transport.hpp"
#include "llm_types.hpp"
#include "log.hpp"

namespace aurora {
namespace february {

#if FEBRUARY_ENABLE_LLM

class LlmClient {
public:
    static constexpr unsigned kBodyCap = FEBRUARY_LLM_MAX_BODY;

    static LlmClient& instance() noexcept;

    void configure(const LlmEndpointConfig& cfg) noexcept {
        FebruaryCrit::Guard g;
        cfg_ = cfg;
    }

    const LlmEndpointConfig& config() const noexcept { return cfg_; }
    LlmEndpointConfig& mutable_config() noexcept { return cfg_; }

    void set_endpoint(const char* host, uint16_t port,
                      const char* path = "/v1/chat/completions") noexcept {
        FebruaryCrit::Guard g;
        cfg_.set_host(host);
        cfg_.port = port;
        cfg_.set_path(path);
    }

    void set_model(const char* model) noexcept {
        FebruaryCrit::Guard g;
        cfg_.set_model(model);
    }

    void set_api_key(const char* key) noexcept {
        FebruaryCrit::Guard g;
        cfg_.set_api_key(key);
    }

    void clear_api_key() noexcept {
        FebruaryCrit::Guard g;
        cfg_.clear_api_key();
    }

    void bind_transport(const LlmTransportOps& ops) noexcept {
        FebruaryCrit::Guard g;
        transport_ = ops;
    }

    [[nodiscard]] bool has_transport() const noexcept {
        return transport_.exchange != nullptr;
    }

    /** Serialize OpenAI-compatible /v1/chat/completions JSON body. */
    static LlmError build_chat_request(const LlmEndpointConfig& cfg,
                                       const LlmMessage* messages, unsigned msg_count,
                                       const LlmToolSchema* tools, unsigned tool_count,
                                       char* out, unsigned out_cap,
                                       unsigned* out_len) noexcept {
        if (!messages || msg_count == 0 || !out || out_cap == 0 || !out_len) {
            return LlmError::InvalidArg;
        }
        JsonWriter w(out, out_cap);
        w.begin_obj();
        w.key("model"); w.str(cfg.model[0] ? cfg.model : "gpt-4o-mini");
        w.key("max_tokens"); w.u32(cfg.max_tokens ? cfg.max_tokens : 256u);
        w.key("temperature"); w.fixed_x100(cfg.temperature_x100);
        w.key("stream"); w.boolean(false);

        w.key("messages");
        w.begin_arr();
        for (unsigned i = 0; i < msg_count; ++i) {
            const LlmMessage& m = messages[i];
            w.begin_obj();
            w.key("role"); w.str(llm_role_str(m.role));
            if (m.role == LlmRole::Tool) {
                if (m.tool_call_id[0]) {
                    w.key("tool_call_id"); w.str(m.tool_call_id);
                }
                if (m.name[0]) {
                    w.key("name"); w.str(m.name);
                }
                w.key("content"); w.str(m.content);
            } else if (m.role == LlmRole::Assistant && m.tool_call_count > 0) {
                w.key("content");
                if (m.content[0]) {
                    w.str(m.content);
                } else {
                    w.null_val();
                }
                w.key("tool_calls");
                w.begin_arr();
                const unsigned ntc = (m.tool_call_count < kLlmMaxToolCalls)
                                         ? m.tool_call_count
                                         : kLlmMaxToolCalls;
                for (unsigned j = 0; j < ntc; ++j) {
                    const LlmToolCall& tc = m.tool_calls[j];
                    if (!tc.valid()) continue;
                    w.begin_obj();
                    w.key("id"); w.str(tc.id[0] ? tc.id : "call_0");
                    w.key("type"); w.str("function");
                    w.key("function");
                    w.begin_obj();
                    w.key("name"); w.str(tc.name);
                    w.key("arguments"); w.str(tc.arguments[0] ? tc.arguments : "{}");
                    w.end_obj();
                    w.end_obj();
                }
                w.end_arr();
            } else {
                w.key("content"); w.str(m.content);
            }
            w.end_obj();
        }
        w.end_arr();

        if (tools && tool_count > 0) {
            w.key("tools");
            w.begin_arr();
            for (unsigned i = 0; i < tool_count; ++i) {
                const LlmToolSchema& t = tools[i];
                if (!t.name || !t.name[0]) continue;
                w.begin_obj();
                w.key("type"); w.str("function");
                w.key("function");
                w.begin_obj();
                w.key("name"); w.str(t.name);
                if (t.description) {
                    w.key("description"); w.str(t.description);
                }
                w.key("parameters");
                w.raw((t.params_json && t.params_json[0])
                          ? t.params_json
                          : "{\"type\":\"object\",\"properties\":{}}");
                w.end_obj();
                w.end_obj();
            }
            w.end_arr();
            w.key("tool_choice"); w.str("auto");
        }

        w.end_obj();
        if (!w.ok()) {
            return LlmError::BufferOverflow;
        }
        *out_len = static_cast<unsigned>(w.size());
        return LlmError::Ok;
    }

    /** Parse an OpenAI-compatible Chat Completions JSON response. */
    static LlmError parse_chat_response(const char* body, unsigned body_len,
                                        int http_status, LlmResponse& out) noexcept {
        out.clear();
        out.http_status = http_status;
        if (!body || body_len == 0) {
            out.error = LlmError::ParseError;
            return out.error;
        }

        const JsonSlice root{body, body_len};

        // Check for API-level error object (e.g. HTTP 401/429/400/500)
        if (http_status != 0 && (http_status < 200 || http_status >= 300)) {
            JsonSlice err_obj{};
            if (json_find_field(root, "error", err_obj) && err_obj.is_object()) {
                JsonSlice msg{};
                if (json_find_field(err_obj, "message", msg) && msg.is_string()) {
                    json_unescape_string(msg, out.content, sizeof(out.content));
                }
            }
            if (http_status == 401 || http_status == 403) {
                out.error = LlmError::AuthFailed;
            } else if (http_status == 429) {
                out.error = LlmError::RateLimited;
            } else {
                out.error = LlmError::HttpError;
            }
            return out.error;
        }

        JsonSlice usage{};
        if (json_find_field(root, "usage", usage) && usage.is_object()) {
            JsonSlice pt{};
            JsonSlice ct{};
            if (json_find_field(usage, "prompt_tokens", pt)) {
                json_parse_u32(pt, out.prompt_tokens);
            }
            if (json_find_field(usage, "completion_tokens", ct)) {
                json_parse_u32(ct, out.completion_tokens);
            }
        }

        JsonSlice choices{};
        JsonSlice choice0{};
        JsonSlice message{};
        if (!json_find_field(root, "choices", choices) || !choices.is_array() ||
            !json_array_at(choices, 0, choice0) || !choice0.is_object() ||
            !json_find_field(choice0, "message", message) || !message.is_object()) {
            out.error = LlmError::ParseError;
            return out.error;
        }

        JsonSlice fr{};
        if (json_find_field(choice0, "finish_reason", fr) && fr.is_string()) {
            json_unescape_string(fr, out.finish_reason, sizeof(out.finish_reason));
        }

        JsonSlice content{};
        if (json_find_field(message, "content", content) && content.is_string()) {
            json_unescape_string(content, out.content, sizeof(out.content));
        }

        JsonSlice tcs{};
        if (json_find_field(message, "tool_calls", tcs) && tcs.is_array()) {
            for (unsigned i = 0; i < kLlmMaxToolCalls; ++i) {
                JsonSlice item{};
                if (!json_array_at(tcs, i, item) || !item.is_object()) {
                    break;
                }
                JsonSlice fn{};
                if (!json_find_field(item, "function", fn) || !fn.is_object()) {
                    continue;
                }
                LlmToolCall& dst = out.tool_calls[out.tool_call_count];
                dst.clear();

                JsonSlice id_s{};
                if (json_find_field(item, "id", id_s) && id_s.is_string()) {
                    json_unescape_string(id_s, dst.id, sizeof(dst.id));
                }
                JsonSlice name_s{};
                if (!json_find_field(fn, "name", name_s) || !name_s.is_string()) {
                    continue;
                }
                json_unescape_string(name_s, dst.name, sizeof(dst.name));

                JsonSlice args_s{};
                if (json_find_field(fn, "arguments", args_s)) {
                    if (args_s.is_string()) {
                        json_unescape_string(args_s, dst.arguments, sizeof(dst.arguments));
                    } else if (args_s.is_object()) {
                        const size_t n = (args_s.len < sizeof(dst.arguments) - 1u)
                                             ? args_s.len
                                             : (sizeof(dst.arguments) - 1u);
                        for (size_t k = 0; k < n; ++k) dst.arguments[k] = args_s.ptr[k];
                        dst.arguments[n] = '\0';
                    }
                }
                if (dst.valid()) {
                    ++out.tool_call_count;
                }
            }
        }

        out.error = LlmError::Ok;
        return LlmError::Ok;
    }

    /** Execute one Chat Completions request (must be called from task context, never ISR). */
    LlmError chat(const LlmMessage* messages, unsigned msg_count,
                  const LlmToolSchema* tools, unsigned tool_count,
                  LlmResponse& out) noexcept {
        out.clear();

        LlmEndpointConfig cfg_snap{};
        LlmTransportOps tr_snap{};
        {
            FebruaryCrit::Guard g;
            if (busy_) {
                out.error = LlmError::Busy;
                return out.error;
            }
            if (!transport_.exchange) {
                out.error = LlmError::NoTransport;
                return out.error;
            }
            busy_ = true;
            cfg_snap = cfg_;
            tr_snap = transport_;
            ++requests_total_;
        }

        unsigned req_len = 0;
        LlmError err = build_chat_request(
            cfg_snap, messages, msg_count, tools, tool_count,
            req_buf_, sizeof(req_buf_), &req_len);
        if (err == LlmError::Ok) {
            unsigned resp_len = 0;
            int http_status = 0;
            err = tr_snap.exchange(cfg_snap, req_buf_, req_len,
                                   resp_buf_, sizeof(resp_buf_), &resp_len,
                                   &http_status, tr_snap.user);
            if (err == LlmError::Ok) {
                err = parse_chat_response(resp_buf_, resp_len, http_status, out);
            } else {
                out.error = err;
                out.http_status = http_status;
            }
        } else {
            out.error = err;
        }

        // Scrub request/response scratch buffers after use? Keep minimal zeroing on error;
        // note req_buf_ only holds JSON body (Authorization header lives in transport wire buffer).
        {
            FebruaryCrit::Guard g;
            busy_ = false;
            if (err == LlmError::Ok) {
                ++requests_ok_;
                total_tokens_ += out.prompt_tokens + out.completion_tokens;
            } else {
                ++requests_err_;
                FEBRUARY_LOG("llm: request failed");
            }
        }
        return err;
    }

    /** Convenience helper: 1 system prompt + 1 user prompt -> reply. */
    LlmError complete_simple(const char* system_prompt, const char* user_prompt,
                             LlmResponse& out) noexcept {
        if (!user_prompt || !user_prompt[0]) {
            out.clear();
            out.error = LlmError::InvalidArg;
            return out.error;
        }
        LlmMessage msgs[2]{};
        unsigned count = 0;
        if (system_prompt && system_prompt[0]) {
            msgs[count].role = LlmRole::System;
            copy_cstr(msgs[count].content, sizeof(msgs[count].content), system_prompt);
            ++count;
        }
        msgs[count].role = LlmRole::User;
        copy_cstr(msgs[count].content, sizeof(msgs[count].content), user_prompt);
        ++count;
        return chat(msgs, count, nullptr, 0, out);
    }

    void reset_stats() noexcept {
        FebruaryCrit::Guard g;
        requests_total_ = requests_ok_ = requests_err_ = total_tokens_ = 0;
    }

    [[nodiscard]] uint32_t requests_total() const noexcept { return requests_total_; }
    [[nodiscard]] uint32_t requests_ok() const noexcept { return requests_ok_; }
    [[nodiscard]] uint32_t requests_err() const noexcept { return requests_err_; }
    [[nodiscard]] uint32_t total_tokens() const noexcept { return total_tokens_; }

private:
    constexpr LlmClient() noexcept = default;
    static LlmClient storage_;

    LlmEndpointConfig cfg_{};
    LlmTransportOps   transport_{};
    char              req_buf_[kBodyCap]{};
    char              resp_buf_[kBodyCap]{};
    bool              busy_           = false;
    uint32_t          requests_total_ = 0;
    uint32_t          requests_ok_    = 0;
    uint32_t          requests_err_   = 0;
    uint32_t          total_tokens_   = 0;
};

inline LlmClient LlmClient::storage_{};

inline LlmClient& LlmClient::instance() noexcept {
    return storage_;
}

#else  // !FEBRUARY_ENABLE_LLM

class LlmClient {
public:
    static LlmClient& instance() noexcept;
    void configure(const LlmEndpointConfig&) noexcept {}
    void set_endpoint(const char*, uint16_t, const char* = nullptr) noexcept {}
    void set_model(const char*) noexcept {}
    void set_api_key(const char*) noexcept {}
    void clear_api_key() noexcept {}
    void bind_transport(const LlmTransportOps&) noexcept {}
    [[nodiscard]] bool has_transport() const noexcept { return false; }
    LlmError chat(const LlmMessage*, unsigned, const LlmToolSchema*, unsigned,
                  LlmResponse& out) noexcept {
        out.clear();
        out.error = LlmError::NotConfigured;
        return out.error;
    }
    LlmError complete_simple(const char*, const char*, LlmResponse& out) noexcept {
        out.clear();
        out.error = LlmError::NotConfigured;
        return out.error;
    }
    [[nodiscard]] uint32_t requests_total() const noexcept { return 0; }
    [[nodiscard]] uint32_t requests_ok() const noexcept { return 0; }
    [[nodiscard]] uint32_t requests_err() const noexcept { return 0; }
    [[nodiscard]] uint32_t total_tokens() const noexcept { return 0; }
private:
    constexpr LlmClient() noexcept = default;
    static LlmClient storage_;
};

inline LlmClient LlmClient::storage_{};

inline LlmClient& LlmClient::instance() noexcept {
    return storage_;
}

#endif  // FEBRUARY_ENABLE_LLM

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_LLM_CLIENT_HPP
