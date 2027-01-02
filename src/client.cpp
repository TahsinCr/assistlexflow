#include "assistlexflow/client.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <cctype>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>

namespace assistlexflow {
namespace {

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

struct ParsedBaseUrl {
    std::string scheme;
    std::string host;
    std::uint16_t port = 80;
    std::string base_path;
};

ParsedBaseUrl parse_base_url(std::string_view url) {
    std::string_view scheme;
    std::string_view rest;
    if (iequals(url.substr(0, 7), "http://")) {
        scheme = "http";
        rest = url.substr(7);
    } else if (iequals(url.substr(0, 8), "https://")) {
        scheme = "https";
        rest = url.substr(8);
    } else {
        throw std::invalid_argument("base URL must start with http:// or https://");
    }

    if (rest.find('@') != std::string_view::npos ||
        rest.find('?') != std::string_view::npos ||
        rest.find('#') != std::string_view::npos) {
        throw std::invalid_argument("base URL must not contain credentials, query, or fragment");
    }

    const std::size_t slash = rest.find('/');
    const std::string_view authority =
        (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    std::string base_path =
        (slash == std::string_view::npos) ? std::string{} : std::string(rest.substr(slash));
    while (!base_path.empty() && base_path.back() == '/') {
        base_path.pop_back();
    }

    if (authority.empty()) {
        throw std::invalid_argument("base URL host is empty");
    }

    std::string host;
    std::string_view port_sv;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            throw std::invalid_argument("malformed IPv6 host in base URL");
        }
        host = std::string(authority.substr(1, close - 1));
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                throw std::invalid_argument("malformed authority in base URL");
            }
            port_sv = authority.substr(close + 2);
        }
    } else {
        const std::size_t colon = authority.rfind(':');
        if (colon != std::string_view::npos) {
            host = std::string(authority.substr(0, colon));
            port_sv = authority.substr(colon + 1);
        } else {
            host = std::string(authority);
        }
    }

    std::uint16_t port = (scheme == "https") ? 443 : 80;
    if (!port_sv.empty()) {
        unsigned long p = 0;
        for (char ch : port_sv) {
            if (ch < '0' || ch > '9') {
                throw std::invalid_argument("invalid port in base URL");
            }
            p = p * 10 + static_cast<unsigned long>(ch - '0');
            if (p > 65535) {
                throw std::invalid_argument("invalid port in base URL");
            }
        }
        if (p == 0) {
            throw std::invalid_argument("invalid port in base URL");
        }
        port = static_cast<std::uint16_t>(p);
    }

    return {std::string(scheme), std::move(host), port, std::move(base_path)};
}

