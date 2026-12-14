#include "assistlexflow/assistlexflow.h"
#include "assistlexflow/client.hpp"
#include "assistlexflow/local_server.hpp"
#include "assistlexflow/relay.hpp"
#include "assistlexflow/system.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<assistlexflow::RelayServer *> g_active_relay{nullptr};

void handle_signal(int) {
    if (auto * srv = g_active_relay.load(std::memory_order_acquire)) {
        srv->stop();
    }
}

std::uint32_t parse_u32(const std::string & s, const char * flag, std::uint32_t min_val = 1) {
    std::size_t pos = 0;
    unsigned long v = std::stoul(s, &pos, 10);
    if (pos != s.size() || v < min_val || v > 0xFFFFFFFFul) {
        throw std::invalid_argument(std::string("invalid value for ") + flag);
    }
    return static_cast<std::uint32_t>(v);
}

std::uint16_t parse_port(const std::string & s, const char * flag, bool allow_zero = false) {
    const std::uint32_t v = parse_u32(s, flag, allow_zero ? 0 : 1);
    if (v > 65535) {
        throw std::invalid_argument(std::string("port out of range for ") + flag);
    }
    return static_cast<std::uint16_t>(v);
}

double parse_double(const std::string & s, const char * flag) {
    std::size_t pos = 0;
    double v = std::stod(s, &pos);
    if (pos != s.size()) {
        throw std::invalid_argument(std::string("invalid floating point value for ") + flag);
    }
    return v;
}

std::string require_arg(int & i, int argc, char ** argv, const char * flag) {
    if (i + 1 >= argc) {
        throw std::invalid_argument(std::string("missing value for ") + flag);
    }
    return argv[++i];
}

void print_usage() {
    std::cout
        << "assistlexflow " << alf_version() << " - C++20 local LLM optimization & relay runtime\n\n"
        << "Usage:\n"
        << "  assistlexflow --version | -V | version\n"
        << "  assistlexflow info\n"
        << "  assistlexflow serve --model <gguf> [--auto] [--port 8080] [--device CUDA0|none] [--context 65536]\n"
        << "                      [--parallel 1] [--threads N] [--ngl N|all|auto] [--reasoning auto|on|off]\n"
        << "                      [--batch-size N] [--ubatch-size N] [--no-mmap] [--mlock] [--no-kv-offload]\n"
        << "                      [--cache-reuse N] [--kv-unified] [--flash-attn on|off|auto]\n"
        << "                      [--slot-prompt-similarity F] [--spec-type TYPE] [--draft-model <gguf>]\n"
        << "                      [--draft-n-max N] [-ctk TYPE] [-ctv TYPE] [--fit on|off]\n"
        << "                      [--chat-template-kwargs JSON] [--mmproj <gguf>] [--extra-arg ARG]...\n"
        << "  assistlexflow relay [--upstream http://127.0.0.1:8080] [--port 8081]\n"
        << "                      [--compact-tool-json TOOL]... [--compact-all-tools]\n"
        << "                      [--compact-tool-args] [--compact-schemas] [--sort-tools]\n"
        << "                      [--prune-schema-fields] [--prune-old-tools] [--keep-recent-turns 2]\n"
        << "                      [--prune-min-bytes 2048] [--prune-preview-bytes 256]\n"
        << "                      [--normalize-whitespace] [--dedup-tools] [--dedup-min-bytes 256]\n"
        << "                      [--cache-prompt] [--slot N] [--reasoning off|on]\n"
        << "                      [--profile tool|balanced|voice] [--repetition-guard]\n"
        << "                      [--stats-headers] [--max-connections 8]\n"
        << "                      [--max-body-bytes 8388608] [--timeout-ms 120000]\n"
        << "  assistlexflow chat  \"<prompt>\" [--base-url http://127.0.0.1:8081/v1] [--model local]\n"
        << "                      [--max-tokens 512] [--timeout-ms 120000] [--json]\n"
        << "  assistlexflow smoke --model <gguf> [--server <path>] [--device CUDA0|none] [--tools]\n"
        << "  assistlexflow bench [--upstream http://127.0.0.1:8080] [--model local] [--rounds 3]\n"
        << "                      [--out build/relay-benchmark.json]\n";
}

