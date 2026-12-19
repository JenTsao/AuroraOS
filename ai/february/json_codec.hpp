/**
 * @file json_codec.hpp
 * @brief Freestanding, zero-heap JSON writer & nesting-aware reader for February LLM/Agent
 *
 * Unlike utils/json_parser.hpp (flat substring scan), this codec tracks object
 * and array nesting depth and RFC 8259 string escaping, preventing field
 * spoofing across sibling objects or inside string literals. Bounded depth
 * (kJsonMaxDepth = 16) prevents stack exhaustion on adversarial payloads.
 */
#ifndef AURORA_FEBRUARY_JSON_CODEC_HPP
#define AURORA_FEBRUARY_JSON_CODEC_HPP

#include <stddef.h>
#include <stdint.h>

namespace aurora {
namespace february {

constexpr unsigned kJsonMaxDepth = 16;

// ── Zero-heap JSON Writer ───────────────────────────────────────────────────
class JsonWriter {
public:
    JsonWriter(char* buf, size_t cap) noexcept
        : buf_(buf), cap_(cap), pos_(0), ok_(buf != nullptr && cap > 0), depth_(0) {
        if (ok_) {
            buf_[0] = '\0';
        }
        for (unsigned i = 0; i < kJsonMaxDepth; ++i) {
            need_comma_[i] = false;
            in_obj_[i] = false;
        }
    }

    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] size_t size() const noexcept { return pos_; }
    [[nodiscard]] const char* data() const noexcept { return buf_; }

    bool begin_obj() noexcept {
        if (!prepare_value() || depth_ >= kJsonMaxDepth) {
            ok_ = false;
            return false;
        }
        if (!put_char('{')) return false;
        in_obj_[depth_] = true;
        need_comma_[depth_] = false;
        ++depth_;
        return true;
    }

    bool end_obj() noexcept {
        if (!ok_ || depth_ == 0 || !in_obj_[depth_ - 1]) {
            ok_ = false;
            return false;
        }
        --depth_;
        if (!put_char('}')) return false;
        if (depth_ > 0) {
            need_comma_[depth_ - 1] = true;
        }
        return true;
    }

    bool begin_arr() noexcept {
        if (!prepare_value() || depth_ >= kJsonMaxDepth) {
            ok_ = false;
            return false;
        }
        if (!put_char('[')) return false;
        in_obj_[depth_] = false;
        need_comma_[depth_] = false;
        ++depth_;
        return true;
    }

    bool end_arr() noexcept {
        if (!ok_ || depth_ == 0 || in_obj_[depth_ - 1]) {
            ok_ = false;
            return false;
        }
        --depth_;
        if (!put_char(']')) return false;
        if (depth_ > 0) {
            need_comma_[depth_ - 1] = true;
        }
        return true;
    }

    bool key(const char* name) noexcept {
        if (!ok_ || !name || depth_ == 0 || !in_obj_[depth_ - 1] || pending_key_) {
            ok_ = false;
            return false;
        }
        if (need_comma_[depth_ - 1]) {
            if (!put_char(',')) return false;
        }
        if (!put_escaped_str(name)) return false;
        if (!put_char(':')) return false;
        pending_key_ = true;
        return true;
    }

    bool str(const char* value) noexcept {
        if (!prepare_value()) return false;
        if (!put_escaped_str(value ? value : "")) return false;
        mark_value_done();
        return true;
    }

    bool str_n(const char* value, size_t len) noexcept {
        if (!prepare_value()) return false;
        if (!put_escaped_str_n(value ? value : "", len)) return false;
        mark_value_done();
        return true;
    }

    bool raw(const char* raw_json) noexcept {
        if (!prepare_value() || !raw_json || !raw_json[0]) {
            ok_ = false;
            return false;
        }
        for (size_t i = 0; raw_json[i]; ++i) {
            if (!put_char(raw_json[i])) return false;
        }
        mark_value_done();
        return true;
    }

    bool boolean(bool v) noexcept {
        return raw(v ? "true" : "false");
    }

