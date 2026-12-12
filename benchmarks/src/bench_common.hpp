#pragma once

#include "assistlexflow/local_server.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace assistlexflow::bench {

struct ModelSpec {
    std::string label;
    std::filesystem::path path;
    std::optional<std::string> spec_type;
    std::optional<std::filesystem::path> draft_model;
    std::optional<std::uint32_t> draft_n_max;
    std::optional<std::string> cache_type_k;
    std::optional<std::string> cache_type_v;
    std::optional<std::string> fit;
};

struct BenchOptions {
    std::vector<std::string> suites;
    std::vector<ModelSpec> models;
    std::filesystem::path fixtures_path = "benchmarks/fixtures/scenarios.json";
    std::optional<std::string> device = std::string("CUDA0");
    int rounds = 2;
    ReasoningMode reasoning = ReasoningMode::Off;
    std::uint32_t context = 65536;
    std::filesystem::path out_dir = "benchmarks/reports/latest";
};

inline double percentile(std::vector<double> values, double pct) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const double idx = (pct / 100.0) * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(idx);
    const std::size_t hi = std::min(lo + 1, values.size() - 1);
    const double frac = idx - static_cast<double>(lo);
    return values[lo] * (1.0 - frac) + values[hi] * frac;
}

inline double median(std::vector<double> values) {
    return percentile(std::move(values), 50.0);
}

nlohmann::json run_micro_benchmarks();
nlohmann::json run_model_scenarios(
    const ModelSpec & model,
    const nlohmann::json & fixtures,
    const BenchOptions & opts
);

}  // namespace assistlexflow::bench