int cmd_serve(int argc, char ** argv) {
    assistlexflow::LocalServerConfig cfg;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--model") cfg.model = require_arg(i, argc, argv, "--model");
        else if (arg == "--server") cfg.server = require_arg(i, argc, argv, "--server");
        else if (arg == "--mmproj") cfg.mmproj = require_arg(i, argc, argv, "--mmproj");
        else if (arg == "--alias") cfg.alias = require_arg(i, argc, argv, "--alias");
        else if (arg == "--device") cfg.device = require_arg(i, argc, argv, "--device");
        else if (arg == "--port") cfg.port = parse_port(require_arg(i, argc, argv, "--port"), "--port", true);
        else if (arg == "--context") cfg.context = parse_u32(require_arg(i, argc, argv, "--context"), "--context");
        else if (arg == "--parallel") cfg.parallel = parse_u32(require_arg(i, argc, argv, "--parallel"), "--parallel");
        else if (arg == "--threads") cfg.threads = parse_u32(require_arg(i, argc, argv, "--threads"), "--threads");
        else if (arg == "--cache-reuse") cfg.cache_reuse = parse_u32(require_arg(i, argc, argv, "--cache-reuse"), "--cache-reuse", 0);
        else if (arg == "--kv-unified") cfg.kv_unified = true;
        else if (arg == "--flash-attn") cfg.flash_attn = require_arg(i, argc, argv, "--flash-attn");
        else if (arg == "--slot-prompt-similarity") {
            cfg.slot_prompt_similarity = parse_double(
                require_arg(i, argc, argv, "--slot-prompt-similarity"), "--slot-prompt-similarity");
        } else if (arg == "--spec-type") cfg.spec_type = require_arg(i, argc, argv, "--spec-type");
        else if (arg == "--draft-model") cfg.draft_model = require_arg(i, argc, argv, "--draft-model");
        else if (arg == "--draft-n-max") cfg.draft_n_max = parse_u32(require_arg(i, argc, argv, "--draft-n-max"), "--draft-n-max");
        else if (arg == "-ctk" || arg == "--cache-type-k") cfg.cache_type_k = require_arg(i, argc, argv, "--cache-type-k");
        else if (arg == "-ctv" || arg == "--cache-type-v") cfg.cache_type_v = require_arg(i, argc, argv, "--cache-type-v");
        else if (arg == "--fit") cfg.fit = require_arg(i, argc, argv, "--fit");
        else if (arg == "--chat-template-kwargs") cfg.chat_template_kwargs = require_arg(i, argc, argv, "--chat-template-kwargs");
        else if (arg == "--auto") cfg.auto_scale = true;
        else if (arg == "--ngl") cfg.n_gpu_layers = require_arg(i, argc, argv, "--ngl");
        else if (arg == "--batch-size") cfg.batch_size = parse_u32(require_arg(i, argc, argv, "--batch-size"), "--batch-size");
        else if (arg == "--ubatch-size") cfg.ubatch_size = parse_u32(require_arg(i, argc, argv, "--ubatch-size"), "--ubatch-size");
        else if (arg == "--no-mmap") cfg.no_mmap = true;
        else if (arg == "--mlock") cfg.mlock = true;
        else if (arg == "--no-kv-offload") cfg.no_kv_offload = true;
        else if (arg == "--extra-arg") cfg.extra_args.push_back(require_arg(i, argc, argv, "--extra-arg"));
        else if (arg == "--reasoning") {
            const std::string mode = require_arg(i, argc, argv, "--reasoning");
            if (mode == "auto") cfg.reasoning = assistlexflow::ReasoningMode::Auto;
            else if (mode == "on") cfg.reasoning = assistlexflow::ReasoningMode::On;
            else if (mode == "off") cfg.reasoning = assistlexflow::ReasoningMode::Off;
            else throw std::invalid_argument("invalid --reasoning mode (expected auto|on|off)");
        } else {
            throw std::invalid_argument("unknown argument for serve: " + arg);
        }
    }
    if (cfg.model.empty()) {
        throw std::invalid_argument("--model is required");
    }
    assistlexflow::LocalServerProcess proc(std::move(cfg));
    proc.start();
    return proc.wait_exit();
}