bool is_json_ws(char ch) noexcept {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

// Fast-path top-level JSON object scanner that locates `"stream"` (if present) and the
// closing `}` without constructing a nlohmann::json DOM tree. Returns false on any syntax
// issue or non-object so the caller falls back to nlohmann::json::parse for exact errors.
bool try_inject_stream_flag_fast(std::string_view src, bool stream, std::string & out) {
    std::size_t pos = 0;
    const std::size_t n = src.size();
    auto skip_ws = [&]() noexcept {
        while (pos < n && is_json_ws(src[pos])) ++pos;
    };
    auto skip_string = [&](std::string_view * unescaped_out = nullptr) noexcept -> bool {
        if (pos >= n || src[pos] != '"') return false;
        const std::size_t start = ++pos;
        bool escaped = false;
        while (pos < n) {
            const unsigned char ch = static_cast<unsigned char>(src[pos]);
            if (ch == '"') {
                if (unescaped_out) {
                    *unescaped_out = escaped ? std::string_view{} : src.substr(start, pos - start);
                }
                ++pos;
                return true;
            }
            if (ch < 0x20u) return false;
            if (ch == '\\') {
                escaped = true;
                ++pos;
                if (pos >= n) return false;
                ++pos;
                continue;
            }
            ++pos;
        }
        return false;
    };
    auto skip_value = [&](auto && self, int depth) noexcept -> bool {
        if (depth > 256 || pos >= n) return false;
        const char ch = src[pos];
        if (ch == '"') return skip_string();
        if (ch == '{') {
            ++pos;
            skip_ws();
            if (pos < n && src[pos] == '}') {
                ++pos;
                return true;
            }
            while (true) {
                skip_ws();
                if (!skip_string()) return false;
                skip_ws();
                if (pos >= n || src[pos] != ':') return false;
                ++pos;
                skip_ws();
                if (!self(self, depth + 1)) return false;
                skip_ws();
                if (pos >= n) return false;
                if (src[pos] == '}') {
                    ++pos;
                    return true;
                }
                if (src[pos] != ',') return false;
                ++pos;
            }
        }
        if (ch == '[') {
            ++pos;
            skip_ws();
            if (pos < n && src[pos] == ']') {
                ++pos;
                return true;
            }
            while (true) {
                skip_ws();
                if (!self(self, depth + 1)) return false;
                skip_ws();
                if (pos >= n) return false;
                if (src[pos] == ']') {
                    ++pos;
                    return true;
                }
                if (src[pos] != ',') return false;
                ++pos;
            }
        }
        if (ch == 't') {
            if (src.substr(pos, 4) != "true") return false;
            pos += 4;
            return true;
        }
        if (ch == 'f') {
            if (src.substr(pos, 5) != "false") return false;
            pos += 5;
            return true;
        }
        if (ch == 'n') {
            if (src.substr(pos, 4) != "null") return false;
            pos += 4;
            return true;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) {
            if (src[pos] == '-') ++pos;
            if (pos >= n) return false;
            if (src[pos] == '0') {
                ++pos;
            } else if (src[pos] >= '1' && src[pos] <= '9') {
                while (pos < n && src[pos] >= '0' && src[pos] <= '9') ++pos;
            } else {
                return false;
            }
            if (pos < n && src[pos] == '.') {
                ++pos;
                if (pos >= n || src[pos] < '0' || src[pos] > '9') return false;
                while (pos < n && src[pos] >= '0' && src[pos] <= '9') ++pos;
            }
            if (pos < n && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < n && (src[pos] == '+' || src[pos] == '-')) ++pos;
                if (pos >= n || src[pos] < '0' || src[pos] > '9') return false;
                while (pos < n && src[pos] >= '0' && src[pos] <= '9') ++pos;
            }
            return true;
        }
        return false;
    };

    skip_ws();
    if (pos >= n || src[pos] != '{') return false;
    ++pos;
    skip_ws();
    const std::string_view desired = stream ? std::string_view("true") : std::string_view("false");
    if (pos < n && src[pos] == '}') {
        const std::size_t close_pos = pos++;
        skip_ws();
        if (pos != n) return false;
        out.reserve(n + 16);
        out.append(src.data(), close_pos);
        out.append("\"stream\":");
        out.append(desired);
        out.append(src.data() + close_pos, n - close_pos);
        return true;
    }

    bool found_stream = false;
    std::size_t stream_val_start = 0;
    std::size_t stream_val_end = 0;
    std::size_t close_pos = 0;

    while (true) {
        skip_ws();
        std::string_view key;
        if (!skip_string(&key)) return false;
        if (key.data() == nullptr) {
            // Escaped top-level key could spell "stream"; defer to full parser.
            return false;
        }
        skip_ws();
        if (pos >= n || src[pos] != ':') return false;
        ++pos;
        skip_ws();
        const std::size_t val_start = pos;
        if (!skip_value(skip_value, 1)) return false;
        const std::size_t val_end = pos;
        if (key == "stream") {
            if (found_stream) return false;
            found_stream = true;
            stream_val_start = val_start;
            stream_val_end = val_end;
        }
        skip_ws();
        if (pos >= n) return false;
        if (src[pos] == '}') {
            close_pos = pos++;
            break;
        }
        if (src[pos] != ',') return false;
        ++pos;
    }
    skip_ws();
    if (pos != n) return false;

    if (found_stream) {
        const std::string_view cur = src.substr(stream_val_start, stream_val_end - stream_val_start);
        if (cur == desired) {
            out.assign(src);
            return true;
        }
        out.reserve(n - (stream_val_end - stream_val_start) + desired.size());
        out.append(src.data(), stream_val_start);
        out.append(desired);
        out.append(src.data() + stream_val_end, n - stream_val_end);
        return true;
    }

    out.reserve(n + 10 + desired.size());
    out.append(src.data(), close_pos);
    out.append(",\"stream\":");
    out.append(desired);
    out.append(src.data() + close_pos, n - close_pos);
    return true;
}

