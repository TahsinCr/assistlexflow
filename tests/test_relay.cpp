#include "test_harness.hpp"

#include "assistlexflow/client.hpp"
#include "assistlexflow/relay.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using assistlexflow::RelayConfig;
using assistlexflow::RelayServer;

namespace {

#ifdef _WIN32
using TestSocket = SOCKET;
constexpr TestSocket kInvalidTestSocket = INVALID_SOCKET;
inline void close_test_socket(TestSocket s) { ::closesocket(s); }
inline int test_send(TestSocket s, const char * data, std::size_t len) {
    return ::send(s, data, static_cast<int>(len), 0);
}
inline int test_recv(TestSocket s, char * buf, std::size_t len) {
    return ::recv(s, buf, static_cast<int>(len), 0);
}
#else
using TestSocket = int;
constexpr TestSocket kInvalidTestSocket = -1;
inline void close_test_socket(TestSocket s) { ::close(s); }
inline ssize_t test_send(TestSocket s, const char * data, std::size_t len) {
    return ::send(s, data, len, 0);
}
inline ssize_t test_recv(TestSocket s, char * buf, std::size_t len) {
    return ::recv(s, buf, len, 0);
}
#endif

class MockUpstream {
public:
    MockUpstream() {
        server_.Get("/v1/models", [](const httplib::Request &, httplib::Response & res) {
            res.status = 200;
            res.set_content(R"({"data":[{"id":"local"}]})", "application/json");
        });

        server_.Post("/v1/chat/completions", [this](const httplib::Request & req, httplib::Response & res) {
            {
                std::lock_guard lock(mu_);
                last_path_ = req.path;
                last_auth_ = req.get_header_value("Authorization");
                last_body_ = req.body;
                request_count_.fetch_add(1, std::memory_order_relaxed);
            }

            if (req.body == "stream") {
                res.status = 200;
                res.set_chunked_content_provider(
                    "text/event-stream",
                    [this, step = 0](std::size_t, httplib::DataSink & sink) mutable -> bool {
                        if (step == 0) {
                            ++step;
                            const std::string first = "data: {\"first\":true}\n\n";
                            return sink.write(first.data(), first.size());
                        }
                        if (step == 1) {
                            ++step;
                            std::unique_lock lock(mu_);
                            cv_.wait_for(lock, std::chrono::seconds(5), [&] { return allow_finish_; });
                            const std::string done = "data: [DONE]\n\n";
                            if (!sink.write(done.data(), done.size())) return false;
                            sink.done();
                            return true;
                        }
                        sink.done();
                        return true;
                    });
                return;
            }
            if (req.body == "slow_stream") {
                res.status = 200;
                res.set_chunked_content_provider(
                    "text/event-stream",
                    [this](std::size_t, httplib::DataSink & sink) -> bool {
                        for (int i = 0; i < 40; ++i) {
                            std::string ev = "data: {\"seq\":" + std::to_string(i) + "}\n\n";
                            if (!sink.write(ev.data(), ev.size())) {
                                stream_aborted_.store(true, std::memory_order_release);
                                return false;
                            }
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        }
                        const std::string done = "data: [DONE]\n\n";
                        if (!sink.write(done.data(), done.size())) {
                            stream_aborted_.store(true, std::memory_order_release);
                            return false;
                        }
                        sink.done();
                        return true;
                    },
                    [this](bool success) {
                        if (!success) {
                            stream_aborted_.store(true, std::memory_order_release);
                        }
                    });
                return;
            }
            if (req.body == "error") {
                res.status = 429;
                res.set_content(R"({"error":{"message":"busy"}})", "application/json");
                return;
            }
            res.status = 200;
            res.set_content(req.body, "application/json");
        });

        port_ = static_cast<std::uint16_t>(server_.bind_to_any_port("127.0.0.1"));
        thread_ = std::thread([this]() { server_.listen_after_bind(); });
    }