int cmd_relay(int argc, char ** argv) {
    assistlexflow::RelayConfig cfg;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--upstream") cfg.upstream = require_arg(i, argc, argv, "--upstream");
        else if (arg == "--port") cfg.port = parse_port(require_arg(i, argc, argv, "--port"), "--port", true);
        else if (arg == "--max-connections") {
            cfg.max_connections = parse_u32(require_arg(i, argc, argv, "--max-connections"), "--max-connections");
        } else if (arg == "--max-body-bytes") {
            cfg.max_body_bytes = parse_u32(require_arg(i, argc, argv, "--max-body-bytes"), "--max-body-bytes");
        } else if (arg == "--timeout-ms") {
            cfg.timeout_ms = parse_u32(require_arg(i, argc, argv, "--timeout-ms"), "--timeout-ms");
        } else if (arg == "--compact-tool-json") {
            cfg.optimization.compact_tools.insert(require_arg(i, argc, argv, "--compact-tool-json"));
        } else if (arg == "--compact-all-tools") {
            cfg.optimization.compact_all_tool_json = true;
        } else if (arg == "--compact-tool-args") {
            cfg.optimization.compact_tool_arguments = true;
        } else if (arg == "--compact-schemas") {
            cfg.optimization.compact_tool_schemas = true;
        } else if (arg == "--sort-tools") {
            cfg.optimization.sort_tools_canonically = true;
        } else if (arg == "--prune-schema-fields") {
            cfg.optimization.prune_redundant_schema_fields = true;
        } else if (arg == "--prune-old-tools") {
            cfg.optimization.prune_old_tool_outputs = true;
        } else if (arg == "--keep-recent-turns") {
            cfg.optimization.keep_recent_tool_turns =
                parse_u32(require_arg(i, argc, argv, "--keep-recent-turns"), "--keep-recent-turns", 0);
        } else if (arg == "--prune-min-bytes") {
            cfg.optimization.prune_min_bytes =
                parse_u32(require_arg(i, argc, argv, "--prune-min-bytes"), "--prune-min-bytes");
        } else if (arg == "--prune-preview-bytes") {
            cfg.optimization.prune_preview_bytes =
                parse_u32(require_arg(i, argc, argv, "--prune-preview-bytes"), "--prune-preview-bytes");
        } else if (arg == "--normalize-whitespace") {
            cfg.optimization.normalize_text_whitespace = true;
        } else if (arg == "--dedup-tools") {
            cfg.optimization.deduplicate_tool_outputs = true;
        } else if (arg == "--dedup-min-bytes") {
            cfg.optimization.dedup_min_bytes =
                parse_u32(require_arg(i, argc, argv, "--dedup-min-bytes"), "--dedup-min-bytes");
        } else if (arg == "--cache-prompt") {
            cfg.optimization.ensure_cache_prompt = true;
        } else if (arg == "--slot") {
            cfg.optimization.default_slot_id =
                static_cast<std::int32_t>(parse_u32(require_arg(i, argc, argv, "--slot"), "--slot", 0));
        } else if (arg == "--reasoning") {
            const std::string mode = require_arg(i, argc, argv, "--reasoning");
            if (mode == "off") cfg.optimization.default_reasoning = assistlexflow::ReasoningControl::Off;
            else if (mode == "on") cfg.optimization.default_reasoning = assistlexflow::ReasoningControl::On;
            else throw std::invalid_argument("invalid relay --reasoning mode (expected off|on)");
        } else if (arg == "--profile") {
            const std::string prof = require_arg(i, argc, argv, "--profile");
            if (prof == "tool" || prof == "tool_strict") {
                cfg.optimization.sampling_profile = assistlexflow::SamplingProfile::ToolStrict;
            } else if (prof == "balanced") {
                cfg.optimization.sampling_profile = assistlexflow::SamplingProfile::Balanced;
            } else if (prof == "voice" || prof == "voice_fast") {
                cfg.optimization.sampling_profile = assistlexflow::SamplingProfile::VoiceFast;
            } else {
                throw std::invalid_argument("invalid relay --profile (expected tool|balanced|voice)");
            }
        } else if (arg == "--repetition-guard") {
            cfg.enable_repetition_guard = true;
        } else if (arg == "--stats-headers") {
            cfg.emit_stats_headers = true;
        } else {
            throw std::invalid_argument("unknown argument for relay: " + arg);
        }
    }

    assistlexflow::RelayServer server(std::move(cfg));
    server.start();
    g_active_relay.store(&server, std::memory_order_release);
    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::cout << "AssistLexFlow relay at " << server.base_url() << std::endl;
    server.serve_forever();
    g_active_relay.store(nullptr, std::memory_order_release);
    return 0;
}

