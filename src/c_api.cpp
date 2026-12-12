#include "assistlexflow/assistlexflow.h"

#include "assistlexflow/local_server.hpp"
#include "assistlexflow/optimizer.hpp"
#include "assistlexflow/relay.hpp"
#include "assistlexflow/system.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <memory>
#include <new>
#include <string>

struct alf_optimizer {
    assistlexflow::RequestOptimizer impl;
};

struct alf_relay {
    assistlexflow::RelayServer impl;
};

struct alf_server {
    assistlexflow::LocalServerProcess impl;
};

namespace {

thread_local std::string g_last_error;

void set_error(const char * msg) {
    g_last_error = msg ? msg : "";
}

void copy_cstr(char * dst, size_t cap, const std::string & src) {
    if (!dst || cap == 0) return;
    const size_t n = (src.size() < cap - 1) ? src.size() : (cap - 1);
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

assistlexflow::SamplingProfile to_cpp_profile(int32_t p) {
    switch (p) {
        case 1: return assistlexflow::SamplingProfile::ToolStrict;
        case 2: return assistlexflow::SamplingProfile::Balanced;
        case 3: return assistlexflow::SamplingProfile::VoiceFast;
        default: return assistlexflow::SamplingProfile::Unset;
    }
}

assistlexflow::OptimizationConfig to_cpp_opt(const alf_optimization_config_t & c) {
    assistlexflow::OptimizationConfig out;
    if (c.compact_tools && c.compact_tools_count > 0) {
        for (size_t i = 0; i < c.compact_tools_count; ++i) {
            if (c.compact_tools[i]) {
                out.compact_tools.emplace(c.compact_tools[i]);
            }
        }
    }
    out.compact_all_tool_json = (c.compact_all_tool_json != 0);
    out.compact_tool_arguments = (c.compact_tool_arguments != 0);
    out.compact_tool_schemas = (c.compact_tool_schemas != 0);
    out.sort_tools_canonically = (c.sort_tools_canonically != 0);
    out.deduplicate_tool_outputs = (c.deduplicate_tool_outputs != 0);
    if (c.dedup_min_bytes > 0) {
        out.dedup_min_bytes = c.dedup_min_bytes;
    }
    out.ensure_cache_prompt = (c.ensure_cache_prompt != 0);
    if (c.default_slot_id >= 0) {
        out.default_slot_id = c.default_slot_id;
    }
    out.prune_redundant_schema_fields = (c.prune_redundant_schema_fields != 0);
    out.prune_old_tool_outputs = (c.prune_old_tool_outputs != 0);
    if (c.keep_recent_tool_turns > 0) {
        out.keep_recent_tool_turns = c.keep_recent_tool_turns;
    }
    if (c.prune_min_bytes > 0) {
        out.prune_min_bytes = c.prune_min_bytes;
    }
    if (c.prune_preview_bytes > 0) {
        out.prune_preview_bytes = c.prune_preview_bytes;
    }
    out.normalize_text_whitespace = (c.normalize_text_whitespace != 0);
    if (c.default_reasoning == 0) {
        out.default_reasoning = assistlexflow::ReasoningControl::Off;
    } else if (c.default_reasoning > 0) {
        out.default_reasoning = assistlexflow::ReasoningControl::On;
    }
    out.sampling_profile = to_cpp_profile(c.sampling_profile);
    return out;
}

assistlexflow::LocalServerConfig to_cpp_server(const alf_server_config_t & c) {
    assistlexflow::LocalServerConfig out;
    if (!c.model || !c.model[0]) {
        throw std::invalid_argument("server model path must be non-empty");
    }
    out.model = c.model;
    if (c.server && c.server[0]) out.server = c.server;
    if (c.alias && c.alias[0]) out.alias = c.alias;
    if (c.device && c.device[0]) out.device = std::string(c.device);
    out.port = c.port;
    out.context = (c.context > 0) ? c.context : 65536u;
    out.parallel = (c.parallel > 0) ? c.parallel : 1u;
    if (c.threads > 0) out.threads = c.threads;
    if (c.reasoning == 1) out.reasoning = assistlexflow::ReasoningMode::On;
    else if (c.reasoning == 2) out.reasoning = assistlexflow::ReasoningMode::Off;
    else out.reasoning = assistlexflow::ReasoningMode::Auto;
    out.auto_scale = (c.auto_scale != 0);
    if (c.n_gpu_layers && c.n_gpu_layers[0]) out.n_gpu_layers = std::string(c.n_gpu_layers);
    if (c.cache_type_k && c.cache_type_k[0]) out.cache_type_k = std::string(c.cache_type_k);
    if (c.cache_type_v && c.cache_type_v[0]) out.cache_type_v = std::string(c.cache_type_v);
    if (c.fit && c.fit[0]) out.fit = std::string(c.fit);
    if (c.flash_attn && c.flash_attn[0]) out.flash_attn = std::string(c.flash_attn);
    if (c.spec_type && c.spec_type[0]) out.spec_type = std::string(c.spec_type);
    if (c.draft_model && c.draft_model[0]) out.draft_model = std::filesystem::path(c.draft_model);
    if (c.draft_n_max > 0) out.draft_n_max = c.draft_n_max;
    if (c.batch_size > 0) out.batch_size = c.batch_size;
    if (c.ubatch_size > 0) out.ubatch_size = c.ubatch_size;
    out.kv_unified = (c.kv_unified != 0);
    out.no_mmap = (c.no_mmap != 0);
    out.mlock = (c.mlock != 0);
    out.no_kv_offload = (c.no_kv_offload != 0);
    if (c.oom_score_adj < -1000) {
        out.oom_score_adj = std::nullopt;
    } else {
        out.oom_score_adj = c.oom_score_adj;
    }
    return out;
}

}  // namespace

extern "C" {

const char * alf_version(void) {
#ifdef ASSISTLEXFLOW_VERSION_STRING
    return ASSISTLEXFLOW_VERSION_STRING;
#else
    return ALF_VERSION_STRING;
#endif
}

uint32_t alf_abi_version(void) {
    return ALF_ABI_VERSION;
}

const char * alf_status_string(alf_status_t status) {
    switch (status) {
        case ALF_OK: return "ok";
        case ALF_ERR_INVALID_ARG: return "invalid argument";
        case ALF_ERR_IO: return "io error";
        case ALF_ERR_JSON: return "json error";
        case ALF_ERR_RUNTIME: return "runtime error";
    }
    return "unknown";
}

const char * alf_last_error(void) {
    return g_last_error.c_str();
}

alf_status_t alf_get_hardware_profile(alf_hardware_profile_t * out_profile) {
    if (!out_profile) {
        set_error("out_profile must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    if (out_profile->struct_size != 0 &&
        out_profile->struct_size != sizeof(alf_hardware_profile_t)) {
        set_error("invalid alf_hardware_profile_t struct_size");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const auto hw = assistlexflow::probe_hardware();
        std::memset(out_profile, 0, sizeof(*out_profile));
        out_profile->struct_size = sizeof(alf_hardware_profile_t);
        out_profile->best_device = static_cast<alf_device_type_t>(hw.best_device);
        out_profile->vram_total_mb = hw.vram_total_mb;
        out_profile->vram_free_mb = hw.vram_free_mb;
        out_profile->ram_total_mb = hw.ram_total_mb;
        out_profile->ram_available_mb = hw.ram_available_mb;
        out_profile->cpu_cores = hw.cpu_cores;
        out_profile->cuda_available = hw.cuda_available ? 1 : 0;
        out_profile->vulkan_available = hw.vulkan_available ? 1 : 0;
        out_profile->metal_available = hw.metal_available ? 1 : 0;
        copy_cstr(out_profile->best_backend, sizeof(out_profile->best_backend), hw.best_backend);
        copy_cstr(out_profile->gpu_name, sizeof(out_profile->gpu_name), hw.gpu_name);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

alf_optimization_config_t alf_optimization_config_default(void) {
    alf_optimization_config_t cfg{};
    cfg.struct_size = sizeof(alf_optimization_config_t);
    cfg.compact_tools = nullptr;
    cfg.compact_tools_count = 0;
    cfg.compact_all_tool_json = 0;
    cfg.compact_tool_arguments = 0;
    cfg.compact_tool_schemas = 0;
    cfg.sort_tools_canonically = 0;
    cfg.deduplicate_tool_outputs = 0;
    cfg.dedup_min_bytes = 256;
    cfg.ensure_cache_prompt = 0;
    cfg.default_slot_id = -1;
    cfg.prune_redundant_schema_fields = 0;
    cfg.prune_old_tool_outputs = 0;
    cfg.keep_recent_tool_turns = 2;
    cfg.prune_min_bytes = 2048;
    cfg.prune_preview_bytes = 256;
    cfg.normalize_text_whitespace = 0;
    cfg.default_reasoning = -1;
    cfg.sampling_profile = 0;
    return cfg;
}

alf_relay_config_t alf_relay_config_default(void) {
    alf_relay_config_t cfg{};
    cfg.struct_size = sizeof(alf_relay_config_t);
    cfg.upstream = "http://127.0.0.1:8080";
    cfg.port = 8081;
    cfg.max_connections = 8;
    cfg.max_body_bytes = 8u * 1024u * 1024u;
    cfg.timeout_ms = 120000;
    cfg.emit_stats_headers = 0;
    cfg.optimization = alf_optimization_config_default();
    cfg.enable_repetition_guard = 0;
    return cfg;
}

alf_server_config_t alf_server_config_default(void) {
    alf_server_config_t cfg{};
    cfg.struct_size = sizeof(alf_server_config_t);
    cfg.model = nullptr;
    cfg.server = nullptr;
    cfg.alias = "local";
    cfg.device = nullptr;
    cfg.port = 8080;
    cfg.context = 65536;
    cfg.parallel = 1;
    cfg.threads = 0;
    cfg.reasoning = 0;
    cfg.auto_scale = 0;
    cfg.n_gpu_layers = nullptr;
    cfg.cache_type_k = nullptr;
    cfg.cache_type_v = nullptr;
    cfg.fit = nullptr;
    cfg.flash_attn = nullptr;
    cfg.spec_type = nullptr;
    cfg.draft_model = nullptr;
    cfg.draft_n_max = 0;
    cfg.batch_size = 0;
    cfg.ubatch_size = 0;
    cfg.kv_unified = 0;
    cfg.no_mmap = 0;
    cfg.mlock = 0;
    cfg.no_kv_offload = 0;
    cfg.oom_score_adj = 900;
    return cfg;
}

alf_status_t alf_optimizer_create(
    const alf_optimization_config_t * config,
    alf_optimizer_t ** out_optimizer
) {
    if (!out_optimizer) {
        set_error("out_optimizer must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    *out_optimizer = nullptr;
    if (config && config->struct_size != sizeof(alf_optimization_config_t)) {
        set_error("invalid alf_optimization_config_t struct_size");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        assistlexflow::OptimizationConfig cpp_cfg =
            config ? to_cpp_opt(*config) : assistlexflow::OptimizationConfig{};
        auto * handle = new alf_optimizer{assistlexflow::RequestOptimizer(std::move(cpp_cfg))};
        *out_optimizer = handle;
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

void alf_optimizer_free(alf_optimizer_t * optimizer) {
    delete optimizer;
}

alf_status_t alf_optimizer_optimize_request(
    const alf_optimizer_t * optimizer,
    const char * input_json,
    size_t input_len,
    int32_t slot_override,
    char ** out_json,
    size_t * out_len,
    alf_optimization_stats_t * out_stats
) {
    return alf_optimizer_optimize_request_ex(
        optimizer, input_json, input_len, slot_override, -1, 0, out_json, out_len, out_stats);
}

alf_status_t alf_optimizer_optimize_request_ex(
    const alf_optimizer_t * optimizer,
    const char * input_json,
    size_t input_len,
    int32_t slot_override,
    int32_t reasoning_override,
    int32_t profile_override,
    char ** out_json,
    size_t * out_len,
    alf_optimization_stats_t * out_stats
) {
    if (!optimizer || !input_json || !out_json) {
        set_error("optimizer, input_json, and out_json must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    *out_json = nullptr;
    if (out_len) *out_len = 0;
    try {
        const std::optional<std::int32_t> slot =
            (slot_override >= 0) ? std::optional<std::int32_t>(slot_override) : std::nullopt;
        std::optional<assistlexflow::ReasoningControl> reasoning;
        if (reasoning_override == 0) reasoning = assistlexflow::ReasoningControl::Off;
        else if (reasoning_override > 0) reasoning = assistlexflow::ReasoningControl::On;
        std::optional<assistlexflow::SamplingProfile> profile;
        if (profile_override > 0) profile = to_cpp_profile(profile_override);

        const auto res = optimizer->impl.optimize(
            std::string_view(input_json, input_len), slot, reasoning, profile);
        char * buf = static_cast<char *>(std::malloc(res.body.size() + 1));
        if (!buf) {
            set_error("out of memory");
            return ALF_ERR_RUNTIME;
        }
        std::memcpy(buf, res.body.data(), res.body.size());
        buf[res.body.size()] = '\0';
        *out_json = buf;
        if (out_len) *out_len = res.body.size();
        if (out_stats) {
            out_stats->bytes_in = res.stats.bytes_in;
            out_stats->bytes_out = res.stats.bytes_out;
            out_stats->tool_outputs_compacted = res.stats.tool_outputs_compacted;
            out_stats->tool_arguments_compacted = res.stats.tool_arguments_compacted;
            out_stats->tool_outputs_deduplicated = res.stats.tool_outputs_deduplicated;
            out_stats->schemas_compacted = res.stats.schemas_compacted;
            out_stats->tools_sorted = res.stats.tools_sorted;
            out_stats->duration_us = res.stats.duration_us;
            out_stats->schema_fields_pruned = res.stats.schema_fields_pruned;
            out_stats->tool_outputs_pruned = res.stats.tool_outputs_pruned;
            out_stats->whitespace_normalized = res.stats.whitespace_normalized;
        }
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

void alf_string_free(char * ptr) {
    std::free(ptr);
}

alf_status_t alf_relay_create(const alf_relay_config_t * config, alf_relay_t ** out_relay) {
    if (!config || !out_relay) {
        set_error("config and out_relay must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    *out_relay = nullptr;
    if (config->struct_size != sizeof(alf_relay_config_t) ||
        config->optimization.struct_size != sizeof(alf_optimization_config_t)) {
        set_error("invalid config struct_size");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        assistlexflow::RelayConfig cpp_cfg;
        if (config->upstream) cpp_cfg.upstream = config->upstream;
        cpp_cfg.port = config->port;
        cpp_cfg.max_connections = config->max_connections;
        cpp_cfg.max_body_bytes = config->max_body_bytes;
        cpp_cfg.timeout_ms = config->timeout_ms;
        cpp_cfg.emit_stats_headers = (config->emit_stats_headers != 0);
        cpp_cfg.enable_repetition_guard = (config->enable_repetition_guard != 0);
        cpp_cfg.optimization = to_cpp_opt(config->optimization);
        *out_relay = new alf_relay{assistlexflow::RelayServer(std::move(cpp_cfg))};
        return ALF_OK;
    } catch (const std::invalid_argument & ex) {
        set_error(ex.what());
        return ALF_ERR_INVALID_ARG;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_relay_start(alf_relay_t * relay) {
    if (!relay) {
        set_error("relay must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        relay->impl.start();
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

void alf_relay_stop(alf_relay_t * relay) {
    if (relay) relay->impl.stop();
}

void alf_relay_free(alf_relay_t * relay) {
    delete relay;
}

uint16_t alf_relay_port(const alf_relay_t * relay) {
    return relay ? relay->impl.port() : 0;
}

alf_status_t alf_relay_get_stats(const alf_relay_t * relay, alf_relay_stats_t * out_stats) {
    if (!relay || !out_stats) {
        set_error("relay and out_stats must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    const auto s = relay->impl.stats();
    out_stats->requests_total = s.requests_total;
    out_stats->requests_active = s.requests_active;
    out_stats->requests_rejected_capacity = s.requests_rejected_capacity;
    out_stats->requests_rejected_size = s.requests_rejected_size;
    out_stats->upstream_errors = s.upstream_errors;
    out_stats->bytes_in_total = s.bytes_in_total;
    out_stats->bytes_out_total = s.bytes_out_total;
    out_stats->bytes_saved_total = s.bytes_saved_total;
    out_stats->tool_outputs_compacted_total = s.tool_outputs_compacted_total;
    out_stats->tool_outputs_deduplicated_total = s.tool_outputs_deduplicated_total;
    out_stats->optimization_us_total = s.optimization_us_total;
    out_stats->streams_aborted_repetition = s.streams_aborted_repetition;
    return ALF_OK;
}

alf_status_t alf_server_create(const alf_server_config_t * config, alf_server_t ** out_server) {
    if (!config || !out_server) {
        set_error("config and out_server must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    *out_server = nullptr;
    if (config->struct_size != sizeof(alf_server_config_t)) {
        set_error("invalid alf_server_config_t struct_size");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        *out_server = new alf_server{assistlexflow::LocalServerProcess(to_cpp_server(*config))};
        return ALF_OK;
    } catch (const std::invalid_argument & ex) {
        set_error(ex.what());
        return ALF_ERR_INVALID_ARG;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_server_start(alf_server_t * server, const char * log_file) {
    if (!server) {
        set_error("server must not be null");
        return ALF_ERR_INVALID_ARG;
    }
    try {
        std::optional<std::filesystem::path> log_path;
        if (log_file && log_file[0]) log_path = std::filesystem::path(log_file);
        server->impl.start(std::move(log_path));
        return ALF_OK;
    } catch (const std::invalid_argument & ex) {
        set_error(ex.what());
        return ALF_ERR_INVALID_ARG;
    } catch (const std::exception & ex) {
        set_error(ex.what());
        return ALF_ERR_RUNTIME;
    }
}

int alf_server_wait_ready(alf_server_t * server, uint32_t timeout_ms) {
    if (!server) return 0;
    return server->impl.wait_ready(timeout_ms) ? 1 : 0;
}

void alf_server_stop(alf_server_t * server, uint32_t graceful_timeout_ms) {
    if (server) server->impl.stop(graceful_timeout_ms);
}

void alf_server_free(alf_server_t * server) {
    delete server;
}

int alf_server_is_running(alf_server_t * server) {
    return (server && server->impl.is_running()) ? 1 : 0;
}

uint16_t alf_server_port(const alf_server_t * server) {
    return server ? server->impl.port() : 0;
}

alf_status_t alf_server_base_url(const alf_server_t * server, char * out_buf, size_t out_cap) {
    if (!server || !out_buf || out_cap == 0) {
        set_error("server and valid output buffer are required");
        return ALF_ERR_INVALID_ARG;
    }
    const std::string url = server->impl.base_url();
    if (url.size() + 1 > out_cap) {
        set_error("output buffer too small");
        return ALF_ERR_INVALID_ARG;
    }
    copy_cstr(out_buf, out_cap, url);
    return ALF_OK;
}

}  // extern "C"
