#include "assistlexflow/relay.hpp"

#include "assistlexflow/optimizer.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace assistlexflow {
namespace {

constexpr std::size_t kMaxQueuedBytes = 1024u * 1024u;

struct ParsedLoopbackUrl {
    std::string host;
    std::uint16_t port = 80;
};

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

ParsedLoopbackUrl parse_loopback_http_url(std::string_view url) {
    constexpr std::string_view prefix = "http://";
    if (!iequals(url.substr(0, prefix.size()), prefix)) {
        throw std::invalid_argument(
            "upstream must be a loopback HTTP origin, for example http://127.0.0.1:8080");
    }
    std::string_view rest = url.substr(prefix.size());
    if (rest.find('@') != std::string_view::npos ||
        rest.find('?') != std::string_view::npos ||
        rest.find('#') != std::string_view::npos) {
        throw std::invalid_argument(
            "upstream must not contain credentials, query parameters, or fragments");
    }
    const std::size_t slash = rest.find('/');
    std::string_view authority = (slash == std::string_view::npos) ? rest : rest.substr(0, slash);
    std::string_view path = (slash == std::string_view::npos) ? std::string_view{} : rest.substr(slash);
    if (!path.empty() && path != "/") {
        throw std::invalid_argument("upstream must not include a base path");
    }
    if (authority.empty()) {
        throw std::invalid_argument("upstream host is missing");
    }

    std::string host;
    std::string_view port_sv;
    if (authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            throw std::invalid_argument("malformed IPv6 host in upstream URL");
        }
        host = std::string(authority.substr(1, close - 1));
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                throw std::invalid_argument("malformed authority in upstream URL");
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

    if (host != "127.0.0.1" && host != "::1" && !iequals(host, "localhost")) {
        throw std::invalid_argument(
            "upstream must be a loopback HTTP origin, for example http://127.0.0.1:8080");
    }

    std::uint16_t port = 80;
    if (!port_sv.empty()) {
        unsigned long parsed = 0;
        for (char ch : port_sv) {
            if (ch < '0' || ch > '9') {
                throw std::invalid_argument("invalid upstream port");
            }
            parsed = parsed * 10 + static_cast<unsigned long>(ch - '0');
            if (parsed > 65535) {
                throw std::invalid_argument("invalid upstream port");
            }
        }
        if (parsed == 0) {
            throw std::invalid_argument("invalid upstream port");
        }
        port = static_cast<std::uint16_t>(parsed);
    }

    return {std::move(host), port};
}

std::optional<std::int32_t> parse_slot_header(const httplib::Request & req) {
    if (!req.has_header("X-AssistLexFlow-Slot")) {
        return std::nullopt;
    }
    const std::string val = req.get_header_value("X-AssistLexFlow-Slot");
    if (val.empty()) return std::nullopt;
    try {
        std::size_t pos = 0;
        long parsed = std::stol(val, &pos, 10);
        if (pos == val.size() && parsed >= 0 && parsed <= 1024) {
            return static_cast<std::int32_t>(parsed);
        }
    } catch (...) {
    }
    return std::nullopt;
}

std::optional<ReasoningControl> parse_reasoning_header(const httplib::Request & req) {
    if (!req.has_header("X-AssistLexFlow-Reasoning")) {
        return std::nullopt;
    }
    const std::string val = req.get_header_value("X-AssistLexFlow-Reasoning");
    if (iequals(val, "off") || iequals(val, "false") || val == "0") {
        return ReasoningControl::Off;
    }
    if (iequals(val, "on") || iequals(val, "true") || val == "1") {
        return ReasoningControl::On;
    }
    return std::nullopt;
}

std::optional<SamplingProfile> parse_profile_header(const httplib::Request & req) {
    if (!req.has_header("X-AssistLexFlow-Profile")) {
        return std::nullopt;
    }
    const std::string val = req.get_header_value("X-AssistLexFlow-Profile");
    if (iequals(val, "tool") || iequals(val, "tool_strict")) {
        return SamplingProfile::ToolStrict;
    }
    if (iequals(val, "balanced")) {
        return SamplingProfile::Balanced;
    }
    if (iequals(val, "voice") || iequals(val, "voice_fast")) {
        return SamplingProfile::VoiceFast;
    }
    return std::nullopt;
}

class SseRepetitionGuard {
public:
    SseRepetitionGuard(std::size_t min_window, std::size_t max_repeats) noexcept
        : min_window_(std::max<std::size_t>(min_window, 8)),
          max_repeats_(std::max<std::size_t>(max_repeats, 3)) {
        text_ring_.reserve(kRingCap + 256);
        piece_scratch_.reserve(128);
    }

