#include "bench_common.hpp"

#include "assistlexflow/optimizer.hpp"
#include "assistlexflow/relay.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace assistlexflow::bench {
namespace {

std::string build_synthetic_request(std::size_t target_bytes) {
    nlohmann::json tools = nlohmann::json::array();
    for (int i = 11; i >= 0; --i) {
        tools.push_back({
            {"type", "function"},
            {"function", {
                {"name", "tool_" + std::to_string(i)},
                {"description", "Synthetic benchmark tool"},
                {"parameters", {
                    {"$schema", "http://json-schema.org/draft-07/schema#"},
                    {"title", ""},
                    {"type", "object"},
                    {"properties", {{"q", {{"type", "string"}, {"description", "Query"}}}}},
                    {"required", {"q"}},
                    {"additionalProperties", true},
                }},
            }},
        });
    }

    nlohmann::json messages = nlohmann::json::array();
    messages.push_back({
        {"role", "system"},
        {"content", "System header   \n\n\n\nFollow instructions carefully.\n```cpp\nint x = 1;\n\n\nreturn x;\n```\n"},
    });

    nlohmann::json big_obj = {{"status", "ok"}, {"rows", nlohmann::json::array()}};
    for (int i = 0; i < 12; ++i) {
        big_obj["rows"].push_back({
            {"id", i},
            {"label", "warehouse-item"},
            {"active", true},
        });
    }
    const std::string pretty = big_obj.dump(2);

    std::size_t approx = 0;
    int idx = 0;
    while (approx < target_bytes) {
        const std::string cid = "call_" + std::to_string(idx);
        messages.push_back({
            {"role", "assistant"},
            {"tool_calls", {{
                {"id", cid},
                {"type", "function"},
                {"function", {{"name", "tool_0"}, {"arguments", "{ \"q\": \"x\" }"}}},
            }}},
        });
        messages.push_back({
            {"role", "tool"},
            {"tool_call_id", cid},
            {"content", pretty},
        });
        approx += pretty.size() + 128;
        ++idx;
    }

    nlohmann::json req = {
        {"model", "local"},
        {"messages", std::move(messages)},
        {"tools", std::move(tools)},
    };
    return req.dump();
}

nlohmann::json bench_optimizer_profile(
    const char * profile_name,
    const OptimizationConfig & cfg,
    const std::string & payload,
    int iterations
) {
    RequestOptimizer opt(cfg);
    // Warmup
    for (int i = 0; i < 5; ++i) {
        (void)opt.optimize(payload);
    }

    std::vector<double> us;
    us.reserve(static_cast<std::size_t>(iterations));
    std::size_t out_bytes = 0;
    for (int i = 0; i < iterations; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        auto res = opt.optimize(payload);
        const auto t1 = std::chrono::steady_clock::now();
        out_bytes = res.body.size();
        us.push_back(std::chrono::duration<double, std::micro>(t1 - t0).count());
    }

    const double p50 = percentile(us, 50.0);
    const double p95 = percentile(us, 95.0);
    const double p99 = percentile(us, 99.0);
    const double mb_in = static_cast<double>(payload.size()) / (1024.0 * 1024.0);
    const double throughput_mb_s = (p50 > 0.0) ? (mb_in / (p50 / 1e6)) : 0.0;

    return {
        {"profile", profile_name},
        {"bytes_in", payload.size()},
        {"bytes_out", out_bytes},
        {"iterations", iterations},
        {"p50_us", p50},
        {"p95_us", p95},
        {"p99_us", p99},
        {"throughput_mb_s", throughput_mb_s},
    };
}

}  // namespace

