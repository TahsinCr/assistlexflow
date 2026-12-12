#include "bench_common.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using assistlexflow::ReasoningMode;
using assistlexflow::bench::BenchOptions;
using assistlexflow::bench::ModelSpec;

void print_usage() {
    std::cout
        << "assistlexflow_bench - Permanent C++20 token optimization & KV-cache benchmark suite\n\n"
        << "Usage:\n"
        << "  assistlexflow_bench [--suite all|micro|tool-compact|dedup|kv-prefix|prune|multi-slot|quality-stress]\n"
        << "                      [--model label=/path/to/model.gguf]...\n"
        << "                      [--fixtures benchmarks/fixtures/scenarios.json]\n"
        << "                      [--device CUDA0|none] [--rounds 2] [--context 65536]\n"
        << "                      [--reasoning off|auto|on] [--out-dir benchmarks/reports/latest]\n";
}

std::string require_arg(int & i, int argc, char ** argv, const char * flag) {
    if (i + 1 >= argc) {
        throw std::invalid_argument(std::string("missing value for ") + flag);
    }
    return argv[++i];
}

void split_commas(const std::string & s, std::vector<std::string> & out) {
    std::size_t start = 0;
    while (start <= s.size()) {
        const std::size_t comma = s.find(',', start);
        const std::string part =
            (comma == std::string::npos) ? s.substr(start) : s.substr(start, comma - start);
        if (!part.empty()) out.push_back(part);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
}

ModelSpec parse_model_spec(const std::string & s) {
    std::vector<std::string> parts;
    split_commas(s, parts);
    if (parts.empty()) {
        throw std::invalid_argument("empty --model specification");
    }
    ModelSpec spec;
    const std::string & head = parts[0];
    const std::size_t eq = head.find('=');
    if (eq == std::string::npos) {
        spec.path = head;
        spec.label = spec.path.stem().string();
    } else {
        spec.label = head.substr(0, eq);
        spec.path = head.substr(eq + 1);
    }
    for (std::size_t i = 1; i < parts.size(); ++i) {
        const auto & kv = parts[i];
        const std::size_t keq = kv.find('=');
        if (keq == std::string::npos) {
            throw std::invalid_argument("invalid --model option (expected key=value): " + kv);
        }
        const std::string k = kv.substr(0, keq);
        const std::string v = kv.substr(keq + 1);
        if (k == "spec") spec.spec_type = v;
        else if (k == "draft") spec.draft_model = v;
        else if (k == "draft_n") spec.draft_n_max = static_cast<std::uint32_t>(std::stoul(v));
        else if (k == "kv") {
            spec.cache_type_k = v;
            spec.cache_type_v = v;
        } else if (k == "ctk") spec.cache_type_k = v;
        else if (k == "ctv") spec.cache_type_v = v;
        else if (k == "fit") spec.fit = v;
        else throw std::invalid_argument("unknown --model option key: " + k);
    }
    return spec;
}

std::string format_markdown_report(const nlohmann::json & report) {
    std::ostringstream md;
    md << "# AssistLexFlow Benchmark Report\n\n";
    md << "- **Device:** `" << report.value("device", "auto") << "`\n";
    md << "- **Rounds:** `" << report.value("rounds", 1) << "`\n";
    md << "- **Context:** `" << report.value("context", 8192) << "`\n\n";

    if (report.contains("micro") && !report["micro"].is_null()) {
        const auto & micro = report["micro"];
        md << "## 1. Pure C++ Microbenchmarks\n\n";
        md << "### Optimizer Throughput & Latency\n\n";
        md << "| Size | Profile | Bytes In | Bytes Out | p50 (µs) | p95 (µs) | Throughput (MB/s) |\n";
        md << "|---|---|---:|---:|---:|---:|---:|\n";
        md << std::fixed << std::setprecision(2);
        for (const auto & r : micro["optimizer"]) {
            md << "| " << r["size_bucket"].get<std::string>()
               << " | " << r["profile"].get<std::string>()
               << " | " << r["bytes_in"].get<std::uint64_t>()
               << " | " << r["bytes_out"].get<std::uint64_t>()
               << " | " << r["p50_us"].get<double>()
               << " | " << r["p95_us"].get<double>()
               << " | " << r["throughput_mb_s"].get<double>() << " |\n";
        }
        md << "\n### Relay Loopback Overhead & Concurrent SSE\n\n";
        const auto & ro = micro["relay_overhead"];
        const auto & cs = micro["concurrent_sse"];
        md << "- Direct p50 / p95: `" << ro["direct_p50_us"].get<double>() << " µs` / `"
           << ro["direct_p95_us"].get<double>() << " µs`\n";
        md << "- Relay p50 / p95: `" << ro["relay_p50_us"].get<double>() << " µs` / `"
           << ro["relay_p95_us"].get<double>() << " µs` (added p50: `"
           << ro["added_p50_us"].get<double>() << " µs`)\n";
        md << "- Concurrent 8-stream SSE: `" << cs["succeeded"].get<int>() << "/"
           << cs["total_requests"].get<int>() << "` in `" << cs["total_ms"].get<double>()
           << " ms` (`" << cs["streams_per_sec"].get<double>() << " streams/s`)\n\n";
    }

    if (report.contains("models") && report["models"].is_array() && !report["models"].empty()) {
        md << "## 2. Multi-Model Real Inference Suites\n\n";
        md << std::fixed << std::setprecision(1);
        for (const auto & m : report["models"]) {
            md << "### Model: `" << m["label"].get<std::string>() << "`\n\n";
            if (m.contains("error")) {
                md << "> Error: " << m["error"].get<std::string>() << "\n\n";
                continue;
            }
            for (auto it = m["suites"].begin(); it != m["suites"].end(); ++it) {
                md << "#### Suite: `" << it.key() << "`\n\n";
                if (it.value().contains("error")) {
                    md << "> Error: " << it.value()["error"].get<std::string>() << "\n\n";
                    continue;
                }
                md << "| Mode | Pass | Prompt Tok | Cached Tok (`cache_n`) | Eval Tok (`prompt_n`) | Prefill (ms) | Total (ms) | Saved Bytes | Opt (µs) |\n";
                md << "|---|---:|---:|---:|---:|---:|---:|---:|---:|\n";
                const auto & summary = it.value()["summary"];
                for (auto sit = summary.begin(); sit != summary.end(); ++sit) {
                    const auto & s = sit.value();
                    md << "| " << sit.key()
                       << " | " << s["passed"].get<int>() << "/" << s["trials"].get<int>()
                       << " | " << s["median_prompt_tokens"].get<double>()
                       << " | " << s["median_cached_tokens"].get<double>()
                       << " | " << s["median_eval_prompt_tokens"].get<double>()
                       << " | " << s["median_prefill_ms"].get<double>()
                       << " | " << s["median_total_ms"].get<double>()
                       << " | " << s["median_bytes_saved"].get<double>()
                       << " | " << s["median_opt_us"].get<double>() << " |\n";
                }
                md << '\n';
            }
        }
    }
    return md.str();
}

}  // namespace