    ~MockUpstream() {
        release_stream();
        server_.stop();
        if (thread_.joinable()) thread_.join();
    }

    void release_stream() {
        {
            std::lock_guard lock(mu_);
            allow_finish_ = true;
        }
        cv_.notify_all();
    }

    std::uint16_t port() const noexcept { return port_; }
    int request_count() const noexcept { return request_count_.load(std::memory_order_relaxed); }
    bool stream_aborted() const noexcept { return stream_aborted_.load(std::memory_order_acquire); }

    std::string last_path() {
        std::lock_guard lock(mu_);
        return last_path_;
    }
    std::string last_auth() {
        std::lock_guard lock(mu_);
        return last_auth_;
    }
    std::string last_body() {
        std::lock_guard lock(mu_);
        return last_body_;
    }

private:
    httplib::Server server_;
    std::uint16_t port_ = 0;
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool allow_finish_ = false;
    std::atomic<int> request_count_{0};
    std::atomic<bool> stream_aborted_{false};
    std::string last_path_;
    std::string last_auth_;
    std::string last_body_;
};

}  // namespace

ALF_TEST(relay_rejects_non_loopback_upstream) {
    RelayConfig cfg;
    cfg.upstream = "http://example.com:8080";
    bool threw = false;
    try {
        RelayServer srv(cfg);
    } catch (const std::invalid_argument &) {
        threw = true;
    }
    ALF_CHECK(threw);
}

ALF_TEST(relay_transparent_chat_models_and_upstream_error) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;

    RelayServer relay(cfg);
    relay.start();

    httplib::Client cli("127.0.0.1", relay.port());
    const std::string body = R"({ "messages": [], "model": "local" })";
    httplib::Headers hdrs = {{"Authorization", "Bearer test"}};
    auto res = cli.Post("/v1/chat/completions", hdrs, body, "application/json");
    ALF_CHECK(res && res->status == 200);
    ALF_CHECK_EQ(res->body, body);
    ALF_CHECK_EQ(upstream.last_path(), "/v1/chat/completions");
    ALF_CHECK_EQ(upstream.last_auth(), "Bearer test");

    auto models = cli.Get("/v1/models");
    ALF_CHECK(models && models->status == 200);

    auto err = cli.Post("/v1/chat/completions", "error", "application/json");
    ALF_CHECK(err && err->status == 429);
    ALF_CHECK_EQ(err->body, R"({"error":{"message":"busy"}})");

    relay.stop();
}

ALF_TEST(relay_optimizes_configured_tool_json_and_tracks_stats) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;
    cfg.emit_stats_headers = true;
    cfg.optimization.compact_tools.insert("lookup");

    RelayServer relay(cfg);
    relay.start();

    const nlohmann::json req = {
        {"messages", {
            {
                {"role", "assistant"},
                {"tool_calls", {{{"id", "id1"}, {"type", "function"}, {"function", {{"name", "lookup"}}}}}},
            },
            {{"role", "tool"}, {"tool_call_id", "id1"}, {"content", R"({ "x": 1 })"}},
        }},
    };

    httplib::Client cli("127.0.0.1", relay.port());
    auto res = cli.Post("/v1/chat/completions", req.dump(), "application/json");
    ALF_CHECK(res && res->status == 200);
    ALF_CHECK(res->has_header("X-AssistLexFlow-Saved-Bytes"));

    auto echoed = nlohmann::json::parse(res->body);
    ALF_CHECK_EQ(echoed["messages"][1]["content"].get<std::string>(), R"({"x":1})");

    const auto stats = relay.stats();
    ALF_CHECK_EQ(stats.tool_outputs_compacted_total, 1u);
    ALF_CHECK(stats.bytes_saved_total > 0u);

    auto stats_res = cli.Get("/v1/stats");
    ALF_CHECK(stats_res && stats_res->status == 200);
    auto stats_json = nlohmann::json::parse(stats_res->body);
    ALF_CHECK_EQ(stats_json["tool_outputs_compacted_total"].get<std::uint64_t>(), 1u);

    relay.stop();
}

