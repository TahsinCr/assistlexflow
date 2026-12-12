#pragma once

#include "assistlexflow/types.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace assistlexflow {

struct OptimizationResult {
    std::string body;
    bool modified = false;
    OptimizationStats stats;
};

class RequestOptimizer {
public:
    explicit RequestOptimizer(OptimizationConfig config = {});

    [[nodiscard]] const OptimizationConfig & config() const noexcept { return config_; }

    [[nodiscard]] OptimizationResult optimize(
        std::string_view request_json,
        std::optional<std::int32_t> slot_override = std::nullopt,
        std::optional<ReasoningControl> reasoning_override = std::nullopt,
        std::optional<SamplingProfile> profile_override = std::nullopt
    ) const;

    // Exposed for deterministic testing and standalone tool output minification.
    [[nodiscard]] static std::optional<std::string> minify_strict_json(std::string_view input);

private:
    OptimizationConfig config_;
};

}  // namespace assistlexflow