int main(int argc, char ** argv) {
    try {
        BenchOptions opts;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "-h" || arg == "--help") {
                print_usage();
                return 0;
            } else if (arg == "--suite") {
                split_commas(require_arg(i, argc, argv, "--suite"), opts.suites);
            } else if (arg == "--model") {
                opts.models.push_back(parse_model_spec(require_arg(i, argc, argv, "--model")));
            } else if (arg == "--fixtures") {
                opts.fixtures_path = require_arg(i, argc, argv, "--fixtures");
            } else if (arg == "--device") {
                opts.device = require_arg(i, argc, argv, "--device");
            } else if (arg == "--rounds") {
                opts.rounds = std::stoi(require_arg(i, argc, argv, "--rounds"));
            } else if (arg == "--context") {
                opts.context = static_cast<std::uint32_t>(std::stoul(require_arg(i, argc, argv, "--context")));
            } else if (arg == "--out-dir") {
                opts.out_dir = require_arg(i, argc, argv, "--out-dir");
            } else if (arg == "--reasoning") {
                const std::string r = require_arg(i, argc, argv, "--reasoning");
                if (r == "off") opts.reasoning = ReasoningMode::Off;
                else if (r == "auto") opts.reasoning = ReasoningMode::Auto;
                else if (r == "on") opts.reasoning = ReasoningMode::On;
                else throw std::invalid_argument("invalid --reasoning value");
            } else {
                throw std::invalid_argument("unknown argument: " + arg);
            }
        }

        if (opts.suites.empty()) {
            opts.suites.emplace_back("all");
        }

        bool need_micro = false;
        bool need_models = false;
        for (const auto & s : opts.suites) {
            if (s == "all") {
                need_micro = true;
                need_models = true;
            } else if (s == "micro") {
                need_micro = true;
            } else if (s == "tool-compact" || s == "dedup" || s == "kv-prefix" ||
                       s == "prune" || s == "multi-slot" || s == "quality-stress") {
                need_models = true;
            } else {
                throw std::invalid_argument("unknown suite: " + s);
            }
        }

        if (need_models && opts.models.empty()) {
            ModelSpec def;
            def.label = "qwen-2b";
            def.path = "data/models/Qwen3.5-2B-Q4_K_S.gguf";
            opts.models.push_back(std::move(def));
        }

        std::filesystem::create_directories(opts.out_dir);

        nlohmann::json report = {
            {"device", opts.device.value_or("auto")},
            {"rounds", opts.rounds},
            {"context", opts.context},
            {"micro", nullptr},
            {"models", nlohmann::json::array()},
        };

        if (need_micro) {
            std::cout << "[bench] Running C++20 microbenchmarks...\n" << std::flush;
            report["micro"] = assistlexflow::bench::run_micro_benchmarks();
        }

        if (need_models) {
            std::ifstream f(opts.fixtures_path);
            if (!f) {
                throw std::runtime_error("failed to open fixtures file: " + opts.fixtures_path.string());
            }
            const nlohmann::json fixtures = nlohmann::json::parse(f);
            for (const auto & model : opts.models) {
                std::cout << "[bench] Running model suites for " << model.label
                          << " (" << model.path.filename().string() << ")...\n" << std::flush;
                report["models"].push_back(
                    assistlexflow::bench::run_model_scenarios(model, fixtures, opts));
            }
        }

        const std::string md = format_markdown_report(report);
        {
            std::ofstream jf(opts.out_dir / "report.json");
            jf << report.dump(2) << '\n';
        }
        {
            std::ofstream mf(opts.out_dir / "report.md");
            mf << md;
        }

        std::cout << '\n' << md << "\nReports saved under " << opts.out_dir << '\n';
        return 0;
    } catch (const std::exception & ex) {
        std::cerr << "assistlexflow_bench: " << ex.what() << '\n';
        return 1;
    }
}
