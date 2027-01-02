#include "assistlexflow/optimizer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace assistlexflow {
namespace {

constexpr int kMaxJsonDepth = 256;

bool is_ws(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool is_hex(char ch) noexcept {
    return (ch >= '0' && ch <= '9') ||
           (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F');
}

bool is_digit(char ch) noexcept {
    return ch >= '0' && ch <= '9';
}

uint32_t hex_val(char ch) noexcept {
    if (ch >= '0' && ch <= '9') return static_cast<uint32_t>(ch - '0');
    if (ch >= 'a' && ch <= 'f') return static_cast<uint32_t>(ch - 'a' + 10);
    return static_cast<uint32_t>(ch - 'A' + 10);
}

void append_utf8(std::string & out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string json_quote(std::string_view sv) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    std::size_t run_start = 0;
    for (std::size_t i = 0; i < sv.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(sv[i]);
        if (ch >= 0x20u && ch != '"' && ch != '\\') {
            continue;
        }
        if (i > run_start) {
            out.append(sv.data() + run_start, i - run_start);
        }
        switch (ch) {
            case '"': out.append("\\\"", 2); break;
            case '\\': out.append("\\\\", 2); break;
            case '\b': out.append("\\b", 2); break;
            case '\f': out.append("\\f", 2); break;
            case '\n': out.append("\\n", 2); break;
            case '\r': out.append("\\r", 2); break;
            case '\t': out.append("\\t", 2); break;
            default: {
                const char esc[6] = {'\\', 'u', '0', '0', kHex[ch >> 4], kHex[ch & 0x0Fu]};
                out.append(esc, 6);
                break;
            }
        }
        run_start = i + 1;
    }
    if (run_start < sv.size()) {
        out.append(sv.data() + run_start, sv.size() - run_start);
    }
    out.push_back('"');
    return out;
}

// Stack-backed key uniqueness tracker; zero heap allocations for <=16 unescaped keys,
// and zero per-key string copies even when spilling to hash set for unescaped keys.
class SmallKeySet {
public:
    bool insert_unescaped(std::string_view key) {
        if (!overflow_.has_value()) {
            for (std::size_t i = 0; i < count_; ++i) {
                if (stack_[i] == key) return false;
            }
            if (count_ < stack_.size()) {
                stack_[count_++] = key;
                return true;
            }
            spill_to_heap();
        }
        return overflow_->emplace(key).second;
    }

    bool insert_decoded(std::string && key) {
        if (!overflow_.has_value()) {
            spill_to_heap();
        }
        if (overflow_->find(key) != overflow_->end()) {
            return false;
        }
        decoded_backing_.push_back(std::move(key));
        overflow_->emplace(decoded_backing_.back());
        return true;
    }

private:
    void spill_to_heap() {
        overflow_.emplace();
        overflow_->reserve(count_ + 16);
        for (std::size_t i = 0; i < count_; ++i) {
            overflow_->emplace(stack_[i]);
        }
    }

    std::array<std::string_view, 16> stack_{};
    std::size_t count_ = 0;
    std::optional<std::unordered_set<std::string_view>> overflow_;
    std::deque<std::string> decoded_backing_;
};

// Parses a JSON string token with strict RFC 8259 & UTF-16 surrogate validation.
// Avoids heap allocation when `decoded == nullptr` and `out_unescaped` is sufficient.
bool parse_json_string(
    std::string_view src,
    std::size_t & pos,
    std::string * decoded,
    std::string_view * out_unescaped = nullptr,
    std::size_t * out_token_start = nullptr,
    std::size_t * out_token_end = nullptr
) {
    if (pos >= src.size() || src[pos] != '"') return false;
    const std::size_t start = pos;
    ++pos;
    if (decoded) decoded->clear();

    // Fast path: scan unescaped ASCII/UTF-8 bytes until quote, backslash, or control char.
    const char * data = src.data();
    const std::size_t len = src.size();
    while (pos < len) {
        const unsigned char ch = static_cast<unsigned char>(data[pos]);
        if (ch >= 0x20u && ch != '"' && ch != '\\') {
            ++pos;
            continue;
        }
        if (ch == '"') {
            const std::size_t end = ++pos;
            if (out_token_start) *out_token_start = start;
            if (out_token_end) *out_token_end = end;
            if (out_unescaped) {
                *out_unescaped = src.substr(start + 1, end - start - 2);
            }
            return true;
        }
        if (ch < 0x20u) {
            return false;
        }
        // Hit '\\' -> switch to escape-aware loop.
        if (decoded && pos > start + 1) {
            decoded->reserve(std::min<std::size_t>(len - start, 256));
            decoded->append(data + start + 1, pos - (start + 1));
        }
        break;
    }

    while (pos < len) {
        const unsigned char ch = static_cast<unsigned char>(data[pos]);
        if (ch == '"') {
            const std::size_t end = ++pos;
            if (out_token_start) *out_token_start = start;
            if (out_token_end) *out_token_end = end;
            if (out_unescaped) {
                *out_unescaped = std::string_view{};
            }
            return true;
        }
        if (ch < 0x20u) {
            return false;
        }
        if (ch == '\\') {
            ++pos;
            if (pos >= len) return false;
            const char esc = data[pos++];
            switch (esc) {
                case '"': if (decoded) decoded->push_back('"'); break;
                case '\\': if (decoded) decoded->push_back('\\'); break;
                case '/': if (decoded) decoded->push_back('/'); break;
                case 'b': if (decoded) decoded->push_back('\b'); break;
                case 'f': if (decoded) decoded->push_back('\f'); break;
                case 'n': if (decoded) decoded->push_back('\n'); break;
                case 'r': if (decoded) decoded->push_back('\r'); break;
                case 't': if (decoded) decoded->push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > len) return false;
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (!is_hex(data[pos + i])) return false;
                        cp = (cp << 4) | hex_val(data[pos + i]);
                    }
                    pos += 4;
                    // Strict UTF-16 surrogate pair validation.
                    if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        return false;
                    }
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos + 6 > len || data[pos] != '\\' || data[pos + 1] != 'u') {
                            return false;
                        }
                        uint32_t low = 0;
                        for (int i = 0; i < 4; ++i) {
                            if (!is_hex(data[pos + 2 + i])) return false;
                            low = (low << 4) | hex_val(data[pos + 2 + i]);
                        }
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            return false;
                        }
                        pos += 6;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                    if (decoded) {
                        append_utf8(*decoded, cp);
                    }
                    break;
                }
                default:
                    return false;
            }
        } else {
            const std::size_t run = pos++;
            while (pos < len) {
                const unsigned char c2 = static_cast<unsigned char>(data[pos]);
                if (c2 < 0x20u || c2 == '"' || c2 == '\\') break;
                ++pos;
            }
            if (decoded) {
                decoded->append(data + run, pos - run);
            }
        }
    }
    return false;
}

class StrictJsonMinifier {
public:
    explicit StrictJsonMinifier(std::string_view src, bool emit = true) noexcept
        : src_(src), emit_(emit) {}