    [[nodiscard]] bool feed(std::string_view chunk) {
        if (chunk.empty()) {
            return false;
        }
        std::size_t pos = 0;
        if (!line_buf_.empty()) {
            const std::size_t nl = chunk.find('\n');
            if (nl == std::string_view::npos) {
                if (line_buf_.size() + chunk.size() > kMaxLineBuf) {
                    line_buf_.clear();
                } else {
                    line_buf_.append(chunk);
                }
                return false;
            }
            if (line_buf_.size() + nl <= kMaxLineBuf) {
                line_buf_.append(chunk.data(), nl);
                std::string_view line(line_buf_);
                if (!line.empty() && line.back() == '\r') {
                    line.remove_suffix(1);
                }
                const bool trig = process_line(line);
                line_buf_.clear();
                if (trig) return true;
            } else {
                line_buf_.clear();
            }
            pos = nl + 1;
        }

        while (pos < chunk.size()) {
            const std::size_t nl = chunk.find('\n', pos);
            if (nl == std::string_view::npos) {
                const std::size_t rem = chunk.size() - pos;
                if (rem <= kMaxLineBuf) {
                    line_buf_.assign(chunk.data() + pos, rem);
                }
                break;
            }
            std::string_view line(chunk.data() + pos, nl - pos);
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (process_line(line)) {
                return true;
            }
            pos = nl + 1;
        }
        return false;
    }

private:
    static constexpr std::size_t kRingCap = 1024;
    static constexpr std::size_t kMaxWindow = 128;
    static constexpr std::size_t kMaxLineBuf = 65536;

    // Fast zero-DOM extractor for standard single-choice OpenAI SSE delta content frames.
    // Returns 1 if content extracted into piece_scratch_, 0 if definitely no text content,
    // or -1 to fall back to full nlohmann::json::parse.
    int try_extract_delta_content_fast(std::string_view line) {
        if (line.find("\"tool_calls\"") != std::string_view::npos) {
            return -1;
        }
        const std::size_t choices_pos = line.find("\"choices\"");
        if (choices_pos == std::string_view::npos) {
            return 0;
        }
        const std::size_t delta_key = line.find("\"delta\"", choices_pos + 9);
        if (delta_key == std::string_view::npos) {
            return 0;
        }
        std::size_t p = delta_key + 7;
        auto skip_ws = [&]() noexcept {
            while (p < line.size() &&
                   (line[p] == ' ' || line[p] == '\t' || line[p] == '\r' || line[p] == '\n')) {
                ++p;
            }
        };
        skip_ws();
        if (p >= line.size() || line[p] != ':') return -1;
        ++p;
        skip_ws();
        if (p >= line.size() || line[p] != '{') return -1;
        ++p;

        while (p < line.size()) {
            skip_ws();
            if (p >= line.size()) return -1;
            if (line[p] == '}') return 0;
            if (line[p] != '"') return -1;
            const std::size_t kstart = ++p;
            while (p < line.size() && line[p] != '"' && line[p] != '\\') ++p;
            if (p >= line.size() || line[p] != '"') return -1;
            const std::string_view key = line.substr(kstart, p - kstart);
            ++p;
            skip_ws();
            if (p >= line.size() || line[p] != ':') return -1;
            ++p;
            skip_ws();
            if (p >= line.size()) return -1;

            if (key == "content") {
                if (line[p] == 'n') return 0; // null
                if (line[p] != '"') return -1;
                ++p;
                piece_scratch_.clear();
                while (p < line.size()) {
                    const std::size_t run = p;
                    while (p < line.size() && line[p] != '"' && line[p] != '\\') ++p;
                    if (p > run) {
                        piece_scratch_.append(line.data() + run, p - run);
                    }
                    if (p >= line.size()) return -1;
                    if (line[p] == '"') {
                        return piece_scratch_.empty() ? 0 : 1;
                    }
                    // Escape sequence
                    ++p;
                    if (p >= line.size()) return -1;
                    switch (line[p++]) {
                        case '"': piece_scratch_.push_back('"'); break;
                        case '\\': piece_scratch_.push_back('\\'); break;
                        case '/': piece_scratch_.push_back('/'); break;
                        case 'b': piece_scratch_.push_back('\b'); break;
                        case 'f': piece_scratch_.push_back('\f'); break;
                        case 'n': piece_scratch_.push_back('\n'); break;
                        case 'r': piece_scratch_.push_back('\r'); break;
                        case 't': piece_scratch_.push_back('\t'); break;
                        default: return -1; // e.g. \uXXXX -> fallback to full parser
                    }
                }
                return -1;
            }

            // Skip other primitive fields in delta (e.g. "role":"assistant", "reasoning_content":"...").
            if (line[p] == '"') {
                ++p;
                while (p < line.size()) {
                    if (line[p] == '\\') {
                        p += 2;
                        continue;
                    }
                    if (line[p] == '"') {
                        ++p;
                        break;
                    }
                    ++p;
                }
            } else if (line[p] == '{' || line[p] == '[') {
                return -1;
            } else {
                while (p < line.size() && line[p] != ',' && line[p] != '}') ++p;
            }
            skip_ws();
            if (p < line.size() && line[p] == ',') {
                ++p;
                continue;
            }
            if (p < line.size() && line[p] == '}') {
                return 0;
            }
            return -1;
        }
        return -1;
    }

