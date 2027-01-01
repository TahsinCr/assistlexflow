#include "assistlexflow/assistlexflow.h"

#include "assistlexflow/local_server.hpp"
#include "assistlexflow/model_manager.hpp"
#include "assistlexflow/optimizer.hpp"
#include "assistlexflow/relay.hpp"
#include "assistlexflow/system.hpp"

#include <atomic>
#include <cstddef>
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

struct alf_cancel_token {
    std::atomic<bool> cancelled{false};
};

namespace {

thread_local std::string g_last_error;
thread_local alf_status_t g_last_error_code = ALF_OK;

void set_error(const char * msg, alf_status_t code = ALF_ERR_RUNTIME) {
    g_last_error = msg ? msg : "";
    g_last_error_code = code;
}

alf_status_t map_mm_error(assistlexflow::ModelManagerError err) {
    switch (err) {
        case assistlexflow::ModelManagerError::Ok: return ALF_OK;
        case assistlexflow::ModelManagerError::InvalidArg: return ALF_ERR_INVALID_ARG;
        case assistlexflow::ModelManagerError::Io: return ALF_ERR_IO;
        case assistlexflow::ModelManagerError::Json: return ALF_ERR_JSON;
        case assistlexflow::ModelManagerError::NotFound: return ALF_ERR_NOT_FOUND;
        case assistlexflow::ModelManagerError::Network: return ALF_ERR_NETWORK;
        case assistlexflow::ModelManagerError::Checksum: return ALF_ERR_CHECKSUM;
        case assistlexflow::ModelManagerError::Cancelled: return ALF_ERR_CANCELLED;
        case assistlexflow::ModelManagerError::Unsupported: return ALF_ERR_UNSUPPORTED;
    }
    return ALF_ERR_RUNTIME;
}

alf_status_t classify_runtime_error(const std::string & msg) {
    if (msg.find("out of memory") != std::string::npos ||
        msg.find("Out of memory") != std::string::npos ||
        msg.find("OOM") != std::string::npos ||
        msg.find("failed to allocate") != std::string::npos) {
        return ALF_ERR_OOM;
    }
    if (msg.find("context") != std::string::npos &&
        (msg.find("exceed") != std::string::npos || msg.find("overflow") != std::string::npos)) {
        return ALF_ERR_CONTEXT_OVERFLOW;
    }
    if (msg.find("failed to load model") != std::string::npos ||
        msg.find("model load") != std::string::npos) {
        return ALF_ERR_MODEL_LOAD;
    }
    if (msg.find("timed out") != std::string::npos || msg.find("timeout") != std::string::npos) {
        return ALF_ERR_TIMEOUT;
    }
    return ALF_ERR_RUNTIME;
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
    out.max_vram_mb = c.max_vram_mb;
    out.max_threads = c.max_threads;
    out.device_index = c.device_index;
    switch (c.backend) {
        case ALF_BACKEND_CPU: out.backend = assistlexflow::ServerBackendMode::Cpu; break;
        case ALF_BACKEND_GPU: out.backend = assistlexflow::ServerBackendMode::Gpu; break;
        case ALF_BACKEND_VULKAN: out.backend = assistlexflow::ServerBackendMode::Vulkan; break;
        case ALF_BACKEND_METAL: out.backend = assistlexflow::ServerBackendMode::Metal; break;
        case ALF_BACKEND_CUDA: out.backend = assistlexflow::ServerBackendMode::Cuda; break;
        default: out.backend = assistlexflow::ServerBackendMode::Auto; break;
    }
    out.idle_timeout_ms = c.idle_timeout_ms;
    return out;
}

alf_server_config_t read_compat_server_config(const alf_server_config_t * config) {
    alf_server_config_t normalized = alf_server_config_default();
    if (!config) return normalized;
    const size_t copy_n = (config->struct_size < sizeof(alf_server_config_t))
        ? config->struct_size
        : sizeof(alf_server_config_t);
    std::memcpy(&normalized, config, copy_n);
    normalized.struct_size = sizeof(alf_server_config_t);
    return normalized;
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
        case ALF_ERR_OOM: return "out of memory";
        case ALF_ERR_MODEL_LOAD: return "model load failed";
        case ALF_ERR_CONTEXT_OVERFLOW: return "context overflow";
        case ALF_ERR_CANCELLED: return "cancelled";
        case ALF_ERR_TIMEOUT: return "timeout";
        case ALF_ERR_NOT_FOUND: return "not found";
        case ALF_ERR_NETWORK: return "network error";
        case ALF_ERR_CHECKSUM: return "checksum mismatch";
        case ALF_ERR_UNSUPPORTED: return "unsupported feature";
    }
    return "unknown";
}