    std::optional<std::string> run() {
        skip_ws();
        if (pos_ >= src_.size() || (src_[pos_] != '{' && src_[pos_] != '[')) {
            return std::nullopt;
        }
        if (emit_) {
            out_.reserve(src_.size());
        }
        if (!parse_value(0)) {
            return std::nullopt;
        }
        skip_ws();
        if (pos_ != src_.size()) {
            return std::nullopt;
        }
        return std::move(out_);
    }

    bool validate_only() {
        skip_ws();
        if (pos_ >= src_.size() || (src_[pos_] != '{' && src_[pos_] != '[')) {
            return false;
        }
        if (!parse_value(0)) {
            return false;
        }
        skip_ws();
        return pos_ == src_.size();
    }

private:
    void skip_ws() noexcept {
        while (pos_ < src_.size() && is_ws(src_[pos_])) {
            ++pos_;
        }
    }

    bool parse_value(int depth) {
        if (depth > kMaxJsonDepth || pos_ >= src_.size()) {
            return false;
        }
        const char ch = src_[pos_];
        if (ch == '{') return parse_object(depth + 1);
        if (ch == '[') return parse_array(depth + 1);
        if (ch == '"') return copy_string();
        if (ch == 't') return match_literal("true");
        if (ch == 'f') return match_literal("false");
        if (ch == 'n') return match_literal("null");
        if (ch == '-' || is_digit(ch)) return parse_number();
        return false;
    }

    bool match_literal(std::string_view lit) {
        if (src_.substr(pos_, lit.size()) != lit) {
            return false;
        }
        if (emit_) out_.append(lit);
        pos_ += lit.size();
        return true;
    }

    bool parse_number() {
        const std::size_t start = pos_;
        if (src_[pos_] == '-') {
            ++pos_;
            if (pos_ >= src_.size()) return false;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && is_digit(src_[pos_])) {
                ++pos_;
            }
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) return false;
            while (pos_ < src_.size() && is_digit(src_[pos_])) {
                ++pos_;
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) return false;
            while (pos_ < src_.size() && is_digit(src_[pos_])) {
                ++pos_;
            }
        }
        if (emit_) out_.append(src_.substr(start, pos_ - start));
        return true;
    }

    bool copy_string() {
        std::size_t start = 0;
        std::size_t end = 0;
        if (!parse_json_string(src_, pos_, nullptr, nullptr, &start, &end)) {
            return false;
        }
        if (emit_) out_.append(src_.substr(start, end - start));
        return true;
    }

    bool parse_object(int depth) {
        if (pos_ >= src_.size() || src_[pos_] != '{') return false;
        if (emit_) out_.push_back('{');
        ++pos_;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            if (emit_) out_.push_back('}');
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string decoded_key;
        while (true) {
            skip_ws();
            std::string_view unescaped;
            std::size_t kstart = 0;
            std::size_t kend = 0;
            if (!parse_json_string(src_, pos_, &decoded_key, &unescaped, &kstart, &kend)) {
                return false;
            }
            const bool unique = (unescaped.data() != nullptr)
                                    ? keys.insert_unescaped(unescaped)
                                    : keys.insert_decoded(std::move(decoded_key));
            if (!unique) return false;
            if (emit_) out_.append(src_.substr(kstart, kend - kstart));

            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            if (emit_) out_.push_back(':');
            ++pos_;
            skip_ws();
            if (!parse_value(depth)) return false;
            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                if (emit_) out_.push_back('}');
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            if (emit_) out_.push_back(',');
            ++pos_;
        }
    }

    bool parse_array(int depth) {
        if (pos_ >= src_.size() || src_[pos_] != '[') return false;
        if (emit_) out_.push_back('[');
        ++pos_;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            if (emit_) out_.push_back(']');
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            if (!parse_value(depth)) return false;
            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                if (emit_) out_.push_back(']');
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            if (emit_) out_.push_back(',');
            ++pos_;
        }
    }

    std::string_view src_;
    bool emit_ = true;
    std::size_t pos_ = 0;
    std::string out_;
};

bool is_strict_json(std::string_view input) {
    std::size_t first = 0;
    while (first < input.size() && is_ws(input[first])) {
        ++first;
    }
    if (first >= input.size() || (input[first] != '{' && input[first] != '[')) {
        return false;
    }
    StrictJsonMinifier validator(input, false);
    return validator.validate_only();
}

struct Span {
    std::size_t start = 0;
    std::size_t end = 0;
};

// Zero-copy string view into request JSON when unescaped; falls back to owned buffer when escaped.
struct JsonStr {
    std::string_view sv;
    std::string owned;

    [[nodiscard]] std::string_view view() const noexcept {
        return owned.empty() ? sv : std::string_view(owned);
    }
    [[nodiscard]] bool empty() const noexcept { return view().empty(); }
};

std::string_view decode_string_token(
    std::string_view src,
    Span token,
    bool has_escape,
    std::string & owned_out
) {
    if (!has_escape) {
        owned_out.clear();
        return src.substr(token.start + 1, token.end - token.start - 2);
    }
    std::size_t pos = token.start;
    (void)parse_json_string(src, pos, &owned_out);
    return owned_out;
}

struct ToolCallInfo {
    JsonStr id;
    JsonStr type;
    JsonStr function_name;
    bool has_arguments_string = false;
    bool arguments_has_escape = false;
    Span arguments_token{};
};

struct MessageInfo {
    bool is_object = false;
    JsonStr role;
    bool has_tool_call_id = false;
    JsonStr tool_call_id;
    bool has_content_string = false;
    bool content_has_escape = false;
    Span content_token{};
    bool has_tool_calls = false;
    bool tool_calls_valid = true;
    std::vector<ToolCallInfo> tool_calls;
};

struct ToolDefInfo {
    Span raw_span{};
    JsonStr name;
};

struct ScanOptions {
    bool need_messages = false;
    bool need_tools = false;
    bool need_tools_nonempty = false;
};

struct ParsedRequest {
    bool valid = false;
    Span root_object{};
    bool root_empty = false;
    bool has_cache_prompt = false;
    bool has_id_slot = false;
    Span id_slot_value{};
    bool has_chat_template_kwargs = false;
    bool has_response_format = false;
    Span response_format_value{};
    bool has_temperature = false;
    bool has_top_p = false;
    bool has_min_p = false;
    bool has_repeat_penalty = false;
    bool has_messages = false;
    bool messages_is_array = false;
    std::vector<MessageInfo> messages;
    bool has_tools = false;
    bool tools_is_array = false;
    bool tools_nonempty = false;
    Span tools_array{};
    std::vector<ToolDefInfo> tools;
};

struct Patch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

class RequestScanner {
public:
    explicit RequestScanner(std::string_view src, ScanOptions opts = {}) noexcept
        : src_(src), opts_(opts) {}