    bool process_line(std::string_view line) {
        if (line.rfind("data:", 0) != 0) {
            return false;
        }
        line.remove_prefix(5);
        while (!line.empty() && line.front() == ' ') {
            line.remove_prefix(1);
        }
        if (line.empty() || line == "[DONE]") {
            return false;
        }
        if (line.find("\"content\"") == std::string_view::npos) {
            return false;
        }

        const int fast = try_extract_delta_content_fast(line);
        if (fast == 0) {
            return false;
        }
        if (fast == 1) {
            text_ring_.append(piece_scratch_);
            if (text_ring_.size() > kRingCap) {
                text_ring_.erase(0, text_ring_.size() - kRingCap);
            }
            return has_trailing_repeat();
        }

        auto parsed = nlohmann::json::parse(line, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("choices") || !parsed["choices"].is_array() ||
            parsed["choices"].empty()) {
            return false;
        }
        const auto & choice = parsed["choices"][0];
        if (!choice.is_object() || !choice.contains("delta") || !choice["delta"].is_object()) {
            return false;
        }
        const auto & delta = choice["delta"];
        if (delta.contains("tool_calls") && !delta["tool_calls"].is_null()) {
            return false;
        }
        auto content_it = delta.find("content");
        if (content_it == delta.end() || !content_it->is_string()) {
            return false;
        }
        const std::string & piece = content_it->get_ref<const std::string &>();
        if (piece.empty()) {
            return false;
        }
        text_ring_.append(piece);
        if (text_ring_.size() > kRingCap) {
            text_ring_.erase(0, text_ring_.size() - kRingCap);
        }
        return has_trailing_repeat();
    }

    [[nodiscard]] bool has_trailing_repeat() const noexcept {
        const std::size_t n = text_ring_.size();
        const std::size_t max_len = std::min<std::size_t>(kMaxWindow, n / max_repeats_);
        if (max_len < min_window_) {
            return false;
        }
        const char * data = text_ring_.data();
        const char last_ch = data[n - 1];
        for (std::size_t len = min_window_; len <= max_len; ++len) {
            // Fast 2-byte anchor reject avoids memcmp on >99.5% of candidate windows.
            if (data[n - 1 - len] != last_ch) {
                continue;
            }
            const std::size_t base = n - len;
            if (data[base] != data[base - len]) {
                continue;
            }
            const std::string_view tail(data + base, len);
            bool all_equal = true;
            for (std::size_t rep = 1; rep < max_repeats_; ++rep) {
                const std::size_t off = n - (rep + 1) * len;
                if (std::string_view(data + off, len) != tail) {
                    all_equal = false;
                    break;
                }
            }
            if (all_equal) {
                return true;
            }
        }
        return false;
    }

    std::size_t min_window_;
    std::size_t max_repeats_;
    std::string line_buf_;
    std::string text_ring_;
    std::string piece_scratch_;
};

void write_json_error(httplib::Response & res, int status, std::string_view message) {
    nlohmann::json err = {{"error", {{"message", std::string(message)}}}};
    res.status = status;
    res.set_header("Connection", "close");
    res.set_content(err.dump(), "application/json");
}

struct StreamBridge {
    std::mutex mu;
    std::condition_variable cv_headers;
    std::condition_variable cv_data;
    std::condition_variable cv_space;
    bool headers_ready = false;
    bool headers_received = false;
    bool upstream_failed = false;
    httplib::Error upstream_error = httplib::Error::Success;
    int status = 0;
    std::string content_type = "application/json";
    httplib::Headers response_headers;
    bool is_sse = false;
    bool is_streaming = false;
    // Double-buffered byte accumulator swapped in O(1) with consumer's send_buf.
    std::string pending_buf;
    bool space_waiter = false;
    std::string buffered_body;
    bool finished = false;
    bool cancelled = false;
    bool aborted_repetition = false;
    std::shared_ptr<httplib::Client> active_cli;

    void cancel_and_abort() {
        std::shared_ptr<httplib::Client> cli;
        {
            std::lock_guard lock(mu);
            cancelled = true;
            cli = active_cli;
        }
        cv_headers.notify_all();
        cv_space.notify_all();
        cv_data.notify_all();
        if (cli) {
            cli->stop();
        }
    }
};

}  // namespace

struct RelayServer::Impl {
    RelayConfig config;
    ParsedLoopbackUrl upstream;
    RequestOptimizer optimizer;