ALF_TEST(relay_streams_first_sse_chunk_immediately_and_enforces_max_connections) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;
    cfg.max_connections = 1;

    RelayServer relay(cfg);
    relay.start();

    std::mutex mu;
    std::condition_variable cv;
    bool got_first = false;
    std::string collected;
    int stream_status = 0;

    std::thread stream_client([&]() {
        httplib::Client cli("127.0.0.1", relay.port());
        cli.set_read_timeout(std::chrono::seconds(5));
        httplib::Request req;
        req.method = "POST";
        req.path = "/v1/chat/completions";
        req.body = "stream";
        req.set_header("Content-Type", "application/json");
        req.response_handler = [&](const httplib::Response & r) {
            stream_status = r.status;
            return true;
        };
        req.content_receiver = [&](const char * data, std::size_t len, std::size_t, std::size_t) {
            {
                std::lock_guard lock(mu);
                collected.append(data, len);
                if (collected.find("{\"first\":true}") != std::string::npos) {
                    got_first = true;
                }
            }
            cv.notify_all();
            return true;
        };
        httplib::Response r;
        httplib::Error err = httplib::Error::Success;
        cli.send(req, r, err);
    });

    {
        std::unique_lock lock(mu);
        ALF_CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&] { return got_first; }));
    }

    // While the SSE stream is still open, max_connections=1 must return 503 immediately.
    httplib::Client second("127.0.0.1", relay.port());
    auto busy = second.Get("/v1/models");
    ALF_CHECK(busy && busy->status == 503);

    upstream.release_stream();
    stream_client.join();

    ALF_CHECK_EQ(stream_status, 200);
    ALF_CHECK(collected.find("data: [DONE]") != std::string::npos);

    relay.stop();
}

ALF_TEST(relay_enforces_body_limit_and_returns_404_for_unknown_routes) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;
    cfg.max_body_bytes = 2;

    RelayServer relay(cfg);
    relay.start();

    httplib::Client cli("127.0.0.1", relay.port());
    auto too_big = cli.Post("/v1/chat/completions", "abc", "application/json");
    ALF_CHECK(too_big && too_big->status == 413);

    auto unknown = cli.Get("/slots");
    ALF_CHECK(unknown && unknown->status == 404);
    ALF_CHECK_EQ(upstream.request_count(), 0);

    relay.stop();
}

ALF_TEST(relay_accepts_chunked_post_body_and_enforces_limit) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;
    cfg.max_body_bytes = 32;

    RelayServer relay(cfg);
    relay.start();

    auto send_chunked = [&](const std::string & payload) -> std::string {
        TestSocket fd = ::socket(AF_INET, SOCK_STREAM, 0);
        ALF_CHECK(fd != kInvalidTestSocket);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(relay.port());
        ALF_CHECK_EQ(::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)), 0);

        std::ostringstream oss;
        oss << "POST /v1/chat/completions HTTP/1.1\r\n"
            << "Host: 127.0.0.1:" << relay.port() << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Transfer-Encoding: chunked\r\n"
            << "Connection: close\r\n\r\n"
            << std::hex << payload.size() << "\r\n" << payload << "\r\n0\r\n\r\n";
        const std::string req = oss.str();
        ALF_CHECK(test_send(fd, req.data(), req.size()) == static_cast<decltype(test_send(fd, req.data(), req.size()))>(req.size()));

        std::string resp;
        char buf[1024];
        while (true) {
            const auto n = test_recv(fd, buf, sizeof(buf));
            if (n <= 0) break;
            resp.append(buf, static_cast<std::size_t>(n));
        }
        close_test_socket(fd);
        return resp;
    };

    const std::string ok_resp = send_chunked(R"({"messages":[]})");
    ALF_CHECK(ok_resp.rfind("HTTP/1.1 200", 0) == 0);
    ALF_CHECK(ok_resp.find(R"({"messages":[]})") != std::string::npos);

    const std::string big_resp = send_chunked(std::string(64, 'x'));
    ALF_CHECK(big_resp.rfind("HTTP/1.1 413", 0) == 0);

    relay.stop();
}