std::string inject_stream_flag(std::string_view json_payload, bool stream) {
    std::string fast_out;
    if (try_inject_stream_flag_fast(json_payload, stream, fast_out)) {
        return fast_out;
    }
    auto doc = nlohmann::json::parse(json_payload);
    if (!doc.is_object()) {
        throw std::invalid_argument("chat payload must be a JSON object");
    }
    doc["stream"] = stream;
    return doc.dump();
}

std::string format_http_error(int status, std::string_view body) {
    if (!body.empty()) {
        auto parsed = nlohmann::json::parse(body, nullptr, false);
        if (parsed.is_object() && parsed.contains("error")) {
            const auto & err = parsed["error"];
            if (err.is_object() && err.contains("message") && err["message"].is_string()) {
                return "chat endpoint returned HTTP " + std::to_string(status) + ": " +
                       err["message"].get<std::string>();
            }
            if (err.is_string()) {
                return "chat endpoint returned HTTP " + std::to_string(status) + ": " +
                       err.get<std::string>();
            }
        }
        const std::size_t max_len = 200;
        std::string snippet(body.substr(0, max_len));
        if (body.size() > max_len) snippet += "...";
        return "chat endpoint returned HTTP " + std::to_string(status) + ": " + snippet;
    }
    return "chat endpoint returned HTTP " + std::to_string(status);
}

}  // namespace

struct ChatEndpoint::Impl {
    std::string scheme;
    std::string host;
    std::uint16_t port = 80;
    std::string base_path;
    std::optional<std::string> api_key;
    std::uint32_t timeout_ms = 120000;
    std::mutex mu;
    std::unique_ptr<httplib::Client> client;
    std::mutex health_mu;
    std::unique_ptr<httplib::Client> health_client;
    std::uint32_t health_timeout_ms = 0;
    bool health_reusable = false;

    httplib::Client & ensure_client() {
        if (!client) {
            const std::string h = (host == "::1") ? "[::1]" : host;
            client = std::make_unique<httplib::Client>(h, port);
            client->set_keep_alive(true);
            client->set_tcp_nodelay(true);
            client->set_follow_location(false);
            const auto timeout = std::chrono::milliseconds(timeout_ms);
            client->set_connection_timeout(std::chrono::seconds(5));
            client->set_read_timeout(timeout);
            client->set_write_timeout(timeout);
        }
        return *client;
    }

    httplib::Client & ensure_health_client(std::uint32_t h_timeout_ms) {
        if (!health_client) {
            const std::string h = (host == "::1") ? "[::1]" : host;
            health_client = std::make_unique<httplib::Client>(h, port);
            health_client->set_keep_alive(true);
            health_client->set_tcp_nodelay(true);
            health_client->set_follow_location(false);
            health_timeout_ms = 0;
        }
        if (health_timeout_ms != h_timeout_ms) {
            const auto t = std::chrono::milliseconds(h_timeout_ms);
            health_client->set_connection_timeout(t);
            health_client->set_read_timeout(t);
            health_client->set_write_timeout(t);
            health_timeout_ms = h_timeout_ms;
        }
        return *health_client;
    }

    void reset_client() {
        client.reset();
    }

    void reset_health_client() {
        health_client.reset();
        health_timeout_ms = 0;
        health_reusable = false;
    }
};

ChatEndpoint::ChatEndpoint(
    std::string base_url,
    std::optional<std::string> api_key,
    std::uint32_t timeout_ms
)
    : base_url_(std::move(base_url)), impl_(std::make_unique<Impl>()) {
    if (timeout_ms == 0) {
        throw std::invalid_argument("timeout_ms must be positive");
    }
    const ParsedBaseUrl parsed = parse_base_url(base_url_);
    impl_->scheme = parsed.scheme;
    impl_->host = parsed.host;
    impl_->port = parsed.port;
    impl_->base_path = parsed.base_path;
    impl_->api_key = std::move(api_key);
    impl_->timeout_ms = timeout_ms;
}

