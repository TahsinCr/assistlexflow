#include "bench_common.hpp"

#include "assistlexflow/client.hpp"
#include "assistlexflow/relay.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace assistlexflow::bench {
namespace {

bool has_suite(const std::vector<std::string> & suites, std::string_view name) {
    for (const auto & s : suites) {
        if (s == "all" || s == name) return true;
    }
    return false;
}

std::string trim_copy(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) {
        ++i;
    }
    return s.substr(i);
}

struct TurnMetrics {
    int prompt_tokens = 0;
    int cached_tokens = 0;
    int eval_prompt_tokens = 0;
    double prefill_ms = 0.0;
    double decode_ms = 0.0;
    double wall_ms = 0.0;
    std::uint64_t bytes_saved = 0;
    std::uint64_t opt_us = 0;
};

TurnMetrics extract_metrics(const ChatResponse & resp, double wall_ms) {
    TurnMetrics m;
    m.wall_ms = wall_ms;
    const auto j = nlohmann::json::parse(resp.body);
    if (j.contains("usage") && j["usage"].is_object()) {
        m.prompt_tokens = j["usage"].value("prompt_tokens", 0);
    }
    if (j.contains("timings") && j["timings"].is_object()) {
        const auto & t = j["timings"];
        m.cached_tokens = t.value("cache_n", 0);
        m.eval_prompt_tokens = t.value("prompt_n", 0);
        m.prefill_ms = t.value("prompt_ms", 0.0);
        m.decode_ms = t.value("predicted_ms", 0.0);
    }
    if (resp.saved_bytes_header.has_value()) {
        try {
            const long long v = std::stoll(*resp.saved_bytes_header);
            if (v > 0) m.bytes_saved = static_cast<std::uint64_t>(v);
        } catch (...) {
        }
    }
    if (resp.opt_us_header.has_value()) {
        try {
            m.opt_us = std::stoull(*resp.opt_us_header);
        } catch (...) {
        }
    }
    return m;
}

bool check_tool_call(
    const nlohmann::json & assistant_msg,
    const std::string & expected_name,
    const nlohmann::json & expected_args,
    std::string & out_call_id
) {
    const auto calls = assistant_msg.value("tool_calls", nlohmann::json::array());
    if (calls.size() != 1 || !calls[0].is_object() || !calls[0].contains("function")) {
        return false;
    }
    const auto & fn = calls[0]["function"];
    if (fn.value("name", "") != expected_name) {
        return false;
    }
    const auto args = nlohmann::json::parse(fn.value("arguments", "{}"), nullptr, false);
    if (args != expected_args) {
        return false;
    }
    out_call_id = calls[0].value("id", "");
    return !out_call_id.empty();
}

std::string make_large_log_output(const std::string & head_token, const std::string & tail_token) {
    std::string out = head_token + " subsystem=kernel boot=ok status=ready\n";
    for (int i = 0; i < 60; ++i) {
        out += "[2026-12-10T02:00:" + std::to_string(10 + (i % 49)) + "] INFO worker=" +
               std::to_string(i % 4) + " heartbeat latency_ms=" + std::to_string(1 + (i % 7)) +
               " queue_depth=0\n";
    }
    out += tail_token + " flush=complete\n";
    return out;
}

std::string make_large_dep_output() {
    nlohmann::json deps = nlohmann::json::array();
    for (int i = 0; i < 40; ++i) {
        deps.push_back({
            {"name", "module-" + std::to_string(i)},
            {"version", "1.0." + std::to_string(i)},
            {"license", "Apache-2.0"},
            {"verified", true},
        });
    }
    return nlohmann::json({{"dependencies", deps}}).dump(2);
}

nlohmann::json summarize_mode(const std::vector<nlohmann::json> & rows, std::string_view mode_name) {
    int trials = 0;
    int passed = 0;
    std::vector<double> prompt_tok, cached_tok, eval_tok, prefill_ms, total_ms, bytes_saved, opt_us;
    for (const auto & r : rows) {
        if (r.value("mode", "") != mode_name) continue;
        ++trials;
        if (r.value("ok", false)) ++passed;
        if (r.contains("prompt_tokens")) prompt_tok.push_back(r["prompt_tokens"].get<double>());
        if (r.contains("cached_tokens")) cached_tok.push_back(r["cached_tokens"].get<double>());
        if (r.contains("eval_prompt_tokens")) eval_tok.push_back(r["eval_prompt_tokens"].get<double>());
        if (r.contains("prefill_ms")) prefill_ms.push_back(r["prefill_ms"].get<double>());
        if (r.contains("total_ms")) total_ms.push_back(r["total_ms"].get<double>());
        if (r.contains("bytes_saved")) bytes_saved.push_back(r["bytes_saved"].get<double>());
        if (r.contains("opt_us")) opt_us.push_back(r["opt_us"].get<double>());
    }
    return {
        {"trials", trials},
        {"passed", passed},
        {"median_prompt_tokens", median(prompt_tok)},
        {"median_cached_tokens", median(cached_tok)},
        {"median_eval_prompt_tokens", median(eval_tok)},
        {"median_prefill_ms", median(prefill_ms)},
        {"median_total_ms", median(total_ms)},
        {"median_bytes_saved", median(bytes_saved)},
        {"median_opt_us", median(opt_us)},
    };
}