const char * alf_last_error(void) {
    return g_last_error.c_str();
}

alf_status_t alf_last_error_code(void) {
    return g_last_error_code;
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
    cfg.max_vram_mb = 0;
    cfg.max_threads = 0;
    cfg.device_index = -1;
    cfg.backend = ALF_BACKEND_AUTO;
    cfg.idle_timeout_ms = 0;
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
        set_error("config and out_server must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    *out_server = nullptr;
    constexpr size_t kMinServerConfigSize = offsetof(alf_server_config_t, max_vram_mb);
    if (config->struct_size < kMinServerConfigSize || config->struct_size > sizeof(alf_server_config_t)) {
        set_error("invalid alf_server_config_t struct_size", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const alf_server_config_t compat = read_compat_server_config(config);
        *out_server = new alf_server{assistlexflow::LocalServerProcess(to_cpp_server(compat))};
        return ALF_OK;
    } catch (const std::invalid_argument & ex) {
        set_error(ex.what(), ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    } catch (const std::exception & ex) {
        const std::string msg = ex.what();
        const alf_status_t code = classify_runtime_error(msg);
        set_error(msg.c_str(), code);
        return code;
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

void alf_relay_attach_server(alf_relay_t * relay, alf_server_t * server) {
    if (!relay) return;
    if (!server) {
        relay->impl.set_activity_callback({});
        return;
    }
    relay->impl.set_activity_callback([server]() {
        server->impl.touch_activity();
    });
}

alf_server_state_t alf_server_state(alf_server_t * server) {
    if (!server) return ALF_SERVER_STOPPED;
    return static_cast<alf_server_state_t>(server->impl.state());
}

alf_status_t alf_server_switch_model(
    alf_server_t * server,
    const alf_server_config_t * new_config,
    uint32_t timeout_ms
) {
    if (!server || !new_config) {
        set_error("server and new_config must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    constexpr size_t kMinServerConfigSize = offsetof(alf_server_config_t, max_vram_mb);
    if (new_config->struct_size < kMinServerConfigSize || new_config->struct_size > sizeof(alf_server_config_t)) {
        set_error("invalid alf_server_config_t struct_size", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const alf_server_config_t compat = read_compat_server_config(new_config);
        const bool ok = server->impl.switch_model(to_cpp_server(compat), timeout_ms);
        if (!ok) {
            const std::string err = server->impl.last_error_text();
            const alf_status_t code = err.empty() ? ALF_ERR_MODEL_LOAD : classify_runtime_error(err);
            set_error(err.empty() ? "failed to switch model" : err.c_str(), code);
            return code;
        }
        return ALF_OK;
    } catch (const std::invalid_argument & ex) {
        set_error(ex.what(), ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    } catch (const std::exception & ex) {
        const std::string msg = ex.what();
        const alf_status_t code = classify_runtime_error(msg);
        set_error(msg.c_str(), code);
        return code;
    }
}

alf_status_t alf_server_unload(alf_server_t * server, uint32_t graceful_timeout_ms) {
    if (!server) {
        set_error("server must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    server->impl.unload(graceful_timeout_ms);
    return ALF_OK;
}

alf_status_t alf_server_ensure_loaded(alf_server_t * server, uint32_t timeout_ms) {
    if (!server) {
        set_error("server must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        if (!server->impl.ensure_loaded(timeout_ms)) {
            const std::string err = server->impl.last_error_text();
            const alf_status_t code = err.empty() ? ALF_ERR_MODEL_LOAD : classify_runtime_error(err);
            set_error(err.empty() ? "failed to load server model" : err.c_str(), code);
            return code;
        }
        return ALF_OK;
    } catch (const std::exception & ex) {
        const std::string msg = ex.what();
        const alf_status_t code = classify_runtime_error(msg);
        set_error(msg.c_str(), code);
        return code;
    }
}

void alf_server_touch_activity(alf_server_t * server) {
    if (server) server->impl.touch_activity();
}

alf_status_t alf_server_get_resource_usage(
    alf_server_t * server,
    alf_resource_usage_t * out_usage
) {
    if (!server || !out_usage) {
        set_error("server and out_usage must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    const auto u = server->impl.resource_usage();
    std::memset(out_usage, 0, sizeof(*out_usage));
    out_usage->struct_size = sizeof(alf_resource_usage_t);
    out_usage->state = static_cast<alf_server_state_t>(u.state);
    out_usage->rss_mb = u.rss_mb;
    out_usage->estimated_vram_mb = u.estimated_vram_mb;
    out_usage->vram_budget_mb = u.vram_budget_mb;
    out_usage->active_threads = u.active_threads;
    out_usage->vram_budget_is_advisory = u.vram_budget_is_advisory ? 1 : 0;
    out_usage->idle_elapsed_ms = u.idle_elapsed_ms;
    return ALF_OK;
}

alf_cancel_token_t * alf_cancel_token_create(void) {
    return new (std::nothrow) alf_cancel_token{};
}

void alf_cancel_token_cancel(alf_cancel_token_t * token) {
    if (token) token->cancelled.store(true, std::memory_order_release);
}

int alf_cancel_token_is_cancelled(const alf_cancel_token_t * token) {
    return (token && token->cancelled.load(std::memory_order_acquire)) ? 1 : 0;
}

void alf_cancel_token_free(alf_cancel_token_t * token) {
    delete token;
}

alf_status_t alf_catalog_get_json(char ** out_json, size_t * out_len) {
    if (!out_json) {
        set_error("out_json must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    *out_json = nullptr;
    if (out_len) *out_len = 0;
    try {
        const std::string json = assistlexflow::load_catalog_json();
        char * buf = static_cast<char *>(std::malloc(json.size() + 1));
        if (!buf) {
            set_error("out of memory", ALF_ERR_OOM);
            return ALF_ERR_OOM;
        }
        std::memcpy(buf, json.data(), json.size());
        buf[json.size()] = '\0';
        *out_json = buf;
        if (out_len) *out_len = json.size();
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_IO);
        return ALF_ERR_IO;
    }
}

alf_status_t alf_model_default_cache_root(char * out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0) {
        set_error("valid output buffer is required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const std::string dir = assistlexflow::default_cache_root().string();
        if (dir.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_buf, out_cap, dir);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_IO);
        return ALF_ERR_IO;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_model_default_cache_dir(char * out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0) {
        set_error("valid output buffer is required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const std::string dir = assistlexflow::default_model_cache_dir().string();
        if (dir.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_buf, out_cap, dir);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_IO);
        return ALF_ERR_IO;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_runtime_default_dir(const char * version, char * out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0) {
        set_error("valid output buffer is required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const std::string dir = assistlexflow::default_runtime_dir(version ? version : "").string();
        if (dir.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_buf, out_cap, dir);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_IO);
        return ALF_ERR_IO;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_runtime_ensure_server(
    const char * version,
    const char * cache_dir,
    alf_cancel_token_t * cancel_token,
    alf_download_progress_cb_t on_progress,
    void * user_data,
    char * out_path,
    size_t out_cap
) {
    if (!out_path || out_cap == 0) {
        set_error("valid output buffer is required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        assistlexflow::DownloadProgressFn prog;
        if (on_progress) {
            prog = [on_progress, user_data](std::uint64_t dl, std::uint64_t total) {
                return on_progress(dl, total, user_data) == 0;
            };
        }
        const auto res = assistlexflow::ensure_llama_server_runtime(
            version ? version : "",
            cache_dir ? std::filesystem::path(cache_dir) : std::filesystem::path{},
            cancel_token ? &cancel_token->cancelled : nullptr,
            prog
        );
        if (!res.ok()) {
            const alf_status_t code = map_mm_error(res.error);
            set_error(res.message.c_str(), code);
            return code;
        }
        const std::string p = res.path.string();
        if (p.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_path, out_cap, p);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_model_resolve_cached(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir,
    int verify,
    char * out_path,
    size_t out_cap
) {
    if (!name_or_family || !out_path || out_cap == 0) {
        set_error("name_or_family and valid output buffer are required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const auto res = assistlexflow::resolve_cached_model(
            kind ? kind : "",
            name_or_family,
            quant ? quant : "",
            cache_dir ? std::filesystem::path(cache_dir) : std::filesystem::path{},
            verify != 0
        );
        if (!res.ok()) {
            const alf_status_t code = map_mm_error(res.error);
            set_error(res.message.c_str(), code);
            return code;
        }
        const std::string p = res.path.string();
        if (p.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_path, out_cap, p);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_model_download(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir,
    alf_cancel_token_t * cancel_token,
    alf_download_progress_cb_t on_progress,
    void * user_data,
    char * out_path,
    size_t out_cap
) {
    if (!name_or_family || !out_path || out_cap == 0) {
        set_error("name_or_family and valid output buffer are required", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        assistlexflow::DownloadProgressFn prog;
        if (on_progress) {
            prog = [on_progress, user_data](std::uint64_t dl, std::uint64_t total) {
                return on_progress(dl, total, user_data) == 0;
            };
        }
        const auto res = assistlexflow::download_model(
            kind ? kind : "",
            name_or_family,
            quant ? quant : "",
            cache_dir ? std::filesystem::path(cache_dir) : std::filesystem::path{},
            cancel_token ? &cancel_token->cancelled : nullptr,
            prog
        );
        if (!res.ok()) {
            const alf_status_t code = map_mm_error(res.error);
            set_error(res.message.c_str(), code);
            return code;
        }
        const std::string p = res.path.string();
        if (p.size() + 1 > out_cap) {
            set_error("output buffer too small", ALF_ERR_INVALID_ARG);
            return ALF_ERR_INVALID_ARG;
        }
        copy_cstr(out_path, out_cap, p);
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_model_delete(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir
) {
    if (!name_or_family) {
        set_error("name_or_family must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        const auto res = assistlexflow::delete_cached_model(
            kind ? kind : "",
            name_or_family,
            quant ? quant : "",
            cache_dir ? std::filesystem::path(cache_dir) : std::filesystem::path{}
        );
        if (!res.ok()) {
            const alf_status_t code = map_mm_error(res.error);
            set_error(res.message.c_str(), code);
            return code;
        }
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

alf_status_t alf_model_verify_sha256(
    const char * file_path,
    const char * expected_sha256_hex
) {
    if (!file_path || !expected_sha256_hex) {
        set_error("file_path and expected_sha256_hex must not be null", ALF_ERR_INVALID_ARG);
        return ALF_ERR_INVALID_ARG;
    }
    try {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file_path, ec) || ec) {
            set_error("file not found", ALF_ERR_NOT_FOUND);
            return ALF_ERR_NOT_FOUND;
        }
        if (!assistlexflow::verify_file_sha256(file_path, expected_sha256_hex)) {
            set_error("SHA-256 verification failed", ALF_ERR_CHECKSUM);
            return ALF_ERR_CHECKSUM;
        }
        return ALF_OK;
    } catch (const std::exception & ex) {
        set_error(ex.what(), ALF_ERR_IO);
        return ALF_ERR_IO;
    } catch (...) {
        set_error("unknown error", ALF_ERR_RUNTIME);
        return ALF_ERR_RUNTIME;
    }
}

}  // extern "C"