    std::unique_ptr<httplib::Server> server;
    std::thread accept_thread;
    std::atomic<bool> running{false};
    std::mutex lifecycle_mu;
    std::atomic<std::uint16_t> bound_port{0};

    // Pre-warmed worker pool for upstream POST/SSE operations.
    std::mutex work_mu;
    std::condition_variable work_cv;
    std::deque<std::function<void()>> work_queue;
    bool work_stopping = false;
    std::vector<std::thread> work_threads;

    // Connection pool to keep loopback TCP sockets warm across requests.
    std::mutex pool_mu;
    std::vector<std::shared_ptr<httplib::Client>> client_pool;

    // Telemetry & concurrency counters.
    std::atomic<std::uint64_t> requests_total{0};
    std::atomic<std::uint64_t> requests_active{0};
    std::atomic<std::uint64_t> requests_rejected_capacity{0};
    std::atomic<std::uint64_t> requests_rejected_size{0};
    std::atomic<std::uint64_t> upstream_errors{0};
    std::atomic<std::uint64_t> bytes_in_total{0};
    std::atomic<std::uint64_t> bytes_out_total{0};
    std::atomic<std::uint64_t> bytes_saved_total{0};
    std::atomic<std::uint64_t> tool_outputs_compacted_total{0};
    std::atomic<std::uint64_t> tool_outputs_deduplicated_total{0};
    std::atomic<std::uint64_t> optimization_us_total{0};
    std::atomic<std::uint64_t> streams_aborted_repetition{0};
    std::atomic<bool> has_activity_cb{false};
    std::mutex activity_mu;
    std::function<void()> activity_cb;