nlohmann::json run_tool_compact_suite(
    const std::string & upstream_http,
    const nlohmann::json & cases,
    int rounds
) {
    RelayConfig trans_cfg;
    trans_cfg.upstream = upstream_http;
    trans_cfg.port = 0;
    RelayServer trans_relay(trans_cfg);
    trans_relay.start();

    RelayConfig opt_cfg;
    opt_cfg.upstream = upstream_http;
    opt_cfg.port = 0;
    opt_cfg.emit_stats_headers = true;
    opt_cfg.optimization.compact_all_tool_json = true;
    opt_cfg.optimization.compact_tool_schemas = true;
    opt_cfg.optimization.sort_tools_canonically = true;
    RelayServer opt_relay(opt_cfg);
    opt_relay.start();

    ChatEndpoint direct_cli(upstream_http + "/v1");
    ChatEndpoint relay_cli(trans_relay.base_url());
    ChatEndpoint opt_cli(opt_relay.base_url());

    struct Mode {
        const char * name;
        const ChatEndpoint * cli;
    };
    const std::vector<Mode> modes = {
        {"direct", &direct_cli},
        {"relay", &relay_cli},
        {"opt_compact", &opt_cli},
    };

    nlohmann::json rows = nlohmann::json::array();
    for (int r = 0; r < rounds; ++r) {
        for (std::size_t ci = 0; ci < cases.size(); ++ci) {
            const auto & tc = cases[ci];
            const std::size_t offset = (static_cast<std::size_t>(r) + ci) % modes.size();
            for (std::size_t mi = 0; mi < modes.size(); ++mi) {
                const auto & mode = modes[(offset + mi) % modes.size()];
                const nlohmann::json user_msg = {{"role", "user"}, {"content", tc["user_prompt"]}};
                const nlohmann::json p1 = {
                    {"model", "local"},
                    {"messages", {user_msg}},
                    {"tools", {tc["tool"]}},
                    {"temperature", 0},
                    {"max_tokens", 96},
                    {"cache_prompt", false},
                    {"seed", 42},
                };

                const auto t0 = std::chrono::steady_clock::now();
                const auto r1 = mode.cli->complete(p1.dump());
                const auto t1 = std::chrono::steady_clock::now();
                const double m1_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

                const auto j1 = nlohmann::json::parse(r1.body);
                const auto & amsg = j1.at("choices").at(0).at("message");
                const std::string tool_name = tc["tool"]["function"]["name"].get<std::string>();
                std::string call_id;
                const bool tool_ok = check_tool_call(amsg, tool_name, tc["expected_args"], call_id);

                if (!tool_ok) {
                    rows.push_back({
                        {"round", r + 1},
                        {"case_id", tc["id"]},
                        {"mode", mode.name},
                        {"ok", false},
                        {"tool_ok", false},
                        {"answer_ok", false},
                        {"total_ms", m1_ms},
                    });
                    continue;
                }

                const nlohmann::json p2 = {
                    {"model", "local"},
                    {"messages", {
                        user_msg,
                        amsg,
                        {{"role", "tool"}, {"tool_call_id", call_id}, {"content", tc["tool_output"].dump(2)}},
                    }},
                    {"tools", {tc["tool"]}},
                    {"tool_choice", "none"},
                    {"temperature", 0},
                    {"max_tokens", 64},
                    {"cache_prompt", false},
                    {"seed", 42},
                };
                const auto t2 = std::chrono::steady_clock::now();
                const auto r2 = mode.cli->complete(p2.dump());
                const auto t3 = std::chrono::steady_clock::now();
                const double m2_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();

                const auto j2 = nlohmann::json::parse(r2.body);
                const std::string answer = trim_copy(j2.at("choices").at(0).at("message").value("content", ""));
                const std::string expected = tc["expected_answer"].get<std::string>();
                const bool answer_ok = (answer == expected || answer.find(expected) != std::string::npos);
                const auto m2 = extract_metrics(r2, m2_ms);

                rows.push_back({
                    {"round", r + 1},
                    {"case_id", tc["id"]},
                    {"mode", mode.name},
                    {"ok", tool_ok && answer_ok},
                    {"tool_ok", tool_ok},
                    {"answer_ok", answer_ok},
                    {"answer", answer},
                    {"prompt_tokens", m2.prompt_tokens},
                    {"cached_tokens", m2.cached_tokens},
                    {"eval_prompt_tokens", m2.eval_prompt_tokens},
                    {"prefill_ms", m2.prefill_ms},
                    {"total_ms", m1_ms + m2_ms},
                    {"bytes_saved", m2.bytes_saved},
                    {"opt_us", m2.opt_us},
                });
            }
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = nlohmann::json::object();
    for (const auto & mode : modes) {
        summary[mode.name] = summarize_mode(row_vec, mode.name);
    }
    opt_relay.stop();
    trans_relay.stop();
    return {{"summary", summary}, {"runs", rows}};
}

nlohmann::json run_dedup_suite(
    const std::string & upstream_http,
    const nlohmann::json & cases,
    int rounds
) {
    RelayConfig opt_cfg;
    opt_cfg.upstream = upstream_http;
    opt_cfg.port = 0;
    opt_cfg.emit_stats_headers = true;
    opt_cfg.optimization.compact_all_tool_json = true;
    opt_cfg.optimization.deduplicate_tool_outputs = true;
    opt_cfg.optimization.dedup_min_bytes = 256;
    RelayServer opt_relay(opt_cfg);
    opt_relay.start();

    ChatEndpoint direct_cli(upstream_http + "/v1");
    ChatEndpoint opt_cli(opt_relay.base_url());

    struct Mode {
        const char * name;
        const ChatEndpoint * cli;
    };
    const std::vector<Mode> modes = {{"direct", &direct_cli}, {"opt_dedup", &opt_cli}};

    nlohmann::json rows = nlohmann::json::array();
    for (int r = 0; r < rounds; ++r) {
        for (std::size_t ci = 0; ci < cases.size(); ++ci) {
            const auto & tc = cases[ci];
            for (const auto & mode : modes) {
                const nlohmann::json messages = {
                    {{"role", "user"}, {"content", tc["initial_prompt"]}},
                    {
                        {"role", "assistant"},
                        {"tool_calls", {{
                            {"id", "call_old"},
                            {"type", "function"},
                            {"function", {
                                {"name", tc["repeated_tool_name"]},
                                {"arguments", tc["repeated_args"].dump()},
                            }},
                        }}},
                    },
                    {
                        {"role", "tool"},
                        {"tool_call_id", "call_old"},
                        {"content", tc["repeated_output"].dump(2)},
                    },
                    {
                        {"role", "assistant"},
                        {"tool_calls", {
                            {
                                {"id", "call_sec"},
                                {"type", "function"},
                                {"function", {
                                    {"name", tc["secondary_tool_name"]},
                                    {"arguments", tc["secondary_args"].dump()},
                                }},
                            },
                            {
                                {"id", "call_new"},
                                {"type", "function"},
                                {"function", {
                                    {"name", tc["repeated_tool_name"]},
                                    {"arguments", tc["repeated_args"].dump()},
                                }},
                            },
                        }},
                    },
                    {
                        {"role", "tool"},
                        {"tool_call_id", "call_sec"},
                        {"content", tc["secondary_output"].dump(2)},
                    },
                    {
                        {"role", "tool"},
                        {"tool_call_id", "call_new"},
                        {"content", tc["repeated_output"].dump(2)},
                    },
                    {{"role", "user"}, {"content", tc["final_prompt"]}},
                };

                const nlohmann::json payload = {
                    {"model", "local"},
                    {"messages", messages},
                    {"tools", tc["tools"]},
                    {"tool_choice", "none"},
                    {"temperature", 0},
                    {"max_tokens", 64},
                    {"cache_prompt", false},
                    {"seed", 42},
                };

                const auto t0 = std::chrono::steady_clock::now();
                const auto resp = mode.cli->complete(payload.dump());
                const auto t1 = std::chrono::steady_clock::now();
                const double wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

                const auto j = nlohmann::json::parse(resp.body);
                const std::string answer = trim_copy(j.at("choices").at(0).at("message").value("content", ""));
                bool ok = true;
                for (const auto & sub : tc["expected_substrings"]) {
                    if (answer.find(sub.get<std::string>()) == std::string::npos) {
                        ok = false;
                        break;
                    }
                }
                const auto m = extract_metrics(resp, wall_ms);
                rows.push_back({
                    {"round", r + 1},
                    {"case_id", tc["id"]},
                    {"mode", mode.name},
                    {"ok", ok},
                    {"answer", answer},
                    {"prompt_tokens", m.prompt_tokens},
                    {"cached_tokens", m.cached_tokens},
                    {"eval_prompt_tokens", m.eval_prompt_tokens},
                    {"prefill_ms", m.prefill_ms},
                    {"total_ms", wall_ms},
                    {"bytes_saved", m.bytes_saved},
                    {"opt_us", m.opt_us},
                });
            }
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = nlohmann::json::object();
    for (const auto & mode : modes) {
        summary[mode.name] = summarize_mode(row_vec, mode.name);
    }
    opt_relay.stop();
    return {{"summary", summary}, {"runs", rows}};
}

nlohmann::json run_kv_prefix_suite(
    const std::string & upstream_http,
    const nlohmann::json & kv_cfg,
    int rounds
) {
    RelayConfig opt_cfg;
    opt_cfg.upstream = upstream_http;
    opt_cfg.port = 0;
    opt_cfg.emit_stats_headers = true;
    opt_cfg.optimization.sort_tools_canonically = true;
    opt_cfg.optimization.compact_tool_schemas = true;
    opt_cfg.optimization.prune_redundant_schema_fields = true;
    opt_cfg.optimization.ensure_cache_prompt = true;
    RelayServer opt_relay(opt_cfg);
    opt_relay.start();

    ChatEndpoint direct_cli(upstream_http + "/v1");
    ChatEndpoint opt_cli(opt_relay.base_url());

    struct Mode {
        const char * name;
        const ChatEndpoint * cli;
    };
    const std::vector<Mode> modes = {
        {"direct_shuffled", &direct_cli},
        {"opt_sorted_kv", &opt_cli},
    };

    nlohmann::json rows = nlohmann::json::array();
    const auto & base_tools = kv_cfg["tools"];
    const auto & turns = kv_cfg["turns"];

    for (int r = 0; r < rounds; ++r) {
        for (const auto & mode : modes) {
            // Bust KV slot cache cleanly before each mode's 4-turn sequence.
            const nlohmann::json reset_req = {
                {"model", "local"},
                {"messages", {{{"role", "user"}, {"content", "Say ok."}}}},
                {"max_tokens", 4},
                {"temperature", 0},
                {"cache_prompt", false},
            };
            (void)direct_cli.complete(reset_req.dump());

            nlohmann::json messages = {
                {{"role", "system"}, {"content", kv_cfg["system_prompt"]}},
            };

            std::mt19937 rng(static_cast<std::uint32_t>(100 + r));
            for (std::size_t ti = 0; ti < turns.size(); ++ti) {
                std::vector<nlohmann::json> shuffled(base_tools.begin(), base_tools.end());
                std::shuffle(shuffled.begin(), shuffled.end(), rng);

                const auto & turn = turns[ti];
                messages.push_back({{"role", "user"}, {"content", turn["prompt"]}});

                nlohmann::json payload = {
                    {"model", "local"},
                    {"messages", messages},
                    {"tools", shuffled},
                    {"temperature", 0},
                    {"max_tokens", 64},
                    {"seed", 42},
                };
                if (std::string_view(mode.name) == "direct_shuffled") {
                    payload["cache_prompt"] = true;
                }

                const auto t0 = std::chrono::steady_clock::now();
                const auto resp = mode.cli->complete(payload.dump(2));
                const auto t1 = std::chrono::steady_clock::now();
                const double wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

                const auto j = nlohmann::json::parse(resp.body);
                const auto & amsg = j.at("choices").at(0).at("message");
                std::string call_id;
                const bool ok = check_tool_call(
                    amsg,
                    turn["expected_tool"].get<std::string>(),
                    turn["expected_args"],
                    call_id);
                const auto m = extract_metrics(resp, wall_ms);

                rows.push_back({
                    {"round", r + 1},
                    {"turn", ti + 1},
                    {"mode", mode.name},
                    {"ok", ok},
                    {"prompt_tokens", m.prompt_tokens},
                    {"cached_tokens", m.cached_tokens},
                    {"eval_prompt_tokens", m.eval_prompt_tokens},
                    {"prefill_ms", m.prefill_ms},
                    {"total_ms", wall_ms},
                    {"bytes_saved", m.bytes_saved},
                    {"opt_us", m.opt_us},
                });

                if (ok) {
                    messages.push_back(amsg);
                    messages.push_back({
                        {"role", "tool"},
                        {"tool_call_id", call_id},
                        {"content", turn["tool_result"].get<std::string>()},
                    });
                } else {
                    const std::string fallback_id = "fallback_" + std::to_string(ti);
                    messages.push_back({
                        {"role", "assistant"},
                        {"tool_calls", {{
                            {"id", fallback_id},
                            {"type", "function"},
                            {"function", {
                                {"name", turn["expected_tool"]},
                                {"arguments", turn["expected_args"].dump()},
                            }},
                        }}},
                    });
                    messages.push_back({
                        {"role", "tool"},
                        {"tool_call_id", fallback_id},
                        {"content", turn["tool_result"].get<std::string>()},
                    });
                }
            }
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = nlohmann::json::object();
    for (const auto & mode : modes) {
        summary[mode.name] = summarize_mode(row_vec, mode.name);
    }
    opt_relay.stop();
    return {{"summary", summary}, {"runs", rows}};
}

nlohmann::json run_prune_suite(
    const std::string & upstream_http,
    const nlohmann::json & cases,
    int rounds
) {
    RelayConfig compact_cfg;
    compact_cfg.upstream = upstream_http;
    compact_cfg.port = 0;
    compact_cfg.emit_stats_headers = true;
    compact_cfg.optimization.compact_all_tool_json = true;
    RelayServer compact_relay(compact_cfg);
    compact_relay.start();

    RelayConfig prune_cfg;
    prune_cfg.upstream = upstream_http;
    prune_cfg.port = 0;
    prune_cfg.emit_stats_headers = true;
    prune_cfg.optimization.compact_all_tool_json = true;
    prune_cfg.optimization.prune_old_tool_outputs = true;
    prune_cfg.optimization.keep_recent_tool_turns = 1;
    prune_cfg.optimization.prune_min_bytes = 1024;
    prune_cfg.optimization.prune_preview_bytes = 256;
    RelayServer prune_relay(prune_cfg);
    prune_relay.start();

    ChatEndpoint direct_cli(upstream_http + "/v1");
    ChatEndpoint compact_cli(compact_relay.base_url());
    ChatEndpoint prune_cli(prune_relay.base_url());

    struct Mode {
        const char * name;
        const ChatEndpoint * cli;
    };
    const std::vector<Mode> modes = {
        {"direct", &direct_cli},
        {"opt_compact", &compact_cli},
        {"opt_prune", &prune_cli},
    };

    const std::string deps_blob = make_large_dep_output();
    const nlohmann::json tools = {
        {{"type", "function"}, {"function", {{"name", "read_logs"}, {"parameters", {{"type", "object"}, {"properties", nlohmann::json::object()}}}}}},
        {{"type", "function"}, {"function", {{"name", "scan_deps"}, {"parameters", {{"type", "object"}, {"properties", nlohmann::json::object()}}}}}},
        {{"type", "function"}, {"function", {{"name", "check_health"}, {"parameters", {{"type", "object"}, {"properties", nlohmann::json::object()}}}}}},
    };

    nlohmann::json rows = nlohmann::json::array();
    for (int r = 0; r < rounds; ++r) {
        for (const auto & tc : cases) {
            const std::string log_blob = make_large_log_output(
                tc["head_token"].get<std::string>(), tc["tail_token"].get<std::string>());
            const std::string health_blob = nlohmann::json({
                {"active_node", tc["recent_node"]},
                {"alert", tc["recent_alert"]},
            }).dump(2);

            const nlohmann::json messages = {
                {{"role", "user"}, {"content", "Inspect logs, dependencies, and cluster health."}},
                {{"role", "assistant"}, {"tool_calls", {{{"id", "p1"}, {"type", "function"}, {"function", {{"name", "read_logs"}, {"arguments", "{}"}}}}}}},
                {{"role", "tool"}, {"tool_call_id", "p1"}, {"content", log_blob}},
                {{"role", "assistant"}, {"tool_calls", {{{"id", "p2"}, {"type", "function"}, {"function", {{"name", "scan_deps"}, {"arguments", "{}"}}}}}}},
                {{"role", "tool"}, {"tool_call_id", "p2"}, {"content", deps_blob}},
                {{"role", "assistant"}, {"tool_calls", {{{"id", "p3"}, {"type", "function"}, {"function", {{"name", "check_health"}, {"arguments", "{}"}}}}}}},
                {{"role", "tool"}, {"tool_call_id", "p3"}, {"content", health_blob}},
                {{"role", "user"}, {"content", tc["prompt"]}},
            };

            const nlohmann::json payload = {
                {"model", "local"},
                {"messages", messages},
                {"tools", tools},
                {"tool_choice", "none"},
                {"temperature", 0},
                {"max_tokens", 64},
                {"cache_prompt", false},
                {"seed", 42},
            };

            for (const auto & mode : modes) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto resp = mode.cli->complete(payload.dump());
                const auto t1 = std::chrono::steady_clock::now();
                const double wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

                const auto j = nlohmann::json::parse(resp.body);
                const std::string answer = trim_copy(j.at("choices").at(0).at("message").value("content", ""));
                const bool ok = (answer.find(tc["expected_answer"].get<std::string>()) != std::string::npos);
                const auto m = extract_metrics(resp, wall_ms);
                rows.push_back({
                    {"round", r + 1},
                    {"case_id", tc["id"]},
                    {"mode", mode.name},
                    {"ok", ok},
                    {"answer", answer},
                    {"prompt_tokens", m.prompt_tokens},
                    {"cached_tokens", m.cached_tokens},
                    {"eval_prompt_tokens", m.eval_prompt_tokens},
                    {"prefill_ms", m.prefill_ms},
                    {"total_ms", wall_ms},
                    {"bytes_saved", m.bytes_saved},
                    {"opt_us", m.opt_us},
                });
            }
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = nlohmann::json::object();
    for (const auto & mode : modes) {
        summary[mode.name] = summarize_mode(row_vec, mode.name);
    }
    prune_relay.stop();
    compact_relay.stop();
    return {{"summary", summary}, {"runs", rows}};
}

nlohmann::json run_multi_slot_suite(
    const ModelSpec & model,
    const nlohmann::json & ms_cfg,
    const BenchOptions & opts
) {
    LocalServerConfig srv_cfg;
    srv_cfg.model = model.path;
    srv_cfg.device = opts.device;
    srv_cfg.port = 0;
    srv_cfg.context = std::max<std::uint32_t>(opts.context, 65536);
    srv_cfg.parallel = 2;
    srv_cfg.kv_unified = true;
    srv_cfg.flash_attn = "on";
    srv_cfg.reasoning = opts.reasoning;
    srv_cfg.threads = 4;
    srv_cfg.spec_type = model.spec_type;
    srv_cfg.draft_model = model.draft_model;
    srv_cfg.draft_n_max = model.draft_n_max;
    srv_cfg.cache_type_k = model.cache_type_k;
    srv_cfg.cache_type_v = model.cache_type_v;
    srv_cfg.fit = model.fit;

    LocalServerProcess proc(srv_cfg);
    const std::filesystem::path log_path =
        opts.out_dir / ("server-" + model.label + "-multislot.log");
    proc.start(log_path);
    if (!proc.wait_ready(180000)) {
        proc.stop();
        return {
            {"error", "llama-server failed to start in parallel=2 mode (check " + log_path.string() + ")"},
        };
    }

    const std::string upstream_http = "http://127.0.0.1:" + std::to_string(proc.port());

    RelayConfig unpinned_cfg;
    unpinned_cfg.upstream = upstream_http;
    unpinned_cfg.port = 0;
    unpinned_cfg.optimization.ensure_cache_prompt = true;
    RelayServer unpinned_relay(unpinned_cfg);
    unpinned_relay.start();

    RelayConfig pinned_cfg;
    pinned_cfg.upstream = upstream_http;
    pinned_cfg.port = 0;
    pinned_cfg.emit_stats_headers = true;
    pinned_cfg.optimization.ensure_cache_prompt = true;
    RelayServer pinned_relay(pinned_cfg);
    pinned_relay.start();

    ChatEndpoint unpinned_cli(unpinned_relay.base_url());
    ChatEndpoint pinned_cli(pinned_relay.base_url());

    nlohmann::json rows = nlohmann::json::array();

    auto make_voice_req = [&](const std::string & user_text) {
        return nlohmann::json({
            {"model", "local"},
            {"messages", {
                {{"role", "system"}, {"content", ms_cfg["voice_system_prompt"]}},
                {{"role", "user"}, {"content", user_text}},
            }},
            {"temperature", 0},
            {"max_tokens", 48},
            {"seed", 42},
        }).dump();
    };
    const std::string bg_req_1 = nlohmann::json({
        {"model", "local"},
        {"messages", {
            {{"role", "system"}, {"content", ms_cfg["background_system_prompt"]}},
            {{"role", "user"}, {"content", ms_cfg["background_prompt"]}},
        }},
        {"temperature", 0},
        {"max_tokens", 64},
        {"seed", 42},
    }).dump();
    const std::string bg_req_2 = nlohmann::json({
        {"model", "local"},
        {"messages", {
            {{"role", "system"}, {"content", "Background planner task: analyze memory budgets and tool routing."}},
            {{"role", "user"}, {"content", "Summarize three strategies to isolate GPU KV slots for live voice."}},
        }},
        {"temperature", 0},
        {"max_tokens", 64},
        {"seed", 43},
    }).dump();

    for (int r = 0; r < opts.rounds; ++r) {
        for (bool use_pinning : {false, true}) {
            const char * mode_name = use_pinning ? "slot_pinned" : "unpinned";
            const ChatEndpoint & cli = use_pinning ? pinned_cli : unpinned_cli;
            const HeaderList voice_hdrs =
                use_pinning ? HeaderList{{"X-AssistLexFlow-Slot", "0"}} : HeaderList{};
            const HeaderList bg_hdrs =
                use_pinning ? HeaderList{{"X-AssistLexFlow-Slot", "1"}} : HeaderList{};

            // Bust both slots before measuring interleaved voice -> 2 distinct background tasks -> voice.
            const std::string flush = nlohmann::json({
                {"model", "local"},
                {"messages", {{{"role", "user"}, {"content", "Flush."}}}},
                {"max_tokens", 4},
                {"cache_prompt", false},
            }).dump();
            if (use_pinning) {
                (void)cli.complete(flush, {{"X-AssistLexFlow-Slot", "0"}});
                (void)cli.complete(flush, {{"X-AssistLexFlow-Slot", "1"}});
            } else {
                (void)cli.complete(flush);
            }

            // Voice turn 1 warms slot 0, two distinct background jobs run (both pinned to slot 1
            // in pinned mode; competing for slots 0 & 1 in unpinned mode), then voice turn 2 runs.
            (void)cli.complete(make_voice_req(ms_cfg["voice_turn_1"].get<std::string>()), voice_hdrs);
            (void)cli.complete(bg_req_1, bg_hdrs);
            (void)cli.complete(bg_req_2, bg_hdrs);

            const auto t0 = std::chrono::steady_clock::now();
            const auto r_v2 = cli.complete(
                make_voice_req(ms_cfg["voice_turn_2"].get<std::string>()), voice_hdrs);
            const auto t1 = std::chrono::steady_clock::now();
            const double wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

            const auto j = nlohmann::json::parse(r_v2.body);
            const std::string ans = trim_copy(j.at("choices").at(0).at("message").value("content", ""));
            const auto m = extract_metrics(r_v2, wall_ms);

            rows.push_back({
                {"round", r + 1},
                {"mode", mode_name},
                {"ok", !ans.empty()},
                {"prompt_tokens", m.prompt_tokens},
                {"cached_tokens", m.cached_tokens},
                {"eval_prompt_tokens", m.eval_prompt_tokens},
                {"prefill_ms", m.prefill_ms},
                {"total_ms", wall_ms},
                {"bytes_saved", m.bytes_saved},
                {"opt_us", m.opt_us},
            });
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = {
        {"unpinned", summarize_mode(row_vec, "unpinned")},
        {"slot_pinned", summarize_mode(row_vec, "slot_pinned")},
    };

    pinned_relay.stop();
    unpinned_relay.stop();
    proc.stop();
    return {{"summary", summary}, {"runs", rows}};
}

std::string make_noisy_scan_json(const std::string & sector, const std::string & note) {
    nlohmann::json entries = nlohmann::json::array();
    for (int i = 0; i < 30; ++i) {
        entries.push_back({
            {"sector", sector},
            {"index", i},
            {"status", "ok"},
            {"note", (i == 17 && !note.empty()) ? note : "routine telemetry sample"},
            {"checksum", 1000 + i * 7},
        });
    }
    return nlohmann::json({{"scan_sector", sector}, {"records", entries}}).dump(2);
}

nlohmann::json run_quality_stress_suite(
    const std::string & upstream_http,
    const nlohmann::json & qs,
    int rounds
) {
    RelayConfig opt_cfg;
    opt_cfg.upstream = upstream_http;
    opt_cfg.port = 0;
    opt_cfg.emit_stats_headers = true;
    opt_cfg.enable_repetition_guard = true;
    opt_cfg.optimization.compact_all_tool_json = true;
    opt_cfg.optimization.compact_tool_schemas = true;
    opt_cfg.optimization.sort_tools_canonically = true;
    opt_cfg.optimization.prune_redundant_schema_fields = true;
    opt_cfg.optimization.deduplicate_tool_outputs = true;
    opt_cfg.optimization.ensure_cache_prompt = true;
    opt_cfg.optimization.sampling_profile = SamplingProfile::Balanced;
    RelayServer opt_relay(opt_cfg);
    opt_relay.start();

    ChatEndpoint direct_cli(upstream_http + "/v1");
    ChatEndpoint opt_cli(opt_relay.base_url());

    struct Mode {
        const char * name;
        const ChatEndpoint * cli;
    };
    const std::vector<Mode> modes = {
        {"direct_default", &direct_cli},
        {"opt_quality", &opt_cli},
    };

    const auto & tools_12 = qs.at("tools_12");
    const auto & mt = qs.at("multi_tool_select");
    const auto & neg = qs.at("negative_no_tool");
    const auto & sjs = qs.at("structured_json_schema");
    const auto & lcn = qs.at("long_context_needle");

    const std::string noisy_dup = make_noisy_scan_json("alpha", "");
    const std::string noisy_needle =
        make_noisy_scan_json("beta", "Proje erisim kodu: " + lcn["needle_token"].get<std::string>());

    nlohmann::json rows = nlohmann::json::array();
    for (int r = 0; r < rounds; ++r) {
        const std::size_t offset = static_cast<std::size_t>(r) % modes.size();
        for (std::size_t mi = 0; mi < modes.size(); ++mi) {
            const auto & mode = modes[(offset + mi) % modes.size()];
            const int seed = 42 + r;

            auto record_row = [&](const std::string & case_id,
                                  const nlohmann::json & payload,
                                  auto && validator) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto resp = mode.cli->complete(payload.dump());
                const auto t1 = std::chrono::steady_clock::now();
                const double wall_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

                if (resp.status != 200) {
                    rows.push_back({
                        {"round", r + 1},
                        {"case_id", case_id},
                        {"mode", mode.name},
                        {"ok", false},
                        {"error", "HTTP " + std::to_string(resp.status) + ": " + resp.body},
                        {"total_ms", wall_ms},
                    });
                    return;
                }
                const auto parsed = nlohmann::json::parse(resp.body, nullptr, false);
                if (!parsed.is_object() || !parsed.contains("choices") ||
                    !parsed["choices"].is_array() || parsed["choices"].empty()) {
                    rows.push_back({
                        {"round", r + 1},
                        {"case_id", case_id},
                        {"mode", mode.name},
                        {"ok", false},
                        {"error", "malformed response JSON"},
                        {"total_ms", wall_ms},
                    });
                    return;
                }
                const auto & msg = parsed["choices"][0].value("message", nlohmann::json::object());
                std::string diag;
                const bool ok = validator(msg, diag);
                const auto m = extract_metrics(resp, wall_ms);
                nlohmann::json row = {
                    {"round", r + 1},
                    {"case_id", case_id},
                    {"mode", mode.name},
                    {"ok", ok},
                    {"prompt_tokens", m.prompt_tokens},
                    {"cached_tokens", m.cached_tokens},
                    {"eval_prompt_tokens", m.eval_prompt_tokens},
                    {"prefill_ms", m.prefill_ms},
                    {"total_ms", m.wall_ms},
                    {"bytes_saved", m.bytes_saved},
                    {"opt_us", m.opt_us},
                };
                if (!ok && !diag.empty()) {
                    row["detail"] = diag;
                }
                rows.push_back(std::move(row));
            };

            // 1. 12-tool selection & exact typed args (intentionally omits temperature)
            {
                const nlohmann::json p = {
                    {"model", "local"},
                    {"messages", {{{"role", "user"}, {"content", mt["prompt"]}}}},
                    {"tools", tools_12},
                    {"max_tokens", 128},
                    {"cache_prompt", false},
                    {"seed", seed},
                };
                record_row(mt["id"].get<std::string>(), p, [&](const nlohmann::json & msg, std::string & diag) {
                    std::string cid;
                    const bool ok = check_tool_call(
                        msg, mt["expected_tool"].get<std::string>(), mt["expected_args"], cid);
                    if (!ok) diag = msg.dump();
                    return ok;
                });
            }

            // 2. Negative no-tool hallucination test
            {
                const nlohmann::json p = {
                    {"model", "local"},
                    {"messages", {{{"role", "user"}, {"content", neg["prompt"]}}}},
                    {"tools", tools_12},
                    {"max_tokens", 64},
                    {"cache_prompt", false},
                    {"seed", seed},
                };
                record_row(neg["id"].get<std::string>(), p, [&](const nlohmann::json & msg, std::string & diag) {
                    if (msg.contains("tool_calls") && msg["tool_calls"].is_array() &&
                        !msg["tool_calls"].empty()) {
                        diag = "unexpected tool_call: " + msg["tool_calls"].dump();
                        return false;
                    }
                    const std::string ans = trim_copy(msg.value("content", ""));
                    const std::string exp = neg["expected_answer"].get<std::string>();
                    const bool ok = (ans.find(exp) != std::string::npos);
                    if (!ok) diag = "content=" + ans;
                    return ok;
                });
            }

            // 3. Structured JSON schema adherence
            {
                const nlohmann::json p = {
                    {"model", "local"},
                    {"messages", {{{"role", "user"}, {"content", sjs["prompt"]}}}},
                    {"response_format", {
                        {"type", "json_schema"},
                        {"json_schema", {
                            {"name", "task_extract"},
                            {"strict", true},
                            {"schema", sjs["schema"]},
                        }},
                    }},
                    {"max_tokens", 128},
                    {"cache_prompt", false},
                    {"seed", seed},
                };
                record_row(sjs["id"].get<std::string>(), p, [&](const nlohmann::json & msg, std::string & diag) {
                    const std::string content = trim_copy(msg.value("content", ""));
                    const auto j = nlohmann::json::parse(content, nullptr, false);
                    if (!j.is_object()) {
                        diag = "non-JSON content: " + content;
                        return false;
                    }
                    const bool has_task = j.contains("task") && j["task"].is_string() &&
                                          !j["task"].get_ref<const std::string &>().empty();
                    const bool prio_ok = j.contains("priority") && j["priority"].is_string() &&
                                         j["priority"].get<std::string>() == sjs["expected_priority"].get<std::string>();
                    const bool cnt_ok = j.contains("count") && j["count"].is_number_integer() &&
                                        j["count"].get<int>() == sjs["expected_count"].get<int>();
                    if (!(has_task && prio_ok && cnt_ok)) {
                        diag = content;
                        return false;
                    }
                    return true;
                });
            }

            // 4. Long noisy multi-turn tool history with duplicate + buried needle
            {
                const nlohmann::json dummy_tool = {
                    {"type", "function"},
                    {"function", {
                        {"name", "scan_sector"},
                        {"description", "Scan a sector and return telemetry JSON."},
                        {"parameters", {
                            {"type", "object"},
                            {"properties", {{"sector", {{"type", "string"}}}}},
                            {"required", {"sector"}},
                        }},
                    }},
                };
                const nlohmann::json p = {
                    {"model", "local"},
                    {"messages", {
                        {{"role", "user"}, {"content", "Sektorleri tara ve erisim kodunu raporla."}},
                        {{"role", "assistant"}, {"tool_calls", {{{"id", "qs1"}, {"type", "function"}, {"function", {{"name", "scan_sector"}, {"arguments", "{\"sector\":\"alpha\"}"}}}}}}},
                        {{"role", "tool"}, {"tool_call_id", "qs1"}, {"content", noisy_dup}},
                        {{"role", "assistant"}, {"tool_calls", {{{"id", "qs2"}, {"type", "function"}, {"function", {{"name", "scan_sector"}, {"arguments", "{\"sector\":\"beta\"}"}}}}}}},
                        {{"role", "tool"}, {"tool_call_id", "qs2"}, {"content", noisy_needle}},
                        {{"role", "assistant"}, {"tool_calls", {{{"id", "qs3"}, {"type", "function"}, {"function", {{"name", "scan_sector"}, {"arguments", "{\"sector\":\"alpha\"}"}}}}}}},
                        {{"role", "tool"}, {"tool_call_id", "qs3"}, {"content", noisy_dup}},
                        {{"role", "user"}, {"content", lcn["prompt"]}},
                    }},
                    {"tools", {dummy_tool}},
                    {"tool_choice", "none"},
                    {"max_tokens", 64},
                    {"cache_prompt", false},
                    {"seed", seed},
                };
                record_row(lcn["id"].get<std::string>(), p, [&](const nlohmann::json & msg, std::string & diag) {
                    const std::string ans = trim_copy(msg.value("content", ""));
                    const std::string exp = lcn["expected_answer"].get<std::string>();
                    const bool ok = (ans.find(exp) != std::string::npos);
                    if (!ok) diag = "content=" + ans;
                    return ok;
                });
            }
        }
    }

    std::vector<nlohmann::json> row_vec(rows.begin(), rows.end());
    nlohmann::json summary = {
        {"direct_default", summarize_mode(row_vec, "direct_default")},
        {"opt_quality", summarize_mode(row_vec, "opt_quality")},
    };
    const auto stats = opt_relay.stats();
    opt_relay.stop();
    return {
        {"summary", summary},
        {"runs", rows},
        {"streams_aborted_repetition", stats.streams_aborted_repetition},
    };
}

}  // namespace

nlohmann::json run_model_scenarios(
    const ModelSpec & model,
    const nlohmann::json & fixtures,
    const BenchOptions & opts
) {
    nlohmann::json result = {
        {"label", model.label},
        {"model_path", model.path.string()},
        {"suites", nlohmann::json::object()},
    };

    const bool need_single_slot =
        has_suite(opts.suites, "tool-compact") ||
        has_suite(opts.suites, "dedup") ||
        has_suite(opts.suites, "kv-prefix") ||
        has_suite(opts.suites, "prune") ||
        has_suite(opts.suites, "quality-stress");

    if (need_single_slot) {
        LocalServerConfig srv_cfg;
        srv_cfg.model = model.path;
        srv_cfg.device = opts.device;
        srv_cfg.port = 0;
        srv_cfg.context = std::max<std::uint32_t>(opts.context, 65536);
        srv_cfg.parallel = 1;
        srv_cfg.flash_attn = "on";
        srv_cfg.reasoning = opts.reasoning;
        srv_cfg.threads = 4;
        srv_cfg.spec_type = model.spec_type;
        srv_cfg.draft_model = model.draft_model;
        srv_cfg.draft_n_max = model.draft_n_max;
        srv_cfg.cache_type_k = model.cache_type_k;
        srv_cfg.cache_type_v = model.cache_type_v;
        srv_cfg.fit = model.fit;

        LocalServerProcess proc(srv_cfg);
        const std::filesystem::path log_path = opts.out_dir / ("server-" + model.label + ".log");
        proc.start(log_path);
        if (!proc.wait_ready(180000)) {
            proc.stop();
            result["error"] = "llama-server failed to start (check " + log_path.string() + ")";
            return result;
        }

        const std::string upstream_http = "http://127.0.0.1:" + std::to_string(proc.port());
        try {
            if (has_suite(opts.suites, "tool-compact")) {
                result["suites"]["tool-compact"] =
                    run_tool_compact_suite(upstream_http, fixtures.at("tool_compact"), opts.rounds);
            }
            if (has_suite(opts.suites, "dedup")) {
                result["suites"]["dedup"] =
                    run_dedup_suite(upstream_http, fixtures.at("dedup"), opts.rounds);
            }
            if (has_suite(opts.suites, "kv-prefix")) {
                result["suites"]["kv-prefix"] =
                    run_kv_prefix_suite(upstream_http, fixtures.at("kv_prefix"), opts.rounds);
            }
            if (has_suite(opts.suites, "prune")) {
                result["suites"]["prune"] =
                    run_prune_suite(upstream_http, fixtures.at("prune"), opts.rounds);
            }
            if (has_suite(opts.suites, "quality-stress")) {
                result["suites"]["quality-stress"] =
                    run_quality_stress_suite(upstream_http, fixtures.at("quality_stress"), opts.rounds);
            }
        } catch (const std::exception & ex) {
            proc.stop();
            result["error"] = ex.what();
            return result;
        }
        proc.stop();
    }

    if (has_suite(opts.suites, "multi-slot")) {
        result["suites"]["multi-slot"] = run_multi_slot_suite(model, fixtures.at("multi_slot"), opts);
    }

    return result;
}

}  // namespace assistlexflow::bench