int cmd_chat(int argc, char ** argv) {
    std::optional<std::string> prompt;
    std::string base_url = "http://127.0.0.1:8080/v1";
    std::string model = "local";
    std::uint32_t max_tokens = 512;
    std::uint32_t timeout_ms = 120000;
    bool json_lines = false;

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--base-url") base_url = require_arg(i, argc, argv, "--base-url");
        else if (arg == "--model") model = require_arg(i, argc, argv, "--model");
        else if (arg == "--max-tokens") max_tokens = parse_u32(require_arg(i, argc, argv, "--max-tokens"), "--max-tokens");
        else if (arg == "--timeout-ms") timeout_ms = parse_u32(require_arg(i, argc, argv, "--timeout-ms"), "--timeout-ms");
        else if (arg == "--json") json_lines = true;
        else if (!arg.empty() && arg[0] != '-' && !prompt.has_value()) prompt = arg;
        else throw std::invalid_argument("unknown argument for chat: " + arg);
    }
    if (!prompt.has_value()) {
        throw std::invalid_argument("prompt is required");
    }

    const char * env_key = std::getenv("ASSISTLEXFLOW_API_KEY");
    std::optional<std::string> api_key;
    if (env_key && *env_key) api_key = env_key;

    assistlexflow::ChatEndpoint endpoint(base_url, api_key, timeout_ms);
    nlohmann::json payload = {
        {"model", model},
        {"messages", {{{"role", "user"}, {"content", *prompt}}}},
        {"max_tokens", max_tokens},
    };
    endpoint.stream_chat(payload.dump(), [&](std::string_view chunk_sv) {
        if (json_lines) {
            std::cout << chunk_sv << '\n' << std::flush;
            return true;
        }
        auto chunk = nlohmann::json::parse(chunk_sv, nullptr, false);
        if (chunk.is_object() && chunk.contains("choices") && chunk["choices"].is_array()) {
            for (const auto & choice : chunk["choices"]) {
                if (choice.is_object() && choice.contains("delta") && choice["delta"].is_object()) {
                    const auto & delta = choice["delta"];
                    if (delta.contains("content") && delta["content"].is_string()) {
                        std::cout << delta["content"].get<std::string>() << std::flush;
                    }
                }
            }
        }
        return true;
    });
    if (!json_lines) {
        std::cout << '\n';
    }
    return 0;
}