ALF_TEST(relay_retries_once_on_stale_pooled_keepalive_socket) {
    // Raw socket server: serves request 1 and closes its side while pooled client stays idle,
    // then serves request 2 on a fresh connection.
    TestSocket listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ALF_CHECK(listen_fd != kInvalidTestSocket);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    ALF_CHECK_EQ(::bind(listen_fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)), 0);
    ALF_CHECK_EQ(::listen(listen_fd, 4), 0);
    socklen_t len = sizeof(addr);
    ALF_CHECK_EQ(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len), 0);
    const std::uint16_t up_port = ntohs(addr.sin_port);

    std::atomic<int> served{0};
    std::thread server_thread([&]() {
        for (int i = 0; i < 2; ++i) {
            TestSocket cfd = ::accept(listen_fd, nullptr, nullptr);
            if (cfd == kInvalidTestSocket) break;
            char buf[2048];
            (void)test_recv(cfd, buf, sizeof(buf));
            const std::string body = R"({"n":)" + std::to_string(i + 1) + "}";
            // Deliberately omit Connection: close on reply 1 so relay pools it, then drop socket.
            const std::string resp =
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            (void)test_send(cfd, resp.data(), resp.size());
#ifdef _WIN32
            ::shutdown(cfd, SD_SEND);
#else
            ::shutdown(cfd, SHUT_WR);
#endif
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            close_test_socket(cfd);
            served.fetch_add(1, std::memory_order_relaxed);
        }
    });

    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(up_port);
    cfg.port = 0;
    RelayServer relay(cfg);
    relay.start();

    try {
        httplib::Client cli("127.0.0.1", relay.port());
        auto r1 = cli.Post("/v1/chat/completions", R"({"a":1})", "application/json");
        ALF_CHECK(r1 && r1->status == 200);
        for (int wait_ms = 0; wait_ms < 500 && served.load(std::memory_order_relaxed) < 1; wait_ms += 10) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        auto r2 = cli.Post("/v1/chat/completions", R"({"a":2})", "application/json");
        ALF_CHECK(r2 && r2->status == 200);
        ALF_CHECK_EQ(r2->body, R"({"n":2})");

        relay.stop();
        close_test_socket(listen_fd);
        if (server_thread.joinable()) server_thread.join();
        ALF_CHECK_EQ(served.load(), 2);
    } catch (...) {
        relay.stop();
        close_test_socket(listen_fd);
        if (server_thread.joinable()) server_thread.join();
        throw;
    }
}