ChatEndpoint::~ChatEndpoint() = default;
ChatEndpoint::ChatEndpoint(ChatEndpoint &&) noexcept = default;
ChatEndpoint & ChatEndpoint::operator=(ChatEndpoint &&) noexcept = default;

bool ChatEndpoint::health(std::uint32_t timeout_ms) const {
    std::string health_path = "/health";
    if (!impl_->base_path.empty() && impl_->base_path != "/v1") {
        health_path = impl_->base_path + "/health";
    }
    std::lock_guard lock(impl_->health_mu);
    const bool was_reusable = impl_->health_reusable;
    auto & cli = impl_->ensure_health_client(timeout_ms);
    auto res = cli.Get(health_path);
    if (!res && was_reusable) {
        impl_->reset_health_client();
        auto & retry_cli = impl_->ensure_health_client(timeout_ms);
        res = retry_cli.Get(health_path);
    }
    if (!res) {
        impl_->reset_health_client();
        return false;
    }
    impl_->health_reusable = !iequals(res->get_header_value("Connection"), "close");
    if (!impl_->health_reusable) {
        impl_->reset_health_client();
    }
    return res->status == 200;
}

ChatResponse ChatEndpoint::complete(
    std::string_view json_payload,
    const HeaderList & extra_headers
) const {
    if (impl_->scheme != "http") {
        throw std::runtime_error("only plain HTTP loopback/local endpoints are enabled in this build");
    }
    const std::string body = inject_stream_flag(json_payload, false);

    httplib::Headers headers = {{"Accept", "application/json"}};
    if (impl_->api_key.has_value() && !impl_->api_key->empty()) {
        headers.emplace("Authorization", "Bearer " + *impl_->api_key);
    }
    for (const auto & [k, v] : extra_headers) {
        headers.emplace(k, v);
    }

    std::lock_guard lock(impl_->mu);
    auto & cli = impl_->ensure_client();
    auto res = cli.Post(impl_->base_path + "/chat/completions", headers, body, "application/json");
    if (!res) {
        impl_->reset_client();
        auto & retry_cli = impl_->ensure_client();
        res = retry_cli.Post(impl_->base_path + "/chat/completions", headers, body, "application/json");
    }
    if (!res) {
        impl_->reset_client();
        throw std::runtime_error("could not reach chat endpoint");
    }
    if (res->status >= 400) {
        throw std::runtime_error(format_http_error(res->status, res->body));
    }
    ChatResponse out;
    out.status = res->status;
    out.body = std::move(res->body);
    if (res->has_header("X-AssistLexFlow-Saved-Bytes")) {
        out.saved_bytes_header = res->get_header_value("X-AssistLexFlow-Saved-Bytes");
    }
    if (res->has_header("X-AssistLexFlow-Opt-Us")) {
        out.opt_us_header = res->get_header_value("X-AssistLexFlow-Opt-Us");
    }
    return out;
}