int cmd_smoke(int argc, char ** argv) {
    assistlexflow::LocalServerConfig cfg;
    cfg.port = 0;
    cfg.reasoning = assistlexflow::ReasoningMode::Off;
    cfg.threads = 4;
    bool check_tools = false;
    std::uint32_t startup_timeout_ms = 300000;
    std::filesystem::path log_path = "build/smoke.log";

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--model") cfg.model = require_arg(i, argc, argv, "--model");
        else if (arg == "--server") cfg.server = require_arg(i, argc, argv, "--server");
        else if (arg == "--device") cfg.device = require_arg(i, argc, argv, "--device");
        else if (arg == "--port") cfg.port = parse_port(require_arg(i, argc, argv, "--port"), "--port", true);
        else if (arg == "--startup-timeout-ms") {
            startup_timeout_ms = parse_u32(require_arg(i, argc, argv, "--startup-timeout-ms"), "--startup-timeout-ms");
        } else if (arg == "--tools") check_tools = true;
        else if (arg == "--log") log_path = require_arg(i, argc, argv, "--log");
        else throw std::invalid_argument("unknown argument for smoke: " + arg);
    }
    if (cfg.model.empty()) {
        throw std::invalid_argument("--model is required");
    }

    assistlexflow::LocalServerProcess proc(cfg);
    proc.start(log_path);
    if (!proc.wait_ready(startup_timeout_ms)) {
        proc.stop();
        throw std::runtime_error("llama-server failed to become ready; check " + log_path.string());
    }

    assistlexflow::RelayConfig rcfg;
    rcfg.upstream = "http://127.0.0.1:" + std::to_string(proc.port());
    rcfg.port = 0;
    rcfg.emit_stats_headers = true;
    rcfg.optimization.compact_tools.insert("weather");
    rcfg.optimization.ensure_cache_prompt = true;

    assistlexflow::RelayServer relay(std::move(rcfg));
    relay.start();

    try {
        assistlexflow::ChatEndpoint client(relay.base_url());
        nlohmann::json payload = {
            {"model", "local"},
            {"messages", {{{"role", "user"}, {"content", "Reply in one short sentence: what is a cat?"}}}},
            {"max_tokens", 48},
            {"temperature", 0},
        };
        auto resp = client.complete(payload.dump());
        auto parsed = nlohmann::json::parse(resp.body);
        const std::string content = parsed.at("choices").at(0).at("message").at("content").get<std::string>();
        if (content.empty()) {
            throw std::runtime_error("empty non-streaming completion");
        }

        std::string streamed;
        client.stream_chat(payload.dump(), [&](std::string_view sv) {
            auto chunk = nlohmann::json::parse(sv, nullptr, false);
            if (chunk.is_object() && chunk.contains("choices") && chunk["choices"].is_array()) {
                for (const auto & ch : chunk["choices"]) {
                    if (ch.contains("delta") && ch["delta"].contains("content") &&
                        ch["delta"]["content"].is_string()) {
                        streamed += ch["delta"]["content"].get<std::string>();
                    }
                }
            }
            return true;
        });
        if (streamed.empty()) {
            throw std::runtime_error("empty streaming completion");
        }
        std::cout << "Chat JSON and SSE through C++ relay passed\n";

        if (check_tools) {
            nlohmann::json tool_req = {
                {"model", "local"},
                {"messages", {{{"role", "user"}, {"content", "Call the weather tool for Ankara."}}}},
                {"max_tokens", 64},
                {"temperature", 0},
                {"tools", {{
                    {"type", "function"},
                    {"function", {
                        {"name", "weather"},
                        {"description", "Look up the weather in a city"},
                        {"parameters", {
                            {"type", "object"},
                            {"properties", {{"city", {{"type", "string"}}}}},
                            {"required", {"city"}},
                            {"additionalProperties", false},
                        }},
                    }},
                }}},
                {"tool_choice", {{"type", "function"}, {"function", {{"name", "weather"}}}}},
            };
            auto tres = client.complete(tool_req.dump());
            auto tjson = nlohmann::json::parse(tres.body);
            const auto & calls = tjson.at("choices").at(0).at("message").at("tool_calls");
            if (calls.size() != 1 || calls.at(0).at("function").at("name") != "weather") {
                throw std::runtime_error("unexpected tool call");
            }
            auto args = nlohmann::json::parse(calls.at(0).at("function").at("arguments").get<std::string>());
            if (args.value("city", "") != "Ankara") {
                throw std::runtime_error("unexpected tool arguments");
            }
            std::cout << "Structured tool call through C++ relay passed\n";
        }
    } catch (...) {
        relay.stop();
        proc.stop();
        throw;
    }

    relay.stop();
    proc.stop();
    return 0;
}

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const std::size_t mid = values.size() / 2;
    if (values.size() % 2 == 1) return values[mid];
    return 0.5 * (values[mid - 1] + values[mid]);
}

