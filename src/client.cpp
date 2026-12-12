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

std::string inject_stream_flag(std::string_view json_payload, bool stream) {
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

    void reset_client() {
        client.reset();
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
    const std::string host = (impl_->host == "::1") ? "[::1]" : impl_->host;
    httplib::Client cli(host, impl_->port);
    cli.set_connection_timeout(std::chrono::milliseconds(timeout_ms));
    cli.set_read_timeout(std::chrono::milliseconds(timeout_ms));
    std::string health_path = "/health";
    if (!impl_->base_path.empty() && impl_->base_path != "/v1") {
        health_path = impl_->base_path + "/health";
    }
    auto res = cli.Get(health_path);
    return res && res->status == 200;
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
    const std::string body = inject_stream_flag(json_payload, true);

    std::lock_guard lock(impl_->mu);
    auto & cli = impl_->ensure_client();

    httplib::Request req;
    req.method = "POST";
    req.path = impl_->base_path + "/chat/completions";
    req.body = body;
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

    auto process_line = [&](std::string_view line) -> bool {
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            if (!event_data.empty()) {
                if (event_data == "[DONE]") {
                    saw_done = true;
                    event_data.clear();
                    return false;
                }
                const bool cont = on_chunk(event_data);
                event_data.clear();
                if (!cont) {
                    aborted = true;
                    return false;
                }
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
        line_buf.append(data, len);
        std::size_t pos = 0;
        while (true) {
            const std::size_t nl = line_buf.find('\n', pos);
            if (nl == std::string::npos) {
                if (pos > 0) line_buf.erase(0, pos);
                break;
            }
            std::string_view line(line_buf.data() + pos, nl - pos);
            pos = nl + 1;
            if (!process_line(line)) {
                line_buf.erase(0, pos);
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