    bool null_val() noexcept {
        return raw("null");
    }

    bool u32(uint32_t v) noexcept {
        if (!prepare_value()) return false;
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
            if (!put_char(tmp[i - 1])) return false;
        }
        mark_value_done();
        return true;
    }

    bool i32(int32_t v) noexcept {
        if (!prepare_value()) return false;
        uint32_t mag = 0;
        if (v < 0) {
            if (!put_char('-')) return false;
            mag = static_cast<uint32_t>(-(v + 1)) + 1u;
        } else {
            mag = static_cast<uint32_t>(v);
        }
        char tmp[12];
        unsigned n = 0;
        if (mag == 0) {
            tmp[n++] = '0';
        } else {
            while (mag > 0 && n < sizeof(tmp)) {
                tmp[n++] = static_cast<char>('0' + (mag % 10u));
                mag /= 10u;
            }
        }
        for (unsigned i = n; i > 0; --i) {
            if (!put_char(tmp[i - 1])) return false;
        }
        mark_value_done();
        return true;
    }

    /** Emit a fixed-point x100 number (e.g. 20 -> 0.20) with zero float ops. */
    bool fixed_x100(uint16_t v_x100) noexcept {
        if (!prepare_value()) return false;
        const uint32_t whole = v_x100 / 100u;
        const uint32_t frac = v_x100 % 100u;
        char tmp[12];
        unsigned n = 0;
        uint32_t w = whole;
        if (w == 0) {
            tmp[n++] = '0';
        } else {
            while (w > 0 && n < sizeof(tmp)) {
                tmp[n++] = static_cast<char>('0' + (w % 10u));
                w /= 10u;
            }
        }
        for (unsigned i = n; i > 0; --i) {
            if (!put_char(tmp[i - 1])) return false;
        }
        if (!put_char('.')) return false;
        if (!put_char(static_cast<char>('0' + (frac / 10u)))) return false;
        if (!put_char(static_cast<char>('0' + (frac % 10u)))) return false;
        mark_value_done();
        return true;
    }

private:
    bool prepare_value() noexcept {
        if (!ok_) return false;
        if (depth_ > 0) {
            if (in_obj_[depth_ - 1]) {
                if (!pending_key_) {
                    ok_ = false;
                    return false;
                }
                pending_key_ = false;
            } else if (need_comma_[depth_ - 1]) {
                if (!put_char(',')) return false;
            }
        }
        return true;
    }

    void mark_value_done() noexcept {
        if (depth_ > 0) {
            need_comma_[depth_ - 1] = true;
        }
    }

    bool put_char(char c) noexcept {
        if (!ok_ || pos_ + 1 >= cap_) {
            ok_ = false;
            return false;
        }
        buf_[pos_++] = c;
        buf_[pos_] = '\0';
        return true;
    }

    bool put_escaped_str(const char* s) noexcept {
        size_t n = 0;
        while (s[n]) ++n;
        return put_escaped_str_n(s, n);
    }

    bool put_escaped_str_n(const char* s, size_t n) noexcept {
        if (!put_char('"')) return false;
        static const char kHex[] = "0123456789abcdef";
        for (size_t i = 0; i < n; ++i) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            switch (c) {
            case '"':
                if (!put_char('\\') || !put_char('"')) return false;
                break;
            case '\\':
                if (!put_char('\\') || !put_char('\\')) return false;
                break;
            case '\b':
                if (!put_char('\\') || !put_char('b')) return false;
                break;
            case '\f':
                if (!put_char('\\') || !put_char('f')) return false;
                break;
            case '\n':
                if (!put_char('\\') || !put_char('n')) return false;
                break;
            case '\r':
                if (!put_char('\\') || !put_char('r')) return false;
                break;
            case '\t':
                if (!put_char('\\') || !put_char('t')) return false;
                break;
            default:
                if (c < 0x20u) {
                    if (!put_char('\\') || !put_char('u') || !put_char('0') || !put_char('0') ||
                        !put_char(kHex[(c >> 4) & 0xFu]) || !put_char(kHex[c & 0xFu])) {
                        return false;
                    }
                } else {
                    if (!put_char(static_cast<char>(c))) return false;
                }
                break;
            }
        }
        return put_char('"');
    }

    char*    buf_;
    size_t   cap_;
    size_t   pos_;
    bool     ok_;
    unsigned depth_;
    bool     pending_key_ = false;
    bool     need_comma_[kJsonMaxDepth]{};
    bool     in_obj_[kJsonMaxDepth]{};
};