    ParsedRequest scan() {
        ParsedRequest req;
        skip_ws();
        if (pos_ >= src_.size() || src_[pos_] != '{') {
            return req;
        }
        if (!scan_root(req)) {
            req.valid = false;
            return req;
        }
        skip_ws();
        if (pos_ != src_.size()) {
            req.valid = false;
            return req;
        }
        req.valid = true;
        return req;
    }

private:
    void skip_ws() noexcept {
        while (pos_ < src_.size() && is_ws(src_[pos_])) {
            ++pos_;
        }
    }

    bool parse_key(SmallKeySet & keys, std::string_view & view_out, std::string & tmp_decoded) {
        std::string_view unescaped;
        if (!parse_json_string(src_, pos_, &tmp_decoded, &unescaped)) {
            return false;
        }
        if (unescaped.data() != nullptr) {
            if (!keys.insert_unescaped(unescaped)) return false;
            view_out = unescaped;
        } else {
            key_scratch_ = tmp_decoded;
            if (!keys.insert_decoded(std::move(tmp_decoded))) return false;
            view_out = key_scratch_;
        }
        return true;
    }

    bool parse_json_str(JsonStr & out) {
        std::string_view unescaped;
        if (!parse_json_string(src_, pos_, &out.owned, &unescaped)) {
            return false;
        }
        if (unescaped.data() != nullptr) {
            out.owned.clear();
            out.sv = unescaped;
        } else {
            out.sv = std::string_view{};
        }
        return true;
    }

    bool scan_string_token(Span & raw_span, bool & has_escape) {
        std::size_t start = 0;
        std::size_t end = 0;
        std::string_view unescaped;
        if (!parse_json_string(src_, pos_, nullptr, &unescaped, &start, &end)) {
            return false;
        }
        raw_span = {start, end};
        has_escape = (unescaped.data() == nullptr);
        return true;
    }