void ChatEndpoint::stream_chat(
    std::string_view json_payload,
    const std::function<bool(std::string_view json_chunk)> & on_chunk,
    const HeaderList & extra_headers
) const {
    if (impl_->scheme != "http") {
        throw std::runtime_error("only plain HTTP loopback/local endpoints are enabled in this build");
    }
    std::string body = inject_stream_flag(json_payload, true);

    std::lock_guard lock(impl_->mu);
    auto & cli = impl_->ensure_client();

    httplib::Request req;
    req.method = "POST";
    req.path = impl_->base_path + "/chat/completions";
    req.body = std::move(body);
    req.set_header("Content-Type", "application/json");
    req.set_header("Accept", "text/event-stream");
    if (impl_->api_key.has_value() && !impl_->api_key->empty()) {
        req.set_header("Authorization", "Bearer " + *impl_->api_key);
    }
    for (const auto & [k, v] : extra_headers) {
        req.set_header(k, v);
    }

    int status = 0;
    bool is_sse = false;
    bool saw_done = false;
    bool aborted = false;
    std::string error_body;
    std::string line_buf;
    std::string event_data;
    line_buf.reserve(512);
    event_data.reserve(512);

    auto dispatch_payload = [&](std::string_view payload_view) -> bool {
        if (payload_view == "[DONE]") {
            saw_done = true;
            return false;
        }
        if (!on_chunk(payload_view)) {
            aborted = true;
            return false;
        }
        return true;
    };

    auto process_line = [&](std::string_view line) -> bool {
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            if (!event_data.empty()) {
                const bool cont = dispatch_payload(event_data);
                event_data.clear();
                return cont;
            }
        } else if (line.rfind("data:", 0) == 0) {
            std::string_view val = line.substr(5);
            if (!val.empty() && val.front() == ' ') {
                val.remove_prefix(1);
            }
            if (!event_data.empty()) event_data.push_back('\n');
            event_data.append(val);
        }
        return true;
    };

    req.response_handler = [&](const httplib::Response & res) -> bool {
        status = res.status;
        if (status >= 400) {
            return true; // capture error body for diagnostics
        }
        const std::string ct = res.get_header_value("Content-Type");
        is_sse = (ct.find("text/event-stream") != std::string::npos);
        return is_sse;
    };

    req.content_receiver =
        [&](const char * data, std::size_t len, std::size_t, std::size_t) -> bool {
        if (status >= 400) {
            if (error_body.size() < 4096) {
                error_body.append(data, std::min(len, 4096 - error_body.size()));
            }
            return true;
        }
        const std::string_view chunk(data, len);
        std::size_t pos = 0;

        if (!line_buf.empty()) {
            const std::size_t nl = chunk.find('\n');
            if (nl == std::string_view::npos) {
                line_buf.append(chunk);
                return true;
            }
            line_buf.append(chunk.data(), nl);
            const bool cont = process_line(line_buf);
            line_buf.clear();
            if (!cont) return false;
            pos = nl + 1;
        }

        while (pos < chunk.size()) {
            const std::size_t nl = chunk.find('\n', pos);
            if (nl == std::string_view::npos) {
                line_buf.assign(chunk.data() + pos, chunk.size() - pos);
                break;
            }
            std::string_view line(chunk.data() + pos, nl - pos);
            pos = nl + 1;
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            // Zero-copy fast path for standard single-line SSE `data: ...\n\n` frames.
            if (event_data.empty() && line.rfind("data:", 0) == 0 && pos < chunk.size()) {
                std::size_t blank_end = std::string_view::npos;
                if (chunk[pos] == '\n') {
                    blank_end = pos + 1;
                } else if (chunk[pos] == '\r' && pos + 1 < chunk.size() && chunk[pos + 1] == '\n') {
                    blank_end = pos + 2;
                }
                if (blank_end != std::string_view::npos) {
                    std::string_view val = line.substr(5);
                    if (!val.empty() && val.front() == ' ') {
                        val.remove_prefix(1);
                    }
                    pos = blank_end;
                    if (!val.empty() && !dispatch_payload(val)) {
                        return false;
                    }
                    continue;
                }
            }
            if (!process_line(line)) {
                return false;
            }
        }
        return true;
    };

    httplib::Response res;
    httplib::Error err = httplib::Error::Success;
    bool ok = cli.send(req, res, err);
    if (!ok && status == 0 && !aborted && !saw_done) {
        impl_->reset_client();
        line_buf.clear();
        event_data.clear();
        error_body.clear();
        err = httplib::Error::Success;
        res = httplib::Response{};
        auto & retry_cli = impl_->ensure_client();
        ok = retry_cli.send(req, res, err);
    }
    if (aborted || (!ok && err != httplib::Error::Success)) {
        impl_->reset_client();
    }
    if (status >= 400) {
        throw std::runtime_error(format_http_error(status, error_body));
    }
    if (!is_sse && status != 0) {
        impl_->reset_client();
        throw std::runtime_error("chat endpoint did not return an event stream");
    }

    // Flush any trailing line/event if stream closed right after final data line without blank line.
    if (!saw_done && !aborted) {
        if (!line_buf.empty()) {
            (void)process_line(line_buf);
            line_buf.clear();
        }
        if (!saw_done && !aborted && !event_data.empty()) {
            (void)process_line("");
        }
    }

    if (!saw_done && !aborted) {
        impl_->reset_client();
        if (!ok && err != httplib::Error::Canceled) {
            throw std::runtime_error("chat stream failed or was interrupted");
        }
        throw std::runtime_error("chat stream closed before [DONE]");
    }
}

}  // namespace assistlexflow