// ── Zero-heap Nesting-Aware JSON Reader ─────────────────────────────────────
struct JsonSlice {
    const char* ptr = nullptr;
    size_t      len = 0;

    [[nodiscard]] bool valid() const noexcept { return ptr != nullptr && len > 0; }
    [[nodiscard]] bool is_string() const noexcept { return valid() && ptr[0] == '"'; }
    [[nodiscard]] bool is_object() const noexcept { return valid() && ptr[0] == '{'; }
    [[nodiscard]] bool is_array() const noexcept { return valid() && ptr[0] == '['; }
    [[nodiscard]] bool is_null() const noexcept {
        return len == 4 && ptr && ptr[0] == 'n' && ptr[1] == 'u' && ptr[2] == 'l' && ptr[3] == 'l';
    }
};

namespace detail {

inline bool json_is_ws(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline size_t json_skip_ws(const char* s, size_t len, size_t i) noexcept {
    while (i < len && json_is_ws(s[i])) ++i;
    return i;
}

inline bool json_skip_string(const char* s, size_t len, size_t& i) noexcept {
    if (i >= len || s[i] != '"') return false;
    ++i;
    while (i < len) {
        if (s[i] == '\\') {
            if (i + 1 >= len) return false;
            i += 2;
            continue;
        }
        if (s[i] == '"') {
            ++i;
            return true;
        }
        if (static_cast<unsigned char>(s[i]) < 0x20u) return false;
        ++i;
    }
    return false;
}

inline bool json_skip_value(const char* s, size_t len, size_t& i, unsigned depth = 0) noexcept {
    if (depth > kJsonMaxDepth) return false;
    i = json_skip_ws(s, len, i);
    if (i >= len) return false;

    const char c = s[i];
    if (c == '"') {
        return json_skip_string(s, len, i);
    }
    if (c == '{' || c == '[') {
        const char open_c = c;
        const char close_c = (c == '{') ? '}' : ']';
        unsigned d = 1;
        ++i;
        while (i < len && d > 0) {
            if (s[i] == '"') {
                if (!json_skip_string(s, len, i)) return false;
                continue;
            }
            if (s[i] == open_c) {
                ++d;
                if (d + depth > kJsonMaxDepth) return false;
            } else if (s[i] == close_c) {
                --d;
            }
            ++i;
        }
        return d == 0;
    }
    // primitive (number, true, false, null)
    const size_t start = i;
    while (i < len && !json_is_ws(s[i]) && s[i] != ',' && s[i] != '}' && s[i] != ']') {
        ++i;
    }
    return i > start;
}

inline int json_hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace detail

/** Unescape a JSON string slice (including surrounding quotes) into out[]. */
inline bool json_unescape_string(const JsonSlice& slice, char* out, size_t out_cap,
                                 size_t* out_len = nullptr) noexcept {
    if (!out || out_cap == 0 || !slice.valid() || slice.len < 2 ||
        slice.ptr[0] != '"' || slice.ptr[slice.len - 1] != '"') {
        if (out && out_cap > 0) out[0] = '\0';
        return false;
    }
    size_t w = 0;
    const size_t end = slice.len - 1;
    for (size_t i = 1; i < end; ++i) {
        char ch = slice.ptr[i];
        if (ch == '\\') {
            if (i + 1 >= end) {
                out[w] = '\0';
                return false;
            }
            const char esc = slice.ptr[++i];
            switch (esc) {
            case '"':  ch = '"';  break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/';  break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            case 'u': {
                if (i + 4 >= end) {
                    out[w] = '\0';
                    return false;
                }
                int h0 = detail::json_hex_nibble(slice.ptr[i + 1]);
                int h1 = detail::json_hex_nibble(slice.ptr[i + 2]);
                int h2 = detail::json_hex_nibble(slice.ptr[i + 3]);
                int h3 = detail::json_hex_nibble(slice.ptr[i + 4]);
                if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) {
                    out[w] = '\0';
                    return false;
                }
                const uint16_t cp = static_cast<uint16_t>(
                    (h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                i += 4;
                if (cp < 0x80u) {
                    ch = static_cast<char>(cp);
                } else if (cp < 0x800u) {
                    if (w + 2 < out_cap) {
                        out[w++] = static_cast<char>(0xC0u | (cp >> 6));
                        out[w++] = static_cast<char>(0x80u | (cp & 0x3Fu));
                    }
                    continue;
                } else {
                    if (w + 3 < out_cap) {
                        out[w++] = static_cast<char>(0xE0u | (cp >> 12));
                        out[w++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
                        out[w++] = static_cast<char>(0x80u | (cp & 0x3Fu));
                    }
                    continue;
                }
                break;
            }
            default:
                ch = esc;
                break;
            }
        }
        if (w + 1 < out_cap) {
            out[w++] = ch;
        }
    }
    out[w] = '\0';
    if (out_len) *out_len = w;
    return true;
}

/** Find a top-level field inside a JSON object slice. */
inline bool json_find_field(const JsonSlice& obj, const char* key, JsonSlice& out) noexcept {
    out = JsonSlice{};
    if (!obj.valid() || !key || !key[0]) return false;

    const char* s = obj.ptr;
    const size_t len = obj.len;
    size_t i = detail::json_skip_ws(s, len, 0);
    if (i >= len || s[i] != '{') return false;
    ++i;

    while (i < len) {
        i = detail::json_skip_ws(s, len, i);
        if (i >= len || s[i] == '}') return false;
        if (s[i] != '"') return false;

        const size_t k_start = i;
        if (!detail::json_skip_string(s, len, i)) return false;
        const size_t k_end = i;

        i = detail::json_skip_ws(s, len, i);
        if (i >= len || s[i] != ':') return false;
        ++i;

        i = detail::json_skip_ws(s, len, i);
        const size_t v_start = i;
        if (!detail::json_skip_value(s, len, i, 1)) return false;
        const size_t v_end = i;

        // Compare key against unescaped key slice (keys are short identifiers).
        char key_buf[64];
        size_t key_len = 0;
        if (json_unescape_string(JsonSlice{s + k_start, k_end - k_start}, key_buf, sizeof(key_buf), &key_len)) {
            bool eq = true;
            size_t j = 0;
            for (; j < key_len && key[j]; ++j) {
                if (key_buf[j] != key[j]) {
                    eq = false;
                    break;
                }
            }
            if (eq && j == key_len && key[j] == '\0') {
                out = JsonSlice{s + v_start, v_end - v_start};
                return true;
            }
        }

        i = detail::json_skip_ws(s, len, i);
        if (i < len && s[i] == ',') {
            ++i;
            continue;
        }
        if (i < len && s[i] == '}') {
            return false;
        }
        return false;
    }
    return false;
}

inline bool json_find_field(const char* json, size_t len, const char* key, JsonSlice& out) noexcept {
    return json_find_field(JsonSlice{json, len}, key, out);
}

inline bool json_find_field_cstr(const char* json, const char* key, JsonSlice& out) noexcept {
    if (!json) return false;
    size_t len = 0;
    while (json[len]) ++len;
    return json_find_field(JsonSlice{json, len}, key, out);
}

/** Retrieve the `index`-th element of a top-level JSON array slice. */
inline bool json_array_at(const JsonSlice& arr, unsigned index, JsonSlice& out) noexcept {
    out = JsonSlice{};
    if (!arr.valid()) return false;

    const char* s = arr.ptr;
    const size_t len = arr.len;
    size_t i = detail::json_skip_ws(s, len, 0);
    if (i >= len || s[i] != '[') return false;
    ++i;

    unsigned cur = 0;
    while (i < len) {
        i = detail::json_skip_ws(s, len, i);
        if (i >= len || s[i] == ']') return false;

        const size_t v_start = i;
        if (!detail::json_skip_value(s, len, i, 1)) return false;
        const size_t v_end = i;

        if (cur == index) {
            out = JsonSlice{s + v_start, v_end - v_start};
            return true;
        }
        ++cur;

        i = detail::json_skip_ws(s, len, i);
        if (i < len && s[i] == ',') {
            ++i;
            continue;
        }
        return false;
    }
    return false;
}

inline bool json_parse_i32(const JsonSlice& slice, int32_t& out) noexcept {
    if (!slice.valid()) return false;
    size_t i = detail::json_skip_ws(slice.ptr, slice.len, 0);
    if (i >= slice.len) return false;
    bool neg = false;
    if (slice.ptr[i] == '-') {
        neg = true;
        ++i;
    }
    if (i >= slice.len || slice.ptr[i] < '0' || slice.ptr[i] > '9') return false;
    uint32_t val = 0;
    while (i < slice.len && slice.ptr[i] >= '0' && slice.ptr[i] <= '9') {
        const uint32_t digit = static_cast<uint32_t>(slice.ptr[i] - '0');
        if (val > (0x7FFFFFFFu - digit) / 10u) {
            return false;
        }
        val = val * 10u + digit;
        ++i;
    }
    out = neg ? -static_cast<int32_t>(val) : static_cast<int32_t>(val);
    return true;
}

inline bool json_parse_u32(const JsonSlice& slice, uint32_t& out) noexcept {
    if (!slice.valid()) return false;
    size_t i = detail::json_skip_ws(slice.ptr, slice.len, 0);
    if (i >= slice.len || slice.ptr[i] < '0' || slice.ptr[i] > '9') return false;
    uint32_t val = 0;
    while (i < slice.len && slice.ptr[i] >= '0' && slice.ptr[i] <= '9') {
        const uint32_t digit = static_cast<uint32_t>(slice.ptr[i] - '0');
        if (val > (0xFFFFFFFFu - digit) / 10u) {
            return false;
        }
        val = val * 10u + digit;
        ++i;
    }
    out = val;
    return true;
}

inline bool json_parse_bool(const JsonSlice& slice, bool& out) noexcept {
    if (!slice.valid()) return false;
    if (slice.len == 4 && slice.ptr[0] == 't' && slice.ptr[1] == 'r' &&
        slice.ptr[2] == 'u' && slice.ptr[3] == 'e') {
        out = true;
        return true;
    }
    if (slice.len == 5 && slice.ptr[0] == 'f' && slice.ptr[1] == 'a' &&
        slice.ptr[2] == 'l' && slice.ptr[3] == 's' && slice.ptr[4] == 'e') {
        out = false;
        return true;
    }
    return false;
}

inline bool json_get_string(const char* obj_json, const char* key, char* out, size_t out_cap) noexcept {
    JsonSlice val{};
    if (!json_find_field_cstr(obj_json, key, val) || !val.is_string()) {
        return false;
    }
    return json_unescape_string(val, out, out_cap);
}

inline bool json_get_i32(const char* obj_json, const char* key, int32_t& out) noexcept {
    JsonSlice val{};
    if (!json_find_field_cstr(obj_json, key, val)) {
        return false;
    }
    return json_parse_i32(val, out);
}

inline bool json_get_bool(const char* obj_json, const char* key, bool& out) noexcept {
    JsonSlice val{};
    if (!json_find_field_cstr(obj_json, key, val)) {
        return false;
    }
    return json_parse_bool(val, out);
}

}  // namespace february
}  // namespace aurora

#endif  // AURORA_FEBRUARY_JSON_CODEC_HPP