nlohmann::json run_micro_benchmarks() {
    nlohmann::json optimizer_rows = nlohmann::json::array();

    struct SizeSpec {
        const char * label;
        std::size_t target;
        int iters;
    };
    static constexpr SizeSpec kSizes[] = {
        {"1KB", 1024, 500},
        {"16KB", 16 * 1024, 250},
        {"128KB", 128 * 1024, 60},
        {"1MB", 1024 * 1024, 15},
    };

    OptimizationConfig passthrough_cfg;

    OptimizationConfig compact_cfg;
    compact_cfg.compact_all_tool_json = true;

    OptimizationConfig full_cfg;
    full_cfg.compact_all_tool_json = true;
    full_cfg.compact_tool_arguments = true;
    full_cfg.compact_tool_schemas = true;
    full_cfg.sort_tools_canonically = true;
    full_cfg.prune_redundant_schema_fields = true;
    full_cfg.deduplicate_tool_outputs = true;
    full_cfg.dedup_min_bytes = 128;
    full_cfg.normalize_text_whitespace = true;
    full_cfg.ensure_cache_prompt = true;

    for (const auto & sz : kSizes) {
        const std::string payload = build_synthetic_request(sz.target);
        for (const auto & [name, cfg] : {
                 std::pair<const char *, const OptimizationConfig *>{"passthrough", &passthrough_cfg},
                 std::pair<const char *, const OptimizationConfig *>{"compact_only", &compact_cfg},
                 std::pair<const char *, const OptimizationConfig *>{"full_pipeline", &full_cfg},
             }) {
            auto row = bench_optimizer_profile(name, *cfg, payload, sz.iters);
            row["size_bucket"] = sz.label;
            optimizer_rows.push_back(std::move(row));
        }
    }

    // Relay loopback overhead and 8-stream concurrent SSE throughput.
    httplib::Server mock_upstream;
    mock_upstream.Post("/v1/chat/completions", [](const httplib::Request & req, httplib::Response & res) {
        if (req.body == "sse_bench") {
            res.status = 200;
            res.set_chunked_content_provider("text/event-stream", [](std::size_t, httplib::DataSink & sink) {
                for (int i = 0; i < 20; ++i) {
                    const std::string ev = "data: {\"choices\":[{\"delta\":{\"content\":\"tok\"}}]}\n\n";
                    if (!sink.write(ev.data(), ev.size())) return false;
                }
                const std::string done = "data: [DONE]\n\n";
                if (!sink.write(done.data(), done.size())) return false;
                sink.done();
                return true;
            });
            return;
        }
        res.status = 200;
        res.set_content(R"({"choices":[{"message":{"content":"ok"}}]})", "application/json");
    });

    const int up_port = mock_upstream.bind_to_any_port("127.0.0.1");
    std::thread up_thread([&]() { mock_upstream.listen_after_bind(); });

    RelayConfig rcfg;
    rcfg.upstream = "http://127.0.0.1:" + std::to_string(up_port);
    rcfg.port = 0;
    rcfg.max_connections = 16;
    RelayServer relay(rcfg);
    relay.start();

    const std::string small_req = R"({"model":"local","messages":[{"role":"user","content":"ping"}]})";

    httplib::Client direct_cli("127.0.0.1", up_port);
    direct_cli.set_keep_alive(true);
    direct_cli.set_tcp_nodelay(true);
    httplib::Client relay_cli("127.0.0.1", relay.port());
    relay_cli.set_keep_alive(true);
    relay_cli.set_tcp_nodelay(true);

    for (int i = 0; i < 10; ++i) {
        (void)direct_cli.Post("/v1/chat/completions", small_req, "application/json");
        (void)relay_cli.Post("/v1/chat/completions", small_req, "application/json");
    }

    constexpr int kRelayIters = 200;
    std::vector<double> direct_us, relay_us;
    direct_us.reserve(kRelayIters);
    relay_us.reserve(kRelayIters);
    for (int i = 0; i < kRelayIters; ++i) {
        const auto d0 = std::chrono::steady_clock::now();
        auto dr = direct_cli.Post("/v1/chat/completions", small_req, "application/json");
        const auto d1 = std::chrono::steady_clock::now();
        if (dr && dr->status == 200) {
            direct_us.push_back(std::chrono::duration<double, std::micro>(d1 - d0).count());
        }

        const auto r0 = std::chrono::steady_clock::now();
        auto rr = relay_cli.Post("/v1/chat/completions", small_req, "application/json");
        const auto r1 = std::chrono::steady_clock::now();
        if (rr && rr->status == 200) {
            relay_us.push_back(std::chrono::duration<double, std::micro>(r1 - r0).count());
        }
    }

    // 8-stream concurrent SSE fan-out through relay.
    constexpr int kStreams = 8;
    constexpr int kRoundsPerStream = 10;
    std::atomic<int> sse_ok{0};
    const auto sse_t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> workers;
    for (int s = 0; s < kStreams; ++s) {
        workers.emplace_back([&]() {
            httplib::Client cli("127.0.0.1", relay.port());
            cli.set_keep_alive(true);
            cli.set_tcp_nodelay(true);
            for (int r = 0; r < kRoundsPerStream; ++r) {
                std::string received;
                httplib::Request req;
                req.method = "POST";
                req.path = "/v1/chat/completions";
                req.body = "sse_bench";
                req.set_header("Content-Type", "application/json");
                req.content_receiver = [&](const char * d, std::size_t n, std::size_t, std::size_t) {
                    received.append(d, n);
                    return true;
                };
                httplib::Response resp;
                httplib::Error err = httplib::Error::Success;
                if (cli.send(req, resp, err) && resp.status == 200 &&
                    received.find("data: [DONE]") != std::string::npos) {
                    sse_ok.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto & w : workers) w.join();
    const auto sse_t1 = std::chrono::steady_clock::now();
    const double sse_total_ms = std::chrono::duration<double, std::milli>(sse_t1 - sse_t0).count();

    relay.stop();
    mock_upstream.stop();
    if (up_thread.joinable()) up_thread.join();

    const double direct_p50 = percentile(direct_us, 50.0);
    const double relay_p50 = percentile(relay_us, 50.0);
    const double direct_p95 = percentile(direct_us, 95.0);
    const double relay_p95 = percentile(relay_us, 95.0);

    return {
        {"optimizer", optimizer_rows},
        {"relay_overhead", {
            {"iterations", kRelayIters},
            {"direct_p50_us", direct_p50},
            {"relay_p50_us", relay_p50},
            {"added_p50_us", relay_p50 - direct_p50},
            {"direct_p95_us", direct_p95},
            {"relay_p95_us", relay_p95},
            {"added_p95_us", relay_p95 - direct_p95},
        }},
        {"concurrent_sse", {
            {"streams", kStreams},
            {"total_requests", kStreams * kRoundsPerStream},
            {"succeeded", sse_ok.load()},
            {"total_ms", sse_total_ms},
            {"streams_per_sec", sse_total_ms > 0.0 ? (kStreams * kRoundsPerStream) / (sse_total_ms / 1000.0) : 0.0},
        }},
    };
}

}  // namespace assistlexflow::bench
