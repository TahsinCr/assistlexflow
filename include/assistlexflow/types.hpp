#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>

namespace assistlexflow {

enum class ReasoningControl {
    Unset,
    Off,
    On,
};

enum class SamplingProfile {
    Unset,
    ToolStrict,
    Balanced,
    VoiceFast,
};

struct OptimizationConfig {
    std::unordered_set<std::string> compact_tools;
    bool compact_all_tool_json = false;
    bool compact_tool_arguments = false;
    bool compact_tool_schemas = false;
    bool sort_tools_canonically = false;
    bool deduplicate_tool_outputs = false;
    std::size_t dedup_min_bytes = 256;
    bool ensure_cache_prompt = false;
    std::optional<std::int32_t> default_slot_id;
    bool prune_redundant_schema_fields = false;
    bool prune_old_tool_outputs = false;
    std::size_t keep_recent_tool_turns = 2;
    std::size_t prune_min_bytes = 2048;
    std::size_t prune_preview_bytes = 256;
    bool normalize_text_whitespace = false;
    ReasoningControl default_reasoning = ReasoningControl::Unset;
    SamplingProfile sampling_profile = SamplingProfile::Unset;

    [[nodiscard]] bool any_enabled() const noexcept {
        return !compact_tools.empty() || compact_all_tool_json || compact_tool_arguments ||
               compact_tool_schemas || sort_tools_canonically || deduplicate_tool_outputs ||
               ensure_cache_prompt || default_slot_id.has_value() ||
               prune_redundant_schema_fields || prune_old_tool_outputs ||
               normalize_text_whitespace || default_reasoning != ReasoningControl::Unset ||
               sampling_profile != SamplingProfile::Unset;
    }
};

struct OptimizationStats {
    std::uint64_t bytes_in = 0;
    std::uint64_t bytes_out = 0;
    std::uint64_t tool_outputs_compacted = 0;
    std::uint64_t tool_arguments_compacted = 0;
    std::uint64_t tool_outputs_deduplicated = 0;
    std::uint64_t schemas_compacted = 0;
    std::uint64_t tools_sorted = 0;
    std::uint64_t schema_fields_pruned = 0;
    std::uint64_t tool_outputs_pruned = 0;
    std::uint64_t whitespace_normalized = 0;
    bool cache_prompt_injected = false;
    bool slot_assigned = false;
    bool reasoning_overridden = false;
    bool sampling_defaults_injected = false;
    std::uint64_t duration_us = 0;

    [[nodiscard]] std::int64_t bytes_delta() const noexcept {
        return static_cast<std::int64_t>(bytes_in) - static_cast<std::int64_t>(bytes_out);
    }
};

struct RelayConfig {
    std::string upstream = "http://127.0.0.1:8080";
    std::uint16_t port = 8081;
    std::uint32_t max_connections = 8;
    std::size_t max_body_bytes = 8u * 1024u * 1024u;
    std::uint32_t timeout_ms = 120000;
    bool emit_stats_headers = false;
    bool enable_repetition_guard = false;
    std::size_t repetition_min_window = 24;
    std::size_t repetition_max_repeats = 5;
    OptimizationConfig optimization;
};

struct RelayStatsSnapshot {
    std::uint64_t requests_total = 0;
    std::uint64_t requests_active = 0;
    std::uint64_t requests_rejected_capacity = 0;
    std::uint64_t requests_rejected_size = 0;
    std::uint64_t upstream_errors = 0;
    std::uint64_t bytes_in_total = 0;
    std::uint64_t bytes_out_total = 0;
    std::uint64_t bytes_saved_total = 0;
    std::uint64_t tool_outputs_compacted_total = 0;
    std::uint64_t tool_outputs_deduplicated_total = 0;
    std::uint64_t optimization_us_total = 0;
    std::uint64_t streams_aborted_repetition = 0;
};

}  // namespace assistlexflow