ALF_TEST(relay_propagates_client_disconnect_to_upstream_stream) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;

    RelayServer relay(cfg);
    relay.start();

    TestSocket fd = ::socket(AF_INET, SOCK_STREAM, 0);
    ALF_CHECK(fd != kInvalidTestSocket);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(relay.port());
    ALF_CHECK_EQ(::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)), 0);

    const std::string body = "slow_stream";
    std::ostringstream oss;
    oss << "POST /v1/chat/completions HTTP/1.1\r\n"
        << "Host: 127.0.0.1:" << relay.port() << "\r\n"
        << "Content-Type: application/json\r\n"
        << "Content-Length: " << body.size() << "\r\n\r\n"
        << body;
    const std::string req = oss.str();
    ALF_CHECK(test_send(fd, req.data(), req.size()) == static_cast<decltype(test_send(fd, req.data(), req.size()))>(req.size()));

    char buf[512];
    const auto n = test_recv(fd, buf, sizeof(buf));
    ALF_CHECK(n > 0);
    close_test_socket(fd); // simulate immediate barge-in disconnect

    for (int i = 0; i < 40 && !upstream.stream_aborted(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    ALF_CHECK(upstream.stream_aborted());

    relay.stop();
}

ALF_TEST(relay_handles_concurrent_sse_streams_under_load) {
    MockUpstream upstream;
    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(upstream.port());
    cfg.port = 0;
    cfg.max_connections = 8;

    RelayServer relay(cfg);
    relay.start();

    constexpr int kStreams = 4;
    std::atomic<int> completed{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < kStreams; ++i) {
        threads.emplace_back([&]() {
            httplib::Client cli("127.0.0.1", relay.port());
            cli.set_read_timeout(std::chrono::seconds(5));
            std::string received;
            httplib::Request req;
            req.method = "POST";
            req.path = "/v1/chat/completions";
            req.body = "stream";
            req.set_header("Content-Type", "application/json");
            req.content_receiver = [&](const char * data, std::size_t len, std::size_t, std::size_t) {
                received.append(data, len);
                return true;
            };
            httplib::Response r;
            httplib::Error err = httplib::Error::Success;
            if (cli.send(req, r, err) && r.status == 200 &&
                received.find("data: [DONE]") != std::string::npos) {
                completed.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    upstream.release_stream();
    for (auto & t : threads) t.join();

    ALF_CHECK_EQ(completed.load(), kStreams);
    relay.stop();
}

ALF_TEST(relay_aborts_runaway_sse_repetition_loop_cleanly) {
    httplib::Server srv;
    srv.Post("/v1/chat/completions", [](const httplib::Request & req, httplib::Response & res) {
        const auto body = nlohmann::json::parse(req.body, nullptr, false);
        const std::string mode =
            (body.is_object() && body.contains("mode")) ? body["mode"].get<std::string>() : "repeat";
        if (mode == "chunked_json") {
            res.set_chunked_content_provider(
                "application/json",
                [i = 0](std::size_t, httplib::DataSink & sink) mutable -> bool {
                    if (i >= 12) {
                        sink.done();
                        return true;
                    }
                    const std::string line =
                        "data: {\"choices\":[{\"delta\":{\"content\":\"Bu bir sonsuz tekrar cumlesi. \"}}]}\n";
                    ++i;
                    return sink.write(line.data(), line.size());
                });
            return;
        }
        res.set_chunked_content_provider(
            "text/event-stream",
            [mode, i = 0](std::size_t, httplib::DataSink & sink) mutable -> bool {
                if (i >= 20) {
                    static constexpr char kDone[] = "data: [DONE]\n\n";
                    sink.write(kDone, sizeof(kDone) - 1);
                    sink.done();
                    return true;
                }
                nlohmann::json ev;
                if (mode == "repeat") {
                    ev = {{"choices", {{{"index", 0}, {"delta", {{"content", "Bu bir sonsuz tekrar cumlesi. "}}}}}}};
                } else if (mode == "tools") {
                    ev = {{"choices", {{{"index", 0}, {"delta", {{"tool_calls", {{{"index", 0}, {"function", {{"arguments", "Bu bir sonsuz tekrar cumlesi. "}}}}}}}}}}}};
                } else {
                    ev = {{"choices", {{{"index", 0}, {"delta", {{"content", "Kelime " + std::to_string(i) + " farkli metin icerigi. "}}}}}}};
                }
                const std::string line = "data: " + ev.dump() + "\n\n";
                ++i;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                return sink.write(line.data(), line.size());
            });
    });
    const int up_port = srv.bind_to_any_port("127.0.0.1");
    ALF_CHECK(up_port > 0);
    std::thread srv_thread([&]() { srv.listen_after_bind(); });

    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(up_port);
    cfg.port = 0;
    cfg.enable_repetition_guard = true;
    cfg.repetition_min_window = 24;
    cfg.repetition_max_repeats = 4;

    RelayServer relay(cfg);
    relay.start();

    auto run_stream = [&](const std::string & mode, std::string & out_sse) {
        httplib::Client cli("127.0.0.1", relay.port());
        cli.set_read_timeout(std::chrono::seconds(5));
        httplib::Request req;
        req.method = "POST";
        req.path = "/v1/chat/completions";
        req.body = R"({"mode":")" + mode + R"(","stream":true})";
        req.set_header("Content-Type", "application/json");
        req.content_receiver = [&](const char * data, std::size_t len, std::size_t, std::size_t) {
            out_sse.append(data, len);
            return true;
        };
        httplib::Response r;
        httplib::Error err = httplib::Error::Success;
        ALF_CHECK(cli.send(req, r, err));
        ALF_CHECK_EQ(r.status, 200);
    };

    std::string normal_sse;
    run_stream("normal", normal_sse);
    ALF_CHECK(normal_sse.find("data: [DONE]") != std::string::npos);
    ALF_CHECK_EQ(relay.stats().streams_aborted_repetition, 0u);

    std::string tool_sse;
    run_stream("tools", tool_sse);
    ALF_CHECK(tool_sse.find("data: [DONE]") != std::string::npos);
    ALF_CHECK_EQ(relay.stats().streams_aborted_repetition, 0u);

    std::string rep_sse;
    run_stream("repeat", rep_sse);
    ALF_CHECK(rep_sse.find("\"finish_reason\":\"length\"") != std::string::npos);
    ALF_CHECK(rep_sse.find("data: [DONE]") != std::string::npos);
    ALF_CHECK_EQ(relay.stats().streams_aborted_repetition, 1u);

    std::string chunked_json;
    run_stream("chunked_json", chunked_json);
    ALF_CHECK_EQ(relay.stats().streams_aborted_repetition, 1u);

    relay.stop();
    srv.stop();
    if (srv_thread.joinable()) srv_thread.join();
}

ALF_TEST(relay_forwards_props_endpoint) {
    using namespace assistlexflow;

    httplib::Server upstream;
    upstream.Get("/props", [](const httplib::Request &, httplib::Response & res) {
        res.set_content(R"({"default_generation_settings":{"n_ctx":65536}})", "application/json");
    });
    const int up_port = upstream.bind_to_any_port("127.0.0.1");
    ALF_CHECK(up_port > 0);
    std::thread srv_thread([&]() { upstream.listen_after_bind(); });

    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(up_port);
    cfg.port = 0;
    RelayServer relay(cfg);
    relay.start();

    httplib::Client cli("127.0.0.1", relay.port());
    auto r = cli.Get("/props");
    ALF_CHECK(r && r->status == 200);
    ALF_CHECK(r->body.find("65536") != std::string::npos);

    relay.stop();
    upstream.stop();
    if (srv_thread.joinable()) srv_thread.join();
}

ALF_TEST(relay_burst_sse_ordering_and_chat_endpoint_fast_paths) {
    using assistlexflow::ChatEndpoint;

    std::atomic<int> health_calls{0};
    httplib::Server upstream;
    upstream.Get("/health", [&](const httplib::Request &, httplib::Response & res) {
        if (health_calls.fetch_add(1) == 0) {
            res.status = 503;
            res.set_content(R"({"error":"loading"})", "application/json");
        } else {
            res.status = 200;
            res.set_content(R"({"status":"ok"})", "application/json");
        }
    });
    upstream.Post("/v1/chat/completions", [](const httplib::Request & req, httplib::Response & res) {
        const auto parsed = nlohmann::json::parse(req.body, nullptr, false);
        if (!parsed.is_object()) {
            res.status = 400;
            res.set_content(R"({"error":"bad json"})", "application/json");
            return;
        }
        const bool want_stream = parsed.value("stream", false);
        if (!want_stream) {
            res.status = 200;
            res.set_content(req.body, "application/json");
            return;
        }
        const std::string mode = parsed.value("mode", "burst");
        res.set_chunked_content_provider(
            "text/event-stream",
            [mode, i = 0](std::size_t, httplib::DataSink & sink) mutable -> bool {
                if (mode == "escaped_repeat") {
                    if (i >= 16) {
                        static constexpr char kDone[] = "data: [DONE]\n\n";
                        sink.write(kDone, sizeof(kDone) - 1);
                        sink.done();
                        return true;
                    }
                    const std::string line =
                        "data: {\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Line \\\"quoted\\\" repeat block.\\n\"}}]}\n\n";
                    ++i;
                    return sink.write(line.data(), line.size());
                }
                if (i >= 64) {
                    static constexpr char kDone[] = "data: [DONE]\n\n";
                    sink.write(kDone, sizeof(kDone) - 1);
                    sink.done();
                    return true;
                }
                // Mix CRLF and LF single-line frames to exercise both fast and fallback SSE paths.
                const std::string line =
                    "data: {\"seq\":" + std::to_string(i) + ",\"choices\":[{\"delta\":{\"content\":\"t" +
                    std::to_string(i) + "\"}}]}" + ((i % 2 == 0) ? "\r\n\r\n" : "\n\n");
                ++i;
                return sink.write(line.data(), line.size());
            });
    });

    const int up_port = upstream.bind_to_any_port("127.0.0.1");
    ALF_CHECK(up_port > 0);
    std::thread srv_thread([&]() { upstream.listen_after_bind(); });

    RelayConfig cfg;
    cfg.upstream = "http://127.0.0.1:" + std::to_string(up_port);
    cfg.port = 0;
    cfg.enable_repetition_guard = true;
    cfg.repetition_min_window = 20;
    cfg.repetition_max_repeats = 4;

    RelayServer relay(cfg);
    relay.start();

    ChatEndpoint endpoint(relay.base_url(), std::nullopt, 5000);
    // Health transitions cleanly from 503 -> 200 on reused keep-alive client.
    ALF_CHECK(!endpoint.health(500));
    ALF_CHECK(endpoint.health(500));

    // complete() fast-path stream flag injection (absent, true->false, already false, invalid JSON)
    const auto c1 = endpoint.complete(R"({"messages":[{"role":"user","content":"hi"}]})");
    ALF_CHECK_EQ(c1.status, 200);
    ALF_CHECK_EQ(nlohmann::json::parse(c1.body)["stream"].get<bool>(), false);

    const auto c2 = endpoint.complete(R"({"messages":[],"stream":true})");
    ALF_CHECK_EQ(nlohmann::json::parse(c2.body)["stream"].get<bool>(), false);

    bool threw_invalid = false;
    try {
        (void)endpoint.complete(R"({"messages":[bad]})");
    } catch (const std::exception &) {
        threw_invalid = true;
    }
    ALF_CHECK(threw_invalid);

    // Burst 64 SSE frames through double-buffered relay + zero-copy ChatEndpoint
    int seen = 0;
    endpoint.stream_chat(R"({"messages":[],"mode":"burst"})", [&](std::string_view chunk) {
        const auto j = nlohmann::json::parse(chunk);
        ALF_CHECK_EQ(j["seq"].get<int>(), seen);
        ++seen;
        return true;
    });
    ALF_CHECK_EQ(seen, 64);

    // Escaped content repetition triggers SseRepetitionGuard fast path cleanly
    bool saw_length_finish = false;
    endpoint.stream_chat(R"({"messages":[],"mode":"escaped_repeat"})", [&](std::string_view chunk) {
        if (chunk.find("\"finish_reason\":\"length\"") != std::string_view::npos) {
            saw_length_finish = true;
        }
        return true;
    });
    ALF_CHECK(saw_length_finish);
    ALF_CHECK_EQ(relay.stats().streams_aborted_repetition, 1u);

    relay.stop();
    upstream.stop();
    if (srv_thread.joinable()) srv_thread.join();
}