struct BenchCase {
    const char * city;
    const char * code;
    int items;
};

nlohmann::json run_trial(
    const assistlexflow::ChatEndpoint & client,
    const std::string & model,
    const BenchCase & c
) {
    const nlohmann::json schema = {
        {"type", "function"},
        {"function", {
            {"name", "lookup_inventory"},
            {"description", "Read the inventory for a city."},
            {"parameters", {
                {"type", "object"},
                {"properties", {{"city", {{"type", "string"}}}}},
                {"required", {"city"}},
                {"additionalProperties", false},
            }},
        }},
    };

    const nlohmann::json user_msg = {
        {"role", "user"},
        {"content", std::string("Call lookup_inventory for ") + c.city +
                        ". Then reply with the answer_code value only."},
    };

    nlohmann::json first_payload = {
        {"model", model},
        {"messages", {user_msg}},
        {"tools", {schema}},
        {"temperature", 0},
        {"max_tokens", 96},
        {"cache_prompt", false},
        {"seed", 42},
    };

    const auto t0 = std::chrono::steady_clock::now();
    const auto first_resp = client.complete(first_payload.dump());
    const auto t1 = std::chrono::steady_clock::now();
    const double call_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    const auto first_json = nlohmann::json::parse(first_resp.body);
    const auto & assistant_msg = first_json.at("choices").at(0).at("message");
    const auto calls = assistant_msg.value("tool_calls", nlohmann::json::array());

    bool tool_ok = false;
    std::string call_id;
    if (calls.size() == 1 && calls[0].is_object() && calls[0].contains("function")) {
        const auto & fn = calls[0]["function"];
        if (fn.value("name", "") == "lookup_inventory") {
            auto args = nlohmann::json::parse(fn.value("arguments", "{}"), nullptr, false);
            if (args.is_object() && args.value("city", "") == c.city) {
                tool_ok = true;
                call_id = calls[0].value("id", "");
            }
        }
    }

    if (!tool_ok) {
        return {{"city", c.city}, {"tool_ok", false}, {"answer_ok", false}, {"tool_ms", call_ms}};
    }

    nlohmann::json inventory = nlohmann::json::array();
    for (int i = 0; i < c.items; ++i) {
        char sku[24];
        std::snprintf(sku, sizeof(sku), "ITEM-%03d", i);
        inventory.push_back({
            {"sku", sku},
            {"site", c.city},
            {"stock", i + 11},
            {"labels", {"warehouse", "in stock"}},
        });
    }
    const nlohmann::json tool_result_obj = {
        {"answer_code", c.code},
        {"city", c.city},
        {"inventory", inventory},
    };
    const std::string pretty_result = tool_result_obj.dump(2);

    nlohmann::json second_payload = first_payload;
    second_payload["messages"] = {
        user_msg,
        assistant_msg,
        {{"role", "tool"}, {"tool_call_id", call_id}, {"content", pretty_result}},
    };
    second_payload["tool_choice"] = "none";

    const auto t2 = std::chrono::steady_clock::now();
    const auto final_resp = client.complete(second_payload.dump());
    const auto t3 = std::chrono::steady_clock::now();
    const double post_tool_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();

    const auto final_json = nlohmann::json::parse(final_resp.body);
    std::string answer = final_json.at("choices").at(0).at("message").value("content", "");
    while (!answer.empty() && (answer.back() == ' ' || answer.back() == '\n' || answer.back() == '\r')) {
        answer.pop_back();
    }
    while (!answer.empty() && (answer.front() == ' ' || answer.front() == '\n' || answer.front() == '\r')) {
        answer.erase(answer.begin());
    }

    const int prompt_tokens = final_json.at("usage").value("prompt_tokens", 0);
    const double prompt_ms = final_json.contains("timings")
                                 ? final_json["timings"].value("prompt_ms", 0.0)
                                 : 0.0;

    return {
        {"city", c.city},
        {"tool_ok", true},
        {"answer_ok", answer == c.code},
        {"answer", answer},
        {"tool_ms", call_ms},
        {"post_tool_ms", post_tool_ms},
        {"total_ms", call_ms + post_tool_ms},
        {"post_tool_prompt_tokens", prompt_tokens},
        {"post_tool_prefill_ms", prompt_ms},
    };
}