    void notify_activity() {
        if (!has_activity_cb.load(std::memory_order_acquire)) return;
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> lock(activity_mu);
            cb = activity_cb;
        }
        if (cb) cb();
    }

    Impl(RelayConfig cfg, ParsedLoopbackUrl up)
        : config(std::move(cfg)), upstream(std::move(up)), optimizer(config.optimization) {
        server = std::make_unique<httplib::Server>();
        const std::size_t threads = std::max<std::size_t>(config.max_connections + 4, 8);
        server->new_task_queue = [threads]() -> httplib::TaskQueue * {
            return new httplib::ThreadPool(threads);
        };
        server->set_tcp_nodelay(true);
        server->set_keep_alive_max_count(1000);
        server->set_keep_alive_timeout(60);
        server->set_payload_max_length(config.max_body_bytes);

        const auto timeout = std::chrono::milliseconds(config.timeout_ms);
        server->set_read_timeout(timeout);
        server->set_write_timeout(timeout);

        register_routes();
    }

    ~Impl() {
        stop();
    }

    void start_worker_pool() {
        const std::size_t pool_size = std::max<std::size_t>(config.max_connections, 4);
        work_threads.reserve(pool_size);
        for (std::size_t i = 0; i < pool_size; ++i) {
            work_threads.emplace_back([this]() {
                while (true) {
                    std::function<void()> task;
                    {
                        std::unique_lock lock(work_mu);
                        work_cv.wait(lock, [&] { return work_stopping || !work_queue.empty(); });
                        if (work_stopping && work_queue.empty()) {
                            return;
                        }
                        task = std::move(work_queue.front());
                        work_queue.pop_front();
                    }
                    task();
                }
            });
        }
    }

    void stop_worker_pool() {
        {
            std::lock_guard lock(work_mu);
            work_stopping = true;
        }
        work_cv.notify_all();
        for (auto & t : work_threads) {
            if (t.joinable()) t.join();
        }
        work_threads.clear();
    }

    void enqueue_work(std::function<void()> fn) {
        {
            std::lock_guard lock(work_mu);
            work_queue.push_back(std::move(fn));
        }
        work_cv.notify_one();
    }

    struct SlotLease {
        std::atomic<std::uint64_t> * counter = nullptr;
        ~SlotLease() {
            if (counter) {
                counter->fetch_sub(1, std::memory_order_acq_rel);
            }
        }
    };

    std::shared_ptr<SlotLease> try_acquire_slot() {
        std::uint64_t cur = requests_active.load(std::memory_order_acquire);
        while (cur < config.max_connections) {
            if (requests_active.compare_exchange_weak(
                    cur, cur + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                auto lease = std::make_shared<SlotLease>();
                lease->counter = &requests_active;
                return lease;
            }
        }
        return nullptr;
    }

    std::shared_ptr<httplib::Client> make_fresh_client() const {
        const std::string host = (upstream.host == "::1") ? "[::1]" : upstream.host;
        auto cli = std::make_shared<httplib::Client>(host, upstream.port);
        cli->set_keep_alive(true);
        cli->set_tcp_nodelay(true);
        const auto timeout = std::chrono::milliseconds(config.timeout_ms);
        cli->set_connection_timeout(std::chrono::seconds(5));
        cli->set_read_timeout(timeout);
        cli->set_write_timeout(timeout);
        return cli;
    }

    std::pair<std::shared_ptr<httplib::Client>, bool> borrow_client() {
        {
            std::lock_guard lock(pool_mu);
            if (!client_pool.empty()) {
                auto cli = std::move(client_pool.back());
                client_pool.pop_back();
                return {std::move(cli), true};
            }
        }
        return {make_fresh_client(), false};
    }

    void return_client(std::shared_ptr<httplib::Client> cli, bool reusable) {
        if (!reusable || !cli) return;
        std::lock_guard lock(pool_mu);
        if (client_pool.size() < std::max<std::size_t>(config.max_connections, 8)) {
            client_pool.push_back(std::move(cli));
        }
    }

    void register_routes() {
        auto stats_handler = [this](const httplib::Request &, httplib::Response & res) {
            const RelayStatsSnapshot s = snapshot();
            nlohmann::json body = {
                {"requests_total", s.requests_total},
                {"requests_active", s.requests_active},
                {"requests_rejected_capacity", s.requests_rejected_capacity},
                {"requests_rejected_size", s.requests_rejected_size},
                {"upstream_errors", s.upstream_errors},
                {"bytes_in_total", s.bytes_in_total},
                {"bytes_out_total", s.bytes_out_total},
                {"bytes_saved_total", s.bytes_saved_total},
                {"tool_outputs_compacted_total", s.tool_outputs_compacted_total},
                {"tool_outputs_deduplicated_total", s.tool_outputs_deduplicated_total},
                {"optimization_us_total", s.optimization_us_total},
                {"streams_aborted_repetition", s.streams_aborted_repetition},
            };
            res.status = 200;
            res.set_content(body.dump(), "application/json");
        };

        server->Get("/stats", stats_handler);
        server->Get("/v1/stats", stats_handler);

        auto forward_get = [this](const httplib::Request & req, httplib::Response & res) {
            forward_get_sync(req, res);
        };
        server->Get("/health", forward_get);
        server->Get("/v1/health", forward_get);
        server->Get("/v1/models", forward_get);
        server->Get("/props", forward_get);

        server->Post("/v1/chat/completions", [this](const httplib::Request & req, httplib::Response & res) {
            notify_activity();
            forward_post(req, res);
        });

        server->set_error_handler([this](const httplib::Request &, httplib::Response & res) {
            if (res.status == 413) {
                requests_rejected_size.fetch_add(1, std::memory_order_relaxed);
                write_json_error(res, 413, "request exceeds the relay body limit");
                return;
            }
            if (res.status == 404 && res.body.empty()) {
                write_json_error(res, 404, "model endpoint not found");
            }
        });
    }

    void forward_get_sync(const httplib::Request & req, httplib::Response & res) {
        requests_total.fetch_add(1, std::memory_order_relaxed);
        auto lease = try_acquire_slot();
        if (!lease) {
            requests_rejected_capacity.fetch_add(1, std::memory_order_relaxed);
            res.set_header("Retry-After", "1");
            write_json_error(res, 503, "relay connection limit reached");
            return;
        }

        httplib::Headers hdrs = {{"Accept-Encoding", "identity"}};
        for (const char * key : {"Authorization", "Accept"}) {
            if (req.has_header(key)) {
                hdrs.emplace(key, req.get_header_value(key));
            }
        }

        auto [cli, from_pool] = borrow_client();
        auto up = cli->Get(req.path, hdrs);
        if (!up && from_pool) {
            // Stale keep-alive socket: retry once on a fresh connection.
            cli = make_fresh_client();
            up = cli->Get(req.path, hdrs);
        }

        if (!up) {
            upstream_errors.fetch_add(1, std::memory_order_relaxed);
            if (up.error() == httplib::Error::Read) {
                write_json_error(res, 504, "llama.cpp response timed out");
            } else {
                write_json_error(res, 502, "could not reach the llama.cpp server");
            }
            return;
        }

        const bool keep_open = !iequals(up->get_header_value("Connection"), "close");
        res.status = up->status;
        for (const char * key : {"Retry-After", "WWW-Authenticate", "X-Request-ID"}) {
            if (up->has_header(key)) {
                res.set_header(key, up->get_header_value(key));
            }
        }
        const std::string ct = up->get_header_value("Content-Type", "application/json");
        res.set_content(std::move(up->body), ct);
        return_client(std::move(cli), keep_open);
    }

    void forward_post(const httplib::Request & req, httplib::Response & res) {
        requests_total.fetch_add(1, std::memory_order_relaxed);
        auto lease = try_acquire_slot();
        if (!lease) {
            requests_rejected_capacity.fetch_add(1, std::memory_order_relaxed);
            res.set_header("Retry-After", "1");
            write_json_error(res, 503, "relay connection limit reached");
            return;
        }

        if (req.body.size() > config.max_body_bytes) {
            requests_rejected_size.fetch_add(1, std::memory_order_relaxed);
            write_json_error(res, 413, "request exceeds the relay body limit");
            return;
        }

        std::string payload;
        std::optional<OptimizationStats> opt_stats;
        if (!req.body.empty()) {
            const std::string ct = req.get_header_value("Content-Type");
            const std::string ce = req.get_header_value("Content-Encoding", "identity");
            const bool is_json = ct.find("application/json") != std::string::npos || ct.empty();
            if (is_json && iequals(ce, "identity")) {
                auto opt = optimizer.optimize(
                    req.body,
                    parse_slot_header(req),
                    parse_reasoning_header(req),
                    parse_profile_header(req));
                payload = std::move(opt.body);
                opt_stats = opt.stats;

                bytes_in_total.fetch_add(opt.stats.bytes_in, std::memory_order_relaxed);
                bytes_out_total.fetch_add(opt.stats.bytes_out, std::memory_order_relaxed);
                if (opt.stats.bytes_in > opt.stats.bytes_out) {
                    bytes_saved_total.fetch_add(
                        opt.stats.bytes_in - opt.stats.bytes_out, std::memory_order_relaxed);
                }
                tool_outputs_compacted_total.fetch_add(
                    opt.stats.tool_outputs_compacted, std::memory_order_relaxed);
                tool_outputs_deduplicated_total.fetch_add(
                    opt.stats.tool_outputs_deduplicated, std::memory_order_relaxed);
                optimization_us_total.fetch_add(opt.stats.duration_us, std::memory_order_relaxed);
            } else {
                payload = req.body;
            }
        }

        auto bridge = std::make_shared<StreamBridge>();
        auto [initial_cli, initial_from_pool] = borrow_client();
        {
            std::lock_guard lock(bridge->mu);
            bridge->active_cli = initial_cli;
        }

        httplib::Headers req_headers = {{"Accept-Encoding", "identity"}};
        for (const char * key : {"Authorization", "Content-Type", "Content-Encoding", "Accept"}) {
            if (req.has_header(key)) {
                req_headers.emplace(key, req.get_header_value(key));
            }
        }

        enqueue_work([this, bridge, path = req.path, payload = std::move(payload),
                      req_headers = std::move(req_headers),
                      cli = std::move(initial_cli), from_pool = initial_from_pool]() mutable {
            httplib::Request up_req;
            up_req.method = "POST";
            up_req.path = std::move(path);
            up_req.body = std::move(payload);
            up_req.headers = std::move(req_headers);
            if (!up_req.has_header("Content-Type")) {
                up_req.set_header("Content-Type", "application/json");
            }

            up_req.response_handler = [bridge](const httplib::Response & r) -> bool {
                bool cont = true;
                {
                    std::lock_guard lock(bridge->mu);
                    bridge->headers_received = true;
                    bridge->status = r.status;
                    const std::string ct = r.get_header_value("Content-Type", "application/json");
                    bridge->content_type = ct;
                    const std::string te = r.get_header_value("Transfer-Encoding");
                    bridge->is_sse = (ct.find("text/event-stream") != std::string::npos);
                    bridge->is_streaming = bridge->is_sse || iequals(te, "chunked");
                    if (bridge->is_streaming) {
                        bridge->pending_buf.reserve(4096);
                    } else if (r.has_header("Content-Length")) {
                        try {
                            const unsigned long cl = std::stoul(r.get_header_value("Content-Length"));
                            if (cl > 0 && cl <= 16u * 1024u * 1024u) {
                                bridge->buffered_body.reserve(static_cast<std::size_t>(cl));
                            }
                        } catch (...) {
                        }
                    }

                    for (const char * key : {"Retry-After", "WWW-Authenticate", "X-Request-ID"}) {
                        if (r.has_header(key)) {
                            bridge->response_headers.emplace(key, r.get_header_value(key));
                        }
                    }
                    bridge->headers_ready = true;
                    cont = !bridge->cancelled;
                }
                bridge->cv_headers.notify_one();
                return cont;
            };

            auto make_content_receiver = [this, bridge]() {
                return [this, bridge,
                        guard = config.enable_repetition_guard
                                    ? std::make_shared<SseRepetitionGuard>(
                                          config.repetition_min_window, config.repetition_max_repeats)
                                    : std::shared_ptr<SseRepetitionGuard>{}](
                           const char * data, std::size_t len, std::size_t, std::size_t) -> bool {
                    if (bridge->is_sse && guard && len > 0) {
                        if (guard->feed(std::string_view(data, len))) {
                            static constexpr std::string_view kAbortSse =
                                "data: {\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"length\"}]}\n\ndata: [DONE]\n\n";
                            {
                                std::lock_guard lock(bridge->mu);
                                if (bridge->cancelled) {
                                    return false;
                                }
                                bridge->aborted_repetition = true;
                                bridge->pending_buf.append(kAbortSse);
                                bridge->finished = true;
                            }
                            bridge->cv_data.notify_one();
                            streams_aborted_repetition.fetch_add(1, std::memory_order_relaxed);
                            return false;
                        }
                    }
                    bool notify_data = false;
                    {
                        std::unique_lock lock(bridge->mu);
                        if (bridge->cancelled) {
                            return false;
                        }
                        if (bridge->is_streaming) {
                            if (len > 0) {
                                if (bridge->pending_buf.size() >= kMaxQueuedBytes) {
                                    bridge->space_waiter = true;
                                    bridge->cv_space.wait(lock, [&] {
                                        return bridge->cancelled || bridge->pending_buf.size() < kMaxQueuedBytes;
                                    });
                                    bridge->space_waiter = false;
                                    if (bridge->cancelled) {
                                        return false;
                                    }
                                }
                                bridge->pending_buf.append(data, len);
                                notify_data = true;
                            }
                        } else if (len > 0) {
                            bridge->buffered_body.append(data, len);
                        }
                    }
                    if (notify_data) {
                        bridge->cv_data.notify_one();
                    }
                    return true;
                };
            };

            up_req.content_receiver = make_content_receiver();

            httplib::Response up_res;
            httplib::Error err = httplib::Error::Success;
            bool ok = cli->send(up_req, up_res, err);

            bool should_retry = false;
            {
                std::lock_guard lock(bridge->mu);
                should_retry = (!ok && !bridge->headers_received && !bridge->cancelled && from_pool);
            }
            if (should_retry) {
                cli = make_fresh_client();
                {
                    std::lock_guard lock(bridge->mu);
                    bridge->active_cli = cli;
                }
                err = httplib::Error::Success;
                up_res = httplib::Response{};
                up_req.content_receiver = make_content_receiver();
                ok = cli->send(up_req, up_res, err);
            }

            bool was_cancelled = false;
            bool was_aborted_rep = false;
            {
                std::lock_guard lock(bridge->mu);
                was_cancelled = bridge->cancelled;
                was_aborted_rep = bridge->aborted_repetition;
                bridge->active_cli.reset();
                if (!ok && !was_aborted_rep) {
                    bridge->upstream_failed = true;
                    bridge->upstream_error = err;
                }
                bridge->headers_ready = true;
                bridge->finished = true;
            }
            const bool keep_open =
                ok && err == httplib::Error::Success && !was_cancelled && !was_aborted_rep &&
                !iequals(up_res.get_header_value("Connection"), "close");
            return_client(std::move(cli), keep_open);

            bridge->cv_headers.notify_one();
            bridge->cv_data.notify_one();
        });

        {
            std::unique_lock lock(bridge->mu);
            bridge->cv_headers.wait(lock, [&] { return bridge->headers_ready; });

            if (!bridge->headers_received && bridge->upstream_failed) {
                const httplib::Error err = bridge->upstream_error;
                lock.unlock();
                upstream_errors.fetch_add(1, std::memory_order_relaxed);
                if (err == httplib::Error::Read) {
                    write_json_error(res, 504, "llama.cpp response timed out");
                } else {
                    write_json_error(res, 502, "could not reach the llama.cpp server");
                }
                return;
            }

            res.status = bridge->status;
            for (const auto & [k, v] : bridge->response_headers) {
                res.set_header(k, v);
            }
            if (config.emit_stats_headers && opt_stats.has_value()) {
                res.set_header("X-AssistLexFlow-Saved-Bytes", std::to_string(opt_stats->bytes_delta()));
                res.set_header("X-AssistLexFlow-Opt-Us", std::to_string(opt_stats->duration_us));
            }

            if (bridge->is_streaming) {
                const std::string ct = bridge->content_type;
                res.set_chunked_content_provider(
                    ct,
                    [bridge, send_buf = std::string{}](std::size_t, httplib::DataSink & sink) mutable -> bool {
                        while (true) {
                            std::unique_lock qlock(bridge->mu);
                            bridge->cv_data.wait(qlock, [&] {
                                return !bridge->pending_buf.empty() || bridge->finished;
                            });
                            if (!bridge->pending_buf.empty()) {
                                send_buf.clear();
                                send_buf.swap(bridge->pending_buf);
                                const bool wake_producer = bridge->space_waiter;
                                qlock.unlock();
                                if (wake_producer) {
                                    bridge->cv_space.notify_one();
                                }
                                if (!sink.write(send_buf.data(), send_buf.size())) {
                                    bridge->cancel_and_abort();
                                    return false;
                                }
                                return true;
                            }
                            if (bridge->finished) {
                                qlock.unlock();
                                sink.done();
                                return true;
                            }
                        }
                    },
                    [bridge, lease](bool) {
                        bridge->cancel_and_abort();
                    });
                return;
            }

            bridge->cv_data.wait(lock, [&] { return bridge->finished; });
            const bool failed = bridge->upstream_failed;
            const httplib::Error err = bridge->upstream_error;
            const std::string ct = bridge->content_type;
            std::string body = std::move(bridge->buffered_body);
            lock.unlock();

            if (failed) {
                upstream_errors.fetch_add(1, std::memory_order_relaxed);
                if (err == httplib::Error::Read) {
                    write_json_error(res, 504, "llama.cpp response timed out");
                } else {
                    write_json_error(res, 502, "could not reach the llama.cpp server");
                }
                return;
            }

            res.set_content(std::move(body), ct);
        }
    }

    void start() {
        std::lock_guard lock(lifecycle_mu);
        if (running.load(std::memory_order_acquire)) {
            return;
        }
        if (accept_thread.joinable()) accept_thread.join();
        int port = 0;
        if (config.port == 0) {
            port = server->bind_to_any_port("127.0.0.1");
            if (port <= 0) {
                throw std::runtime_error("failed to bind relay server to loopback port");
            }
        } else {
            if (!server->bind_to_port("127.0.0.1", config.port)) {
                throw std::runtime_error("failed to bind relay server to requested port");
            }
            port = config.port;
        }
        if (port == upstream.port) {
            server->stop();
            throw std::invalid_argument("relay and upstream must use different ports");
        }
        bound_port = static_cast<std::uint16_t>(port);
        try {
            if (work_threads.empty()) {
                work_stopping = false;
                start_worker_pool();
            }
            running.store(true, std::memory_order_release);
            accept_thread = std::thread([this]() {
                server->listen_after_bind();
                running.store(false, std::memory_order_release);
                running.notify_all();
            });
        } catch (...) {
            running.store(false, std::memory_order_release);
            server->stop();
            stop_worker_pool();
            throw;
        }
    }

    void stop() {
        std::lock_guard lock(lifecycle_mu);
        if (server) {
            server->stop();
        }
        if (accept_thread.joinable()) {
            accept_thread.join();
        }
        stop_worker_pool();
        {
            std::lock_guard plock(pool_mu);
            client_pool.clear();
        }
        running.store(false, std::memory_order_release);
    }

    RelayStatsSnapshot snapshot() const noexcept {
        return {
            requests_total.load(std::memory_order_relaxed),
            requests_active.load(std::memory_order_relaxed),
            requests_rejected_capacity.load(std::memory_order_relaxed),
            requests_rejected_size.load(std::memory_order_relaxed),
            upstream_errors.load(std::memory_order_relaxed),
            bytes_in_total.load(std::memory_order_relaxed),
            bytes_out_total.load(std::memory_order_relaxed),
            bytes_saved_total.load(std::memory_order_relaxed),
            tool_outputs_compacted_total.load(std::memory_order_relaxed),
            tool_outputs_deduplicated_total.load(std::memory_order_relaxed),
            optimization_us_total.load(std::memory_order_relaxed),
            streams_aborted_repetition.load(std::memory_order_relaxed),
        };
    }
};