    bool skip_number() {
        if (src_[pos_] == '-') {
            ++pos_;
            if (pos_ >= src_.size()) return false;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && is_digit(src_[pos_])) ++pos_;
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) return false;
            while (pos_ < src_.size() && is_digit(src_[pos_])) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !is_digit(src_[pos_])) return false;
            while (pos_ < src_.size() && is_digit(src_[pos_])) ++pos_;
        }
        return true;
    }

    bool skip_literal(std::string_view lit) {
        if (src_.substr(pos_, lit.size()) != lit) return false;
        pos_ += lit.size();
        return true;
    }

    bool skip_value(int depth) {
        if (depth > kMaxJsonDepth || pos_ >= src_.size()) return false;
        const char ch = src_[pos_];
        if (ch == '"') return parse_json_string(src_, pos_, nullptr);
        if (ch == 't') return skip_literal("true");
        if (ch == 'f') return skip_literal("false");
        if (ch == 'n') return skip_literal("null");
        if (ch == '-' || is_digit(ch)) return skip_number();
        if (ch == '[') {
            ++pos_;
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                skip_ws();
                if (!skip_value(depth + 1)) return false;
                skip_ws();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        if (ch == '{') {
            ++pos_;
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            SmallKeySet keys;
            std::string_view kv;
            std::string tmp;
            while (true) {
                skip_ws();
                if (!parse_key(keys, kv, tmp)) return false;
                skip_ws();
                if (pos_ >= src_.size() || src_[pos_] != ':') return false;
                ++pos_;
                skip_ws();
                if (!skip_value(depth + 1)) return false;
                skip_ws();
                if (pos_ >= src_.size()) return false;
                if (src_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                if (src_[pos_] != ',') return false;
                ++pos_;
            }
        }
        return false;
    }

    bool scan_root(ParsedRequest & req) {
        req.root_object.start = pos_;
        ++pos_;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            req.root_object.end = pos_;
            req.root_empty = true;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "messages") {
                req.has_messages = true;
                if (opts_.need_messages && pos_ < src_.size() && src_[pos_] == '[') {
                    req.messages_is_array = true;
                    if (!scan_messages(req.messages)) return false;
                } else {
                    if (!skip_value(1)) return false;
                }
            } else if (key == "tools") {
                req.has_tools = true;
                if (pos_ < src_.size() && src_[pos_] == '[') {
                    req.tools_is_array = true;
                    if (opts_.need_tools) {
                        if (!scan_tools(req.tools_array, req.tools)) return false;
                        req.tools_nonempty = !req.tools.empty();
                    } else if (opts_.need_tools_nonempty) {
                        const std::size_t arr_start = pos_;
                        ++pos_;
                        skip_ws();
                        req.tools_nonempty = (pos_ < src_.size() && src_[pos_] != ']');
                        pos_ = arr_start;
                        if (!skip_value(1)) return false;
                    } else {
                        if (!skip_value(1)) return false;
                    }
                } else {
                    if (!skip_value(1)) return false;
                }
            } else if (key == "cache_prompt") {
                req.has_cache_prompt = true;
                if (!skip_value(1)) return false;
            } else if (key == "id_slot") {
                req.has_id_slot = true;
                req.id_slot_value.start = pos_;
                if (!skip_value(1)) return false;
                req.id_slot_value.end = pos_;
            } else if (key == "chat_template_kwargs") {
                req.has_chat_template_kwargs = true;
                if (!skip_value(1)) return false;
            } else if (key == "response_format") {
                req.has_response_format = true;
                req.response_format_value.start = pos_;
                if (!skip_value(1)) return false;
                req.response_format_value.end = pos_;
            } else if (key == "temperature") {
                req.has_temperature = true;
                if (!skip_value(1)) return false;
            } else if (key == "top_p") {
                req.has_top_p = true;
                if (!skip_value(1)) return false;
            } else if (key == "min_p") {
                req.has_min_p = true;
                if (!skip_value(1)) return false;
            } else if (key == "repeat_penalty") {
                req.has_repeat_penalty = true;
                if (!skip_value(1)) return false;
            } else {
                if (!skip_value(1)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                req.root_object.end = pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_messages(std::vector<MessageInfo> & messages) {
        ++pos_; // '['
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        messages.reserve(16);
        while (true) {
            skip_ws();
            MessageInfo msg;
            if (pos_ < src_.size() && src_[pos_] == '{') {
                msg.is_object = true;
                if (!scan_message_object(msg)) return false;
            } else {
                if (!skip_value(2)) return false;
            }
            messages.push_back(std::move(msg));
            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_message_object(MessageInfo & msg) {
        ++pos_; // '{'
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "role" && pos_ < src_.size() && src_[pos_] == '"') {
                if (!parse_json_str(msg.role)) return false;
            } else if (key == "tool_call_id" && pos_ < src_.size() && src_[pos_] == '"') {
                msg.has_tool_call_id = true;
                if (!parse_json_str(msg.tool_call_id)) return false;
            } else if (key == "content" && pos_ < src_.size() && src_[pos_] == '"') {
                msg.has_content_string = true;
                if (!scan_string_token(msg.content_token, msg.content_has_escape)) return false;
            } else if (key == "tool_calls") {
                if (pos_ < src_.size() && src_[pos_] == '[') {
                    msg.has_tool_calls = true;
                    if (!scan_tool_calls(msg)) return false;
                } else if (pos_ < src_.size() && src_[pos_] == 'n' && skip_literal("null")) {
                    msg.has_tool_calls = false;
                    msg.tool_calls_valid = true;
                } else {
                    msg.has_tool_calls = true;
                    msg.tool_calls_valid = false;
                    if (!skip_value(3)) return false;
                }
            } else {
                if (!skip_value(3)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_tool_calls(MessageInfo & msg) {
        ++pos_; // '['
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            skip_ws();
            if (pos_ < src_.size() && src_[pos_] == '{') {
                ToolCallInfo tc;
                if (!scan_tool_call_object(tc)) return false;
                msg.tool_calls.push_back(std::move(tc));
            } else {
                msg.tool_calls_valid = false;
                if (!skip_value(4)) return false;
            }
            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_tool_call_object(ToolCallInfo & tc) {
        ++pos_; // '{'
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "id" && pos_ < src_.size() && src_[pos_] == '"') {
                if (!parse_json_str(tc.id)) return false;
            } else if (key == "type" && pos_ < src_.size() && src_[pos_] == '"') {
                if (!parse_json_str(tc.type)) return false;
            } else if (key == "function" && pos_ < src_.size() && src_[pos_] == '{') {
                if (!scan_function_object(tc)) return false;
            } else {
                if (!skip_value(5)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_function_object(ToolCallInfo & tc) {
        ++pos_; // '{'
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "name" && pos_ < src_.size() && src_[pos_] == '"') {
                if (!parse_json_str(tc.function_name)) return false;
            } else if (key == "arguments" && pos_ < src_.size() && src_[pos_] == '"') {
                tc.has_arguments_string = true;
                if (!scan_string_token(tc.arguments_token, tc.arguments_has_escape)) return false;
            } else {
                if (!skip_value(6)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_tools(Span & array_span, std::vector<ToolDefInfo> & tools) {
        array_span.start = pos_;
        ++pos_; // '['
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            array_span.end = pos_;
            return true;
        }
        tools.reserve(16);
        while (true) {
            skip_ws();
            ToolDefInfo info;
            info.raw_span.start = pos_;
            if (pos_ < src_.size() && src_[pos_] == '{') {
                if (!scan_tool_def(info)) return false;
            } else {
                if (!skip_value(2)) return false;
            }
            info.raw_span.end = pos_;
            tools.push_back(std::move(info));

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                ++pos_;
                array_span.end = pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_tool_def(ToolDefInfo & info) {
        ++pos_; // '{'
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "name" && pos_ < src_.size() && src_[pos_] == '"' && info.name.empty()) {
                if (!parse_json_str(info.name)) return false;
            } else if (key == "function" && pos_ < src_.size() && src_[pos_] == '{') {
                if (!scan_tool_def_function(info.name)) return false;
            } else {
                if (!skip_value(3)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool scan_tool_def_function(JsonStr & out_name) {
        ++pos_; // '{'
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        SmallKeySet keys;
        std::string_view key;
        std::string tmp;
        while (true) {
            skip_ws();
            if (!parse_key(keys, key, tmp)) return false;
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            skip_ws();

            if (key == "name" && pos_ < src_.size() && src_[pos_] == '"') {
                if (!parse_json_str(out_name)) return false;
            } else {
                if (!skip_value(4)) return false;
            }

            skip_ws();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    std::string_view src_;
    ScanOptions opts_;
    std::size_t pos_ = 0;
    std::string key_scratch_;
};

struct DedupKey {
    std::string_view tool_name;
    std::string_view content;

    bool operator==(const DedupKey & other) const noexcept {
        return tool_name == other.tool_name && content == other.content;
    }
};

struct DedupKeyHash {
    std::size_t operator()(const DedupKey & k) const noexcept {
        const std::size_t h1 = std::hash<std::string_view>{}(k.tool_name);
        const std::size_t h2 = std::hash<std::string_view>{}(k.content);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

std::string_view utf8_prefix_safe(std::string_view sv, std::size_t max_bytes) noexcept {
    if (sv.size() <= max_bytes) return sv;
    std::size_t end = max_bytes;
    // Back up over UTF-8 continuation bytes (10xxxxxx).
    while (end > 0 && (static_cast<unsigned char>(sv[end]) & 0xC0u) == 0x80u) {
        --end;
    }
    return sv.substr(0, end);
}

std::string_view utf8_suffix_safe(std::string_view sv, std::size_t max_bytes) noexcept {
    if (sv.size() <= max_bytes) return sv;
    std::size_t start = sv.size() - max_bytes;
    // Advance past UTF-8 continuation bytes (10xxxxxx) to a codepoint boundary.
    while (start < sv.size() && (static_cast<unsigned char>(sv[start]) & 0xC0u) == 0x80u) {
        ++start;
    }
    return sv.substr(start);
}

bool is_salient_json_key(std::string_view key) noexcept {
    static constexpr std::string_view kSalientKeys[] = {
        "error", "err", "status", "code", "id", "path",
        "port", "result", "exit_code", "reason", "warning",
    };
    for (std::string_view candidate : kSalientKeys) {
        if (key == candidate) return true;
    }
    return false;
}

std::vector<std::string> extract_salient_facts(
    std::string_view middle,
    std::string_view head,
    std::string_view tail
) {
    constexpr std::size_t kMaxScanBytes = 32768;
    constexpr std::size_t kMaxFacts = 6;
    constexpr std::size_t kMaxFactTotalBytes = 220;
    const std::string_view slice = middle.substr(0, std::min(middle.size(), kMaxScanBytes));

    std::vector<std::string> facts;
    std::size_t total_bytes = 0;

    auto try_add = [&](std::string fact, std::string_view probe) {
        if (facts.size() >= kMaxFacts || fact.empty()) return false;
        if (total_bytes + fact.size() > kMaxFactTotalBytes) return false;
        if ((!probe.empty() &&
             (head.find(probe) != std::string_view::npos || tail.find(probe) != std::string_view::npos)) ||
            head.find(fact) != std::string_view::npos || tail.find(fact) != std::string_view::npos) {
            return false;
        }
        for (const auto & existing : facts) {
            if (existing == fact) return false;
        }
        total_bytes += fact.size();
        facts.push_back(std::move(fact));
        return true;
    };

    // Pass 1: Compact JSON key=value facts for high-signal keys dropped in the pruned middle.
    for (std::size_t i = 0; i < slice.size() && facts.size() < kMaxFacts;) {
        if (slice[i] != '"') {
            ++i;
            continue;
        }
        const std::size_t key_start = i + 1;
        std::size_t key_end = key_start;
        while (key_end < slice.size() && key_end - key_start <= 16 &&
               slice[key_end] != '"' && slice[key_end] != '\\') {
            ++key_end;
        }
        if (key_end >= slice.size() || slice[key_end] != '"') {
            i = key_start;
            continue;
        }
        const std::string_view key = slice.substr(key_start, key_end - key_start);
        std::size_t p = key_end + 1;
        while (p < slice.size() && (slice[p] == ' ' || slice[p] == '\t' || slice[p] == '\n' || slice[p] == '\r')) {
            ++p;
        }
        if (p < slice.size() && slice[p] == ':' && is_salient_json_key(key)) {
            ++p;
            while (p < slice.size() && (slice[p] == ' ' || slice[p] == '\t' || slice[p] == '\n' || slice[p] == '\r')) {
                ++p;
            }
            if (p < slice.size() && slice[p] == '"') {
                const std::size_t vs = p + 1;
                std::size_t ve = vs;
                while (ve < slice.size() && ve - vs < 64 && slice[ve] != '"') {
                    if (slice[ve] == '\\') {
                        if (ve + 1 >= slice.size()) break;
                        ve += 2;
                        continue;
                    }
                    ++ve;
                }
                const std::string_view raw_val = utf8_prefix_safe(slice.substr(vs, ve - vs), 48);
                if (!raw_val.empty()) {
                    try_add(std::string(key) + "=" + std::string(raw_val), raw_val);
                }
                i = ve + 1;
                continue;
            }
            if (p < slice.size() &&
                (std::isdigit(static_cast<unsigned char>(slice[p])) || slice[p] == '-' ||
                 slice.substr(p, 4) == "true" || slice.substr(p, 5) == "false")) {
                const std::size_t vs = p;
                std::size_t ve = vs;
                while (ve < slice.size() && ve - vs < 24 &&
                       (std::isalnum(static_cast<unsigned char>(slice[ve])) ||
                        slice[ve] == '.' || slice[ve] == '-' || slice[ve] == '_')) {
                    ++ve;
                }
                const std::string_view val = slice.substr(vs, ve - vs);
                if (!val.empty()) {
                    try_add(std::string(key) + "=" + std::string(val), val);
                }
                i = ve;
                continue;
            }
        }
        i = key_end + 1;
    }

    // Pass 2: Structured uppercase codes/IDs (e.g. ERR_TIMEOUT, TX-9821) dropped in the middle.
    auto is_code_char = [](unsigned char c) noexcept {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    };
    for (std::size_t i = 0; i < slice.size() && facts.size() < kMaxFacts;) {
        const unsigned char ch = static_cast<unsigned char>(slice[i]);
        if (ch < 'A' || ch > 'Z' ||
            (i > 0 && std::isalnum(static_cast<unsigned char>(slice[i - 1])))) {
            ++i;
            continue;
        }
        std::size_t end = i;
        std::size_t upper_count = 0;
        bool has_sep = false;
        while (end < slice.size() && end - i <= 40 && is_code_char(static_cast<unsigned char>(slice[end]))) {
            const char c = slice[end];
            if (c >= 'A' && c <= 'Z') ++upper_count;
            if (c == '_' || c == '-') has_sep = true;
            ++end;
        }
        const std::string_view tok = slice.substr(i, end - i);
        if (has_sep && upper_count >= 2 && tok.size() >= 5 && tok.size() <= 40 &&
            tok.back() != '_' && tok.back() != '-') {
            try_add(std::string(tok), tok);
        }
        i = (end > i) ? end : (i + 1);
    }

    return facts;
}

std::string normalize_plain_text_whitespace(std::string_view text) {
    std::string out;
    out.reserve(text.size());

    bool in_fence = false;
    std::string fence_marker;
    int blank_run = 0;
    bool wrote_any = false;

    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const bool has_nl = (nl != std::string_view::npos);
        std::string_view line = has_nl ? text.substr(pos, nl - pos) : text.substr(pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        std::string_view trimmed_left = line;
        while (!trimmed_left.empty() && (trimmed_left.front() == ' ' || trimmed_left.front() == '\t')) {
            trimmed_left.remove_prefix(1);
        }

        bool toggled_fence = false;
        if (trimmed_left.rfind("```", 0) == 0 || trimmed_left.rfind("~~~", 0) == 0) {
            const char m = trimmed_left.front();
            std::size_t count = 0;
            while (count < trimmed_left.size() && trimmed_left[count] == m) ++count;
            if (!in_fence) {
                in_fence = true;
                fence_marker.assign(count, m);
                toggled_fence = true;
            } else if (m == fence_marker.front() && count >= fence_marker.size()) {
                in_fence = false;
                fence_marker.clear();
                toggled_fence = true;
            }
        }

        if (in_fence || toggled_fence) {
            if (wrote_any) out.push_back('\n');
            out.append(line);
            wrote_any = true;
            blank_run = 0;
        } else {
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
                line.remove_suffix(1);
            }
            if (line.empty()) {
                if (wrote_any && blank_run < 1) {
                    out.push_back('\n');
                    ++blank_run;
                }
            } else {
                if (wrote_any) out.push_back('\n');
                out.append(line);
                wrote_any = true;
                blank_run = 0;
            }
        }

        if (!has_nl) break;
        pos = nl + 1;
        if (pos == text.size()) {
            // Trailing newline on input.
            break;
        }
    }
    return out;
}

std::uint64_t prune_schema_object(nlohmann::ordered_json & node, std::string_view parent_key) {
    std::uint64_t pruned = 0;
    if (node.is_object()) {
        std::vector<std::string> to_erase;
        for (auto it = node.begin(); it != node.end(); ++it) {
            const std::string & k = it.key();
            if (parent_key != "properties") {
                if (k == "$schema") {
                    to_erase.push_back(k);
                    continue;
                }
                if ((k == "description" || k == "title") &&
                    it.value().is_string() && it.value().get_ref<const std::string &>().empty()) {
                    to_erase.push_back(k);
                    continue;
                }
                if (k == "additionalProperties" && it.value().is_boolean() && it.value().get<bool>()) {
                    to_erase.push_back(k);
                    continue;
                }
            }
            pruned += prune_schema_object(it.value(), k);
        }
        for (const auto & k : to_erase) {
            node.erase(k);
            ++pruned;
        }
    } else if (node.is_array()) {
        for (auto & elem : node) {
            pruned += prune_schema_object(elem, "");
        }
    }
    return pruned;
}

std::string apply_patches(std::string_view src, std::vector<Patch> & patches) {
    std::sort(patches.begin(), patches.end(), [](const Patch & a, const Patch & b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end < b.end;
    });
    // Skip the same overlapping edits as the write pass.
    std::size_t cursor = 0;
    std::size_t final_size = src.size();
    for (const auto & p : patches) {
        if (p.start < cursor) continue;
        final_size -= p.end - p.start;
        final_size += p.replacement.size();
        cursor = p.end;
    }
    std::string out;
    out.reserve(final_size);
    cursor = 0;
    for (const auto & p : patches) {
        if (p.start < cursor) {
            continue;
        }
        out.append(src.substr(cursor, p.start - cursor));
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(src.substr(cursor));
    return out;
}

}  // namespace

RequestOptimizer::RequestOptimizer(OptimizationConfig config) : config_(std::move(config)) {}

std::optional<std::string> RequestOptimizer::minify_strict_json(std::string_view input) {
    std::size_t first = 0;
    while (first < input.size() && is_ws(input[first])) {
        ++first;
    }
    if (first >= input.size() || (input[first] != '{' && input[first] != '[')) {
        return std::nullopt;
    }
    StrictJsonMinifier minifier(input);
    return minifier.run();
}

OptimizationResult RequestOptimizer::optimize(
    std::string_view request_json,
    std::optional<std::int32_t> slot_override,
    std::optional<ReasoningControl> reasoning_override,
    std::optional<SamplingProfile> profile_override
) const {
    const auto started = std::chrono::steady_clock::now();
    OptimizationResult result;
    result.stats.bytes_in = request_json.size();

    const std::optional<std::int32_t> effective_slot =
        (slot_override.has_value() && *slot_override >= 0)
            ? slot_override
            : ((config_.default_slot_id.has_value() && *config_.default_slot_id >= 0)
                   ? config_.default_slot_id
                   : std::nullopt);
    const ReasoningControl effective_reasoning =
        (reasoning_override.has_value() && *reasoning_override != ReasoningControl::Unset)
            ? *reasoning_override
            : config_.default_reasoning;
    const SamplingProfile effective_profile =
        (profile_override.has_value() && *profile_override != SamplingProfile::Unset)
            ? *profile_override
            : config_.sampling_profile;

    if (!config_.any_enabled() && !effective_slot.has_value() &&
        effective_reasoning == ReasoningControl::Unset &&
        effective_profile == SamplingProfile::Unset) {
        result.body.assign(request_json);
        result.stats.bytes_out = result.body.size();
        const auto elapsed = std::chrono::steady_clock::now() - started;
        result.stats.duration_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
        return result;
    }

    ScanOptions scan_opts;
    scan_opts.need_messages =
        config_.compact_all_tool_json || !config_.compact_tools.empty() ||
        config_.compact_tool_arguments || config_.deduplicate_tool_outputs ||
        config_.prune_old_tool_outputs || config_.normalize_text_whitespace;
    scan_opts.need_tools =
        config_.compact_tool_schemas || config_.sort_tools_canonically ||
        config_.prune_redundant_schema_fields;
    scan_opts.need_tools_nonempty = (effective_profile != SamplingProfile::Unset);

    RequestScanner scanner(request_json, scan_opts);
    const ParsedRequest req = scanner.scan();
    if (!req.valid) {
        result.body.assign(request_json);
        result.stats.bytes_out = result.body.size();
        const auto elapsed = std::chrono::steady_clock::now() - started;
        result.stats.duration_us = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
        return result;
    }

    std::vector<Patch> patches;
    patches.reserve(8);

    // 1. Messages pass: tool compaction, deduplication, old-output pruning, and whitespace normalization.
    if (scan_opts.need_messages && req.has_messages && req.messages_is_array) {
        std::unordered_map<std::string_view, std::string_view> pending;
        std::unordered_set<std::string_view> replied;
        std::string decode_scratch;
        std::string tool_name_lookup;

        struct ToolEntry {
            std::size_t msg_index = 0;
            std::size_t turn_index = 0;
            std::string_view call_id;
            std::string_view tool_name;
            std::string_view effective_view;
            std::string effective_owned;
            Span token_span{};
            bool compacted = false;
            bool was_json = false;
            bool whitespace_normalized = false;

            [[nodiscard]] std::string_view content() const noexcept {
                return effective_owned.empty() ? effective_view : std::string_view(effective_owned);
            }
        };
        std::vector<ToolEntry> valid_tool_entries;
        std::vector<Patch> non_tool_patches;
        std::uint64_t non_tool_ws_count = 0;
        std::uint64_t arg_compacted_count = 0;
        std::size_t current_turn = 0;
        bool in_tool_turn = false;
        bool messages_chain_valid = true;

        for (std::size_t i = 0; i < req.messages.size(); ++i) {
            const auto & msg = req.messages[i];
            if (!msg.is_object) {
                messages_chain_valid = false;
                break;
            }
            const std::string_view role = msg.role.view();
            if (role != "tool") {
                pending.clear();
                replied.clear();
                in_tool_turn = false;

                if (config_.normalize_text_whitespace && role == "system" && msg.has_content_string) {
                    const std::string_view sys_content = decode_string_token(
                        request_json, msg.content_token, msg.content_has_escape, decode_scratch);
                    std::string norm = normalize_plain_text_whitespace(sys_content);
                    if (norm != sys_content && norm.size() < sys_content.size()) {
                        std::string quoted = json_quote(norm);
                        const std::size_t orig_len = msg.content_token.end - msg.content_token.start;
                        if (quoted.size() < orig_len) {
                            non_tool_patches.push_back({msg.content_token.start, msg.content_token.end, std::move(quoted)});
                            ++non_tool_ws_count;
                        }
                    }
                }

                if (role == "assistant" && msg.has_tool_calls) {
                    if (!msg.tool_calls_valid) {
                        messages_chain_valid = false;
                        break;
                    }
                    bool ok = true;
                    for (const auto & tc : msg.tool_calls) {
                        const std::string_view tc_id = tc.id.view();
                        const std::string_view tc_type = tc.type.view();
                        const std::string_view tc_fn = tc.function_name.view();
                        if (tc_type != "function" || tc_id.empty() || tc_fn.empty()) {
                            ok = false;
                            break;
                        }
                        if (!pending.emplace(tc_id, tc_fn).second) {
                            ok = false;
                            break;
                        }
                        if (config_.compact_tool_arguments && tc.has_arguments_string) {
                            const std::string_view args_decoded = decode_string_token(
                                request_json, tc.arguments_token, tc.arguments_has_escape, decode_scratch);
                            if (auto compact = minify_strict_json(args_decoded)) {
                                if (*compact != args_decoded && compact->size() < args_decoded.size()) {
                                    std::string quoted = json_quote(*compact);
                                    if (quoted.size() < (tc.arguments_token.end - tc.arguments_token.start)) {
                                        non_tool_patches.push_back({
                                            tc.arguments_token.start,
                                            tc.arguments_token.end,
                                            std::move(quoted),
                                        });
                                        ++arg_compacted_count;
                                    }
                                }
                            }
                        }
                    }
                    if (!ok) {
                        pending.clear();
                    }
                }
                continue;
            }

            const std::string_view call_id = msg.tool_call_id.view();
            if (!msg.has_tool_call_id || !replied.insert(call_id).second) {
                messages_chain_valid = false;
                break;
            }
            auto it = pending.find(call_id);
            if (it == pending.end()) {
                messages_chain_valid = false;
                break;
            }
            if (!in_tool_turn) {
                in_tool_turn = true;
                ++current_turn;
            }
            if (!msg.has_content_string) {
                continue;
            }

            const std::string_view tool_name = it->second;
            std::string eff_owned;
            std::string_view eff_view = decode_string_token(
                request_json, msg.content_token, msg.content_has_escape, eff_owned);
            if (msg.content_has_escape) {
                eff_view = std::string_view{};
            }
            auto cur_content = [&]() noexcept -> std::string_view {
                return eff_owned.empty() ? eff_view : std::string_view(eff_owned);
            };

            bool should_compact = config_.compact_all_tool_json;
            if (!should_compact && !config_.compact_tools.empty()) {
                tool_name_lookup.assign(tool_name);
                should_compact = config_.compact_tools.contains(tool_name_lookup);
            }

            bool compacted_this = false;
            bool is_json_content = false;
            if (should_compact) {
                const std::string_view orig_sv = cur_content();
                if (auto compact = minify_strict_json(orig_sv)) {
                    is_json_content = true;
                    if (*compact != orig_sv) {
                        eff_owned = std::move(*compact);
                        eff_view = std::string_view{};
                        compacted_this = true;
                    }
                }
            } else if (config_.normalize_text_whitespace) {
                // Zero-allocation check whether tool content is JSON so we don't mutate JSON whitespace.
                if (is_strict_json(cur_content())) {
                    is_json_content = true;
                }
            }

            bool ws_norm_this = false;
            if (config_.normalize_text_whitespace && !is_json_content) {
                const std::string_view cur_sv = cur_content();
                std::string norm = normalize_plain_text_whitespace(cur_sv);
                if (norm != cur_sv && norm.size() < cur_sv.size()) {
                    eff_owned = std::move(norm);
                    eff_view = std::string_view{};
                    ws_norm_this = true;
                }
            }

            valid_tool_entries.push_back({
                i,
                current_turn - 1,
                call_id,
                tool_name,
                eff_view,
                std::move(eff_owned),
                msg.content_token,
                compacted_this,
                is_json_content,
                ws_norm_this,
            });
        }

        if (messages_chain_valid) {
            for (auto & p : non_tool_patches) {
                patches.push_back(std::move(p));
            }
            result.stats.tool_arguments_compacted += arg_compacted_count;
            result.stats.whitespace_normalized += non_tool_ws_count;

            if (!valid_tool_entries.empty()) {
                constexpr std::size_t kNoTarget = static_cast<std::size_t>(-1);
                std::vector<std::size_t> dedup_target;
                if (config_.deduplicate_tool_outputs) {
                    dedup_target.assign(valid_tool_entries.size(), kNoTarget);
                    std::unordered_map<DedupKey, std::size_t, DedupKeyHash> newest_index;
                    newest_index.reserve(valid_tool_entries.size());
                    for (std::size_t rev = valid_tool_entries.size(); rev > 0; --rev) {
                        const std::size_t idx = rev - 1;
                        const auto & e = valid_tool_entries[idx];
                        const std::string_view content_sv = e.content();
                        if (content_sv.size() >= config_.dedup_min_bytes) {
                            auto [it_newest, inserted] = newest_index.try_emplace(
                                DedupKey{e.tool_name, content_sv}, idx);
                            if (!inserted) {
                                dedup_target[idx] = it_newest->second;
                            }
                        }
                    }
                }

                const std::size_t total_turns = current_turn;
                for (std::size_t idx = 0; idx < valid_tool_entries.size(); ++idx) {
                    const auto & e = valid_tool_entries[idx];
                    const std::string_view content_sv = e.content();
                    const std::size_t orig_token_len = e.token_span.end - e.token_span.start;
                    bool replaced = false;

                    if (config_.deduplicate_tool_outputs && dedup_target[idx] != kNoTarget) {
                        const std::string_view target_call_id =
                            valid_tool_entries[dedup_target[idx]].call_id;
                        std::string ref_json;
                        ref_json.reserve(32 + target_call_id.size() + e.tool_name.size());
                        ref_json.append("{\"_dedup_ref\":");
                        ref_json.append(json_quote(target_call_id));
                        ref_json.append(",\"tool\":");
                        ref_json.append(json_quote(e.tool_name));
                        ref_json.push_back('}');
                        std::string quoted_ref = json_quote(ref_json);
                        if (quoted_ref.size() < orig_token_len) {
                            patches.push_back({e.token_span.start, e.token_span.end, std::move(quoted_ref)});
                            ++result.stats.tool_outputs_deduplicated;
                            replaced = true;
                        }
                    }

                    if (!replaced && config_.prune_old_tool_outputs &&
                        e.turn_index + config_.keep_recent_tool_turns < total_turns &&
                        content_sv.size() >= config_.prune_min_bytes) {
                        const std::size_t preview_bytes = config_.prune_preview_bytes;
                        const std::string_view head = utf8_prefix_safe(content_sv, preview_bytes);
                        const std::string_view rem =
                            (content_sv.size() > head.size())
                                ? content_sv.substr(head.size())
                                : std::string_view{};
                        const std::string_view tail = utf8_suffix_safe(rem, preview_bytes);
                        const std::string_view middle =
                            (rem.size() > tail.size())
                                ? rem.substr(0, rem.size() - tail.size())
                                : std::string_view{};
                        const std::vector<std::string> facts =
                            middle.empty() ? std::vector<std::string>{} : extract_salient_facts(middle, head, tail);
                        std::string pruned_json;
                        pruned_json.reserve(96 + e.tool_name.size() + head.size() + tail.size());
                        pruned_json.append("{\"_pruned\":true,\"tool\":");
                        pruned_json.append(json_quote(e.tool_name));
                        pruned_json.append(",\"original_bytes\":");
                        pruned_json.append(std::to_string(content_sv.size()));
                        pruned_json.append(",\"head\":");
                        pruned_json.append(json_quote(head));
                        pruned_json.append(",\"tail\":");
                        pruned_json.append(json_quote(tail));
                        if (!facts.empty()) {
                            pruned_json.append(",\"facts\":[");
                            for (std::size_t fi = 0; fi < facts.size(); ++fi) {
                                if (fi > 0) pruned_json.push_back(',');
                                pruned_json.append(json_quote(facts[fi]));
                            }
                            pruned_json.push_back(']');
                        }
                        pruned_json.push_back('}');
                        std::string quoted_pruned = json_quote(pruned_json);
                        if (quoted_pruned.size() < orig_token_len) {
                            patches.push_back({e.token_span.start, e.token_span.end, std::move(quoted_pruned)});
                            ++result.stats.tool_outputs_pruned;
                            replaced = true;
                        }
                    }

                    if (!replaced && (e.compacted || e.whitespace_normalized)) {
                        std::string quoted_eff = json_quote(content_sv);
                        const std::string_view raw_orig =
                            request_json.substr(e.token_span.start, orig_token_len);
                        if (quoted_eff != raw_orig && quoted_eff.size() <= orig_token_len) {
                            patches.push_back({e.token_span.start, e.token_span.end, std::move(quoted_eff)});
                            if (e.compacted) ++result.stats.tool_outputs_compacted;
                            if (e.whitespace_normalized) ++result.stats.whitespace_normalized;
                        }
                    }
                }
            }
        }
    }

    // 2. Tools pass: redundant schema field pruning, lossless schema minification, and canonical sorting.
    if (scan_opts.need_tools && req.has_tools && req.tools_is_array && !req.tools.empty()) {
        struct ToolSlot {
            std::string_view name;
            std::string_view view;
            std::string owned;

            [[nodiscard]] std::string_view text() const noexcept {
                return owned.empty() ? view : std::string_view(owned);
            }
        };
        std::vector<ToolSlot> entries;
        entries.reserve(req.tools.size());
        bool any_schema_changed = false;

        for (const auto & t : req.tools) {
            const std::string_view raw =
                request_json.substr(t.raw_span.start, t.raw_span.end - t.raw_span.start);
            ToolSlot slot{t.name.view(), raw, {}};
            bool dumped_compact = false;

            if (config_.prune_redundant_schema_fields &&
                (raw.find("$schema") != std::string_view::npos ||
                 raw.find("additionalProperties") != std::string_view::npos ||
                 raw.find("\"\"") != std::string_view::npos)) {
                auto parsed_tool = nlohmann::ordered_json::parse(raw, nullptr, false);
                if (parsed_tool.is_object()) {
                    const std::uint64_t pruned = prune_schema_object(parsed_tool, "");
                    if (pruned > 0) {
                        std::string dumped = parsed_tool.dump();
                        if (dumped.size() < raw.size()) {
                            slot.owned = std::move(dumped);
                            any_schema_changed = true;
                            dumped_compact = true;
                            result.stats.schema_fields_pruned += pruned;
                        }
                    }
                }
            }

            if (config_.compact_tool_schemas && !dumped_compact) {
                const std::string_view cur = slot.text();
                if (auto mini = minify_strict_json(cur)) {
                    if (*mini != cur && mini->size() < cur.size()) {
                        slot.owned = std::move(*mini);
                        any_schema_changed = true;
                        ++result.stats.schemas_compacted;
                    }
                }
            }
            entries.push_back(std::move(slot));
        }

        std::vector<std::size_t> order;
        bool order_changed = false;
        if (config_.sort_tools_canonically && entries.size() > 1) {
            order.resize(entries.size());
            for (std::size_t i = 0; i < entries.size(); ++i) order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
                return entries[a].name < entries[b].name;
            });
            for (std::size_t i = 0; i < order.size(); ++i) {
                if (order[i] != i) {
                    order_changed = true;
                    break;
                }
            }
            if (order_changed) {
                result.stats.tools_sorted = entries.size();
            }
        }

        if (any_schema_changed || order_changed) {
            std::size_t total_len = 2 + (entries.size() > 1 ? entries.size() - 1 : 0);
            for (const auto & e : entries) {
                total_len += e.text().size();
            }
            std::string rebuilt;
            rebuilt.reserve(total_len);
            rebuilt.push_back('[');
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (i > 0) rebuilt.push_back(',');
                const std::size_t idx = order_changed ? order[i] : i;
                rebuilt.append(entries[idx].text());
            }
            rebuilt.push_back(']');
            patches.push_back({req.tools_array.start, req.tools_array.end, std::move(rebuilt)});
        }
    }

    // 3. Prefix/KV-cache controls & non-overriding quality defaults at root object.
    std::string tail_insertions;
    tail_insertions.reserve(160);
    auto begin_root_kv = [&]() {
        if (!(req.root_empty && tail_insertions.empty())) {
            tail_insertions.push_back(',');
        }
    };
    auto append_root_kv = [&](std::string_view key_colon, std::string_view val) {
        begin_root_kv();
        tail_insertions.append(key_colon);
        tail_insertions.append(val);
    };

    if (config_.ensure_cache_prompt && !req.has_cache_prompt) {
        append_root_kv("\"cache_prompt\":", "true");
        result.stats.cache_prompt_injected = true;
    }

    if (effective_slot.has_value()) {
        const std::string slot_str = std::to_string(*effective_slot);
        if (req.has_id_slot) {
            if (slot_override.has_value() && *slot_override >= 0) {
                const std::string_view cur = request_json.substr(
                    req.id_slot_value.start, req.id_slot_value.end - req.id_slot_value.start);
                if (cur != slot_str) {
                    patches.push_back({req.id_slot_value.start, req.id_slot_value.end, slot_str});
                    result.stats.slot_assigned = true;
                }
            }
        } else {
            append_root_kv("\"id_slot\":", slot_str);
            result.stats.slot_assigned = true;
        }
    }

    if (effective_reasoning != ReasoningControl::Unset && !req.has_chat_template_kwargs) {
        begin_root_kv();
        tail_insertions.append("\"chat_template_kwargs\":{\"enable_thinking\":");
        tail_insertions.append((effective_reasoning == ReasoningControl::On) ? "true}" : "false}");
        result.stats.reasoning_overridden = true;
    }

    if (effective_profile != SamplingProfile::Unset) {
        bool structured_rf = false;
        if (req.has_response_format && req.response_format_value.end > req.response_format_value.start) {
            const std::string_view rf_sv = request_json.substr(
                req.response_format_value.start,
                req.response_format_value.end - req.response_format_value.start);
            structured_rf = (rf_sv.find("\"text\"") == std::string_view::npos);
        }
        const bool is_structured =
            (req.has_tools && req.tools_is_array && req.tools_nonempty) || structured_rf;
        const char * temp_val = "0.6";
        const char * top_p_val = "0.95";
        const char * min_p_val = "0.05";
        const char * repeat_val = "1.05";
        if (effective_profile == SamplingProfile::ToolStrict ||
            (effective_profile == SamplingProfile::Balanced && is_structured)) {
            temp_val = "0.1";
            top_p_val = "0.9";
            repeat_val = nullptr;
        } else if (effective_profile == SamplingProfile::VoiceFast) {
            temp_val = "0.4";
            top_p_val = "0.9";
            repeat_val = "1.08";
        }
        bool injected = false;
        if (!req.has_temperature) {
            append_root_kv("\"temperature\":", temp_val);
            injected = true;
        }
        if (!req.has_top_p) {
            append_root_kv("\"top_p\":", top_p_val);
            injected = true;
        }
        if (!req.has_min_p) {
            append_root_kv("\"min_p\":", min_p_val);
            injected = true;
        }
        if (repeat_val != nullptr && !req.has_repeat_penalty) {
            append_root_kv("\"repeat_penalty\":", repeat_val);
            injected = true;
        }
        result.stats.sampling_defaults_injected = injected;
    }

    if (!tail_insertions.empty()) {
        const std::size_t close_pos = req.root_object.end - 1;
        patches.push_back({close_pos, close_pos, std::move(tail_insertions)});
    }

    if (patches.empty()) {
        result.body.assign(request_json);
    } else {
        result.body = apply_patches(request_json, patches);
        result.modified = (result.body != request_json);
    }

    result.stats.bytes_out = result.body.size();
    const auto elapsed = std::chrono::steady_clock::now() - started;
    result.stats.duration_us = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
    return result;
}

}  // namespace assistlexflow