int cmd_bench(int argc, char ** argv) {
    std::string upstream = "http://127.0.0.1:8080";
    std::string model = "local";
    std::uint32_t rounds = 3;
    std::filesystem::path out_path = "build/relay-benchmark.json";

    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--upstream") upstream = require_arg(i, argc, argv, "--upstream");
        else if (arg == "--model") model = require_arg(i, argc, argv, "--model");
        else if (arg == "--rounds") rounds = parse_u32(require_arg(i, argc, argv, "--rounds"), "--rounds");
        else if (arg == "--out") out_path = require_arg(i, argc, argv, "--out");
        else throw std::invalid_argument("unknown argument for bench: " + arg);
    }

    while (!upstream.empty() && upstream.back() == '/') upstream.pop_back();

    assistlexflow::RelayConfig transparent_cfg;
    transparent_cfg.upstream = upstream;
    transparent_cfg.port = 0;
    assistlexflow::RelayServer transparent_relay(transparent_cfg);
    transparent_relay.start();

    assistlexflow::RelayConfig opt_cfg;
    opt_cfg.upstream = upstream;
    opt_cfg.port = 0;
    opt_cfg.emit_stats_headers = true;
    opt_cfg.optimization.compact_tools.insert("lookup_inventory");
    opt_cfg.optimization.compact_tool_schemas = true;
    opt_cfg.optimization.sort_tools_canonically = true;
    assistlexflow::RelayServer opt_relay(opt_cfg);
    opt_relay.start();

    assistlexflow::ChatEndpoint direct_client(upstream + "/v1");
    assistlexflow::ChatEndpoint relay_client(transparent_relay.base_url());
    assistlexflow::ChatEndpoint opt_client(opt_relay.base_url());

    static constexpr std::array<BenchCase, 3> kCases = {{
        {"Ankara", "K14", 12},
        {"İzmir", "M27", 24},
        {"Bursa", "R52", 36},
    }};

    (void)run_trial(direct_client, model, kCases[0]);

    struct ModeRef {
        const char * name;
        const assistlexflow::ChatEndpoint * client;
    };
    const std::array<ModeRef, 3> modes = {{
        {"direct", &direct_client},
        {"relay", &relay_client},
        {"optimized", &opt_client},
    }};

    nlohmann::json runs = nlohmann::json::array();
    for (std::uint32_t r = 0; r < rounds; ++r) {
        for (std::size_t idx = 0; idx < kCases.size(); ++idx) {
            const std::size_t offset = (r + idx) % modes.size();
            for (std::size_t m = 0; m < modes.size(); ++m) {
                const auto & mode = modes[(offset + m) % modes.size()];
                nlohmann::json row = run_trial(*mode.client, model, kCases[idx]);
                row["round"] = r + 1;
                row["mode"] = mode.name;
                runs.push_back(std::move(row));
            }
        }
    }

    nlohmann::json summary = nlohmann::json::object();
    for (const auto & mode : modes) {
        int tool_ok = 0;
        int answer_ok = 0;
        int trials = 0;
        std::vector<double> total_ms, post_ms, prefill_ms, prompt_toks;
        for (const auto & row : runs) {
            if (row["mode"] != mode.name) continue;
            ++trials;
            if (row.value("tool_ok", false)) ++tool_ok;
            if (row.value("answer_ok", false)) ++answer_ok;
            if (row.contains("total_ms")) total_ms.push_back(row["total_ms"].get<double>());
            if (row.contains("post_tool_ms")) post_ms.push_back(row["post_tool_ms"].get<double>());
            if (row.contains("post_tool_prefill_ms")) prefill_ms.push_back(row["post_tool_prefill_ms"].get<double>());
            if (row.contains("post_tool_prompt_tokens")) prompt_toks.push_back(row["post_tool_prompt_tokens"].get<double>());
        }
        summary[mode.name] = {
            {"trials", trials},
            {"tool_success", tool_ok},
            {"answer_success", answer_ok},
            {"median_total_ms", median(total_ms)},
            {"median_post_tool_ms", median(post_ms)},
            {"median_post_tool_prefill_ms", median(prefill_ms)},
            {"median_post_tool_prompt_tokens", median(prompt_toks)},
        };
    }

    const auto opt_stats = opt_relay.stats();
    nlohmann::json report = {
        {"upstream", upstream},
        {"model", model},
        {"cache_prompt", false},
        {"summary", summary},
        {"optimized_relay_stats", {
            {"bytes_in_total", opt_stats.bytes_in_total},
            {"bytes_out_total", opt_stats.bytes_out_total},
            {"bytes_saved_total", opt_stats.bytes_saved_total},
            {"tool_outputs_compacted_total", opt_stats.tool_outputs_compacted_total},
            {"optimization_us_total", opt_stats.optimization_us_total},
        }},
        {"runs", runs},
    };

    if (out_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(out_path.parent_path(), ec);
    }
    std::ofstream out(out_path);
    out << report.dump(2) << '\n';

    std::cout << std::fixed << std::setprecision(1);
    for (const auto & mode : modes) {
        const auto & s = summary[mode.name];
        std::cout << std::left << std::setw(10) << mode.name
                  << " | ok=" << s["answer_success"] << "/" << s["trials"]
                  << " | prompt_tok=" << s["median_post_tool_prompt_tokens"].get<double>()
                  << " | prefill_ms=" << s["median_post_tool_prefill_ms"].get<double>()
                  << " | total_ms=" << s["median_total_ms"].get<double>() << '\n';
    }
    std::cout << "Saved benchmark report to " << out_path << '\n';

    opt_relay.stop();
    transparent_relay.stop();
    return 0;
}