RelayServer::RelayServer(RelayConfig config) {
    if (config.max_connections < 1 || config.max_body_bytes < 1 || config.timeout_ms < 1) {
        throw std::invalid_argument("relay limits and timeout must be positive");
    }
    ParsedLoopbackUrl upstream = parse_loopback_http_url(config.upstream);
    if (config.port != 0 && config.port == upstream.port) {
        throw std::invalid_argument("relay and upstream must use different ports");
    }
    impl_ = std::make_unique<Impl>(std::move(config), std::move(upstream));
}

RelayServer::~RelayServer() = default;

void RelayServer::start() {
    impl_->start();
}

void RelayServer::stop() {
    impl_->stop();
}

void RelayServer::serve_forever() {
    start();
    impl_->running.wait(true, std::memory_order_acquire);
}

bool RelayServer::is_running() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}

std::uint16_t RelayServer::port() const noexcept {
    return impl_->bound_port;
}

std::string RelayServer::base_url() const {
    return "http://127.0.0.1:" + std::to_string(impl_->bound_port) + "/v1";
}

RelayStatsSnapshot RelayServer::stats() const noexcept {
    return impl_->snapshot();
}

void RelayServer::set_activity_callback(std::function<void()> cb) {
    const bool has_cb = static_cast<bool>(cb);
    {
        std::lock_guard<std::mutex> lock(impl_->activity_mu);
        impl_->activity_cb = std::move(cb);
    }
    impl_->has_activity_cb.store(has_cb, std::memory_order_release);
}

}  // namespace assistlexflow