int cmd_info() {
    const auto hw = assistlexflow::probe_hardware();
    const char * kind_str = "cpu";
    if (hw.best_device == assistlexflow::DeviceKind::Gpu) kind_str = "gpu";
    else if (hw.best_device == assistlexflow::DeviceKind::IGpu) kind_str = "igpu";

    const nlohmann::json out = {
        {"version", alf_version()},
        {"best_device", kind_str},
        {"best_backend", hw.best_backend},
        {"gpu_name", hw.gpu_name},
        {"vram_total_mb", hw.vram_total_mb},
        {"vram_free_mb", hw.vram_free_mb},
        {"ram_total_mb", hw.ram_total_mb},
        {"ram_available_mb", hw.ram_available_mb},
        {"cpu_cores", hw.cpu_cores},
        {"cuda_available", hw.cuda_available},
        {"vulkan_available", hw.vulkan_available},
        {"metal_available", hw.metal_available},
    };
    std::cout << out.dump(2) << '\n';
    return 0;
}

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }
    const std::string action = argv[1];
    if (action == "-h" || action == "--help") {
        print_usage();
        return 0;
    }
    if (action == "-V" || action == "--version" || action == "version") {
        std::cout << alf_version() << '\n';
        return 0;
    }
    try {
        if (action == "info") return cmd_info();
        if (action == "serve") return cmd_serve(argc, argv);
        if (action == "relay") return cmd_relay(argc, argv);
        if (action == "chat") return cmd_chat(argc, argv);
        if (action == "smoke") return cmd_smoke(argc, argv);
        if (action == "bench") return cmd_bench(argc, argv);
        std::cerr << "assistlexflow: unknown command '" << action << "'\n";
        return 1;
    } catch (const std::exception & ex) {
        std::cerr << "assistlexflow: " << ex.what() << '\n';
        return 1;
    }
}
