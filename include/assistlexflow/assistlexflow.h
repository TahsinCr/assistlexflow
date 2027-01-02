#ifndef ASSISTLEXFLOW_H
#define ASSISTLEXFLOW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#  if defined(ALF_BUILD_SHARED)
#    define ALF_API __declspec(dllexport)
#  elif defined(ALF_USE_SHARED)
#    define ALF_API __declspec(dllimport)
#  else
#    define ALF_API
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define ALF_API __attribute__((visibility("default")))
#else
#  define ALF_API
#endif

#define ALF_VERSION_STRING "1.1.1"
#define ALF_ABI_VERSION_MAJOR 2
#define ALF_ABI_VERSION_MINOR 0
#define ALF_ABI_VERSION_PATCH 0
#define ALF_ABI_VERSION \
    (((uint32_t)ALF_ABI_VERSION_MAJOR << 16) | \
     ((uint32_t)ALF_ABI_VERSION_MINOR << 8)  | \
     ((uint32_t)ALF_ABI_VERSION_PATCH))

/* Check alf_abi_version() for exact equality before using records.
 * Handles are owned by the caller. Free once with the matching free function
 * after calls finish. Serialize lifecycle operations. Cancellation and queries
 * of a live cancel token may run concurrently. Relay attachment is non-owning.
 * Inputs (including compact_tools_count pointers) are borrowed during calls.
 * JSON results belong to the caller (alf_string_free). Version and status
 * strings are static. Last error text is borrowed until this thread's next error.
 *
 * Initialize configs with their default functions. These by-value layouts,
 * including the embedded relay optimization config, require exact sizes.
 * Set hardware and resource output struct_size to caller capacity (at least
 * sizeof the current record). Only the known prefix is written. Stats have
 * fixed size. Any change to fixed layouts or array stride requires a new ABI.
 */
typedef struct alf_optimizer alf_optimizer_t;
typedef struct alf_relay alf_relay_t;
typedef struct alf_server alf_server_t;
typedef struct alf_cancel_token alf_cancel_token_t;

typedef enum alf_status_t {
    ALF_OK = 0,
    ALF_ERR_INVALID_ARG = 1,
    ALF_ERR_IO = 2,
    ALF_ERR_JSON = 3,
    ALF_ERR_RUNTIME = 4,
    ALF_ERR_OOM = 5,
    ALF_ERR_MODEL_LOAD = 6,
    ALF_ERR_CONTEXT_OVERFLOW = 7,
    ALF_ERR_CANCELLED = 8,
    ALF_ERR_TIMEOUT = 9,
    ALF_ERR_NOT_FOUND = 10,
    ALF_ERR_NETWORK = 11,
    ALF_ERR_CHECKSUM = 12,
    ALF_ERR_UNSUPPORTED = 13
} alf_status_t;

typedef enum alf_device_type_t {
    ALF_DEVICE_CPU = 0,
    ALF_DEVICE_IGPU = 1,
    ALF_DEVICE_GPU = 2
} alf_device_type_t;

typedef enum alf_backend_mode_t {
    ALF_BACKEND_AUTO = 0,
    ALF_BACKEND_CPU = 1,
    ALF_BACKEND_GPU = 2,
    ALF_BACKEND_VULKAN = 3,
    ALF_BACKEND_METAL = 4,
    ALF_BACKEND_CUDA = 5
} alf_backend_mode_t;

typedef enum alf_server_state_t {
    ALF_SERVER_STOPPED = 0,
    ALF_SERVER_LOADING = 1,
    ALF_SERVER_WARM = 2,
    ALF_SERVER_IDLE_UNLOADED = 3,
    ALF_SERVER_FAILED = 4
} alf_server_state_t;

/* Reject incompatible short-enum compiler modes even in C99. */
typedef char alf_check_enum_widths[
    sizeof(alf_status_t) == 4 && sizeof(alf_device_type_t) == 4 &&
    sizeof(alf_backend_mode_t) == 4 && sizeof(alf_server_state_t) == 4 ? 1 : -1];

typedef struct alf_hardware_profile_t {
    uint32_t struct_size;
    alf_device_type_t best_device;
    uint32_t vram_total_mb;
    uint32_t vram_free_mb;
    uint32_t ram_total_mb;
    uint32_t ram_available_mb;
    uint32_t cpu_cores;
    int cuda_available;
    int vulkan_available;
    int metal_available;
    char best_backend[32];
    char gpu_name[128];
} alf_hardware_profile_t;

typedef struct alf_optimization_config_t {
    uint32_t struct_size;
    const char * const * compact_tools;
    size_t compact_tools_count;
    int compact_all_tool_json;
    int compact_tool_arguments;
    int compact_tool_schemas;
    int sort_tools_canonically;
    int deduplicate_tool_outputs;
    size_t dedup_min_bytes;
    int ensure_cache_prompt;
    int32_t default_slot_id; /* < 0 => unset */
    int prune_redundant_schema_fields;
    int prune_old_tool_outputs;
    size_t keep_recent_tool_turns;
    size_t prune_min_bytes;
    size_t prune_preview_bytes;
    int normalize_text_whitespace;
    int32_t default_reasoning; /* < 0 => unset, 0 => off, 1 => on */
    int32_t sampling_profile; /* 0 => unset, 1 => tool_strict, 2 => balanced, 3 => voice_fast */
} alf_optimization_config_t;

typedef struct alf_optimization_stats_t {
    uint64_t bytes_in;
    uint64_t bytes_out;
    uint64_t tool_outputs_compacted;
    uint64_t tool_arguments_compacted;
    uint64_t tool_outputs_deduplicated;
    uint64_t schemas_compacted;
    uint64_t tools_sorted;
    uint64_t duration_us;
    uint64_t schema_fields_pruned;
    uint64_t tool_outputs_pruned;
    uint64_t whitespace_normalized;
} alf_optimization_stats_t;

typedef struct alf_relay_config_t {
    uint32_t struct_size;
    const char * upstream;
    uint16_t port;
    uint32_t max_connections;
    size_t max_body_bytes;
    uint32_t timeout_ms;
    int emit_stats_headers;
    alf_optimization_config_t optimization;
    int enable_repetition_guard;
} alf_relay_config_t;

typedef struct alf_relay_stats_t {
    uint64_t requests_total;
    uint64_t requests_active;
    uint64_t requests_rejected_capacity;
    uint64_t requests_rejected_size;
    uint64_t upstream_errors;
    uint64_t bytes_in_total;
    uint64_t bytes_out_total;
    uint64_t bytes_saved_total;
    uint64_t tool_outputs_compacted_total;
    uint64_t tool_outputs_deduplicated_total;
    uint64_t optimization_us_total;
    uint64_t streams_aborted_repetition;
} alf_relay_stats_t;

typedef struct alf_server_config_t {
    uint32_t struct_size;
    const char * model;
    const char * server; /* NULL => auto-resolve llama-server */
    const char * alias;  /* NULL => "local" */
    const char * device; /* NULL => unset / auto if auto_scale */
    uint16_t port;       /* 0 => ephemeral loopback port */
    uint32_t context;    /* default >= 65536 */
    uint32_t parallel;
    uint32_t threads;    /* 0 => unset / auto */
    int32_t reasoning;   /* 0 => auto, 1 => on, 2 => off */
    int auto_scale;
    const char * n_gpu_layers; /* NULL => default */
    const char * cache_type_k; /* NULL => default */
    const char * cache_type_v; /* NULL => default */
    const char * fit;          /* NULL => default */
    const char * flash_attn;   /* NULL => default */
    const char * spec_type;    /* NULL => disabled */
    const char * draft_model;  /* NULL => none */
    uint32_t draft_n_max;      /* 0 => default */
    uint32_t batch_size;       /* 0 => default */
    uint32_t ubatch_size;      /* 0 => default */
    int kv_unified;
    int no_mmap;
    int mlock;
    int no_kv_offload;
    int32_t oom_score_adj;     /* < -1000 => disabled; default 900 */
    uint32_t max_vram_mb;      /* 0 => auto; advisory/best-effort VRAM budget */
    uint32_t max_threads;      /* 0 => auto; upper bound on CPU threads */
    int32_t device_index;      /* < 0 => auto */
    int32_t backend;           /* alf_backend_mode_t (0 => AUTO) */
    uint32_t idle_timeout_ms;  /* 0 => disabled; keep-warm / auto-unload timeout */
    int auto_provision_server; /* 0 => disabled; non-zero => auto-download llama-server if missing */
} alf_server_config_t;

typedef struct alf_resource_usage_t {
    uint32_t struct_size;
    alf_server_state_t state;
    uint32_t rss_mb;
    uint32_t estimated_vram_mb;
    uint32_t vram_budget_mb;
    uint32_t active_threads;
    int vram_budget_is_advisory; /* always 1: hard VRAM cap is not driver-enforced */
    uint64_t idle_elapsed_ms;
} alf_resource_usage_t;

/* Called serially, possibly on worker threads, only during the operation.
 * Return zero to continue or nonzero to cancel. Do not unwind across C. */
typedef int (*alf_download_progress_cb_t)(
    uint64_t downloaded_bytes,
    uint64_t total_bytes,
    void * user_data
);

ALF_API const char * alf_version(void);
ALF_API uint32_t alf_abi_version(void);
ALF_API const char * alf_status_string(alf_status_t status);
ALF_API const char * alf_last_error(void);
ALF_API alf_status_t alf_last_error_code(void);

ALF_API alf_status_t alf_get_hardware_profile(alf_hardware_profile_t * out_profile);

ALF_API alf_optimization_config_t alf_optimization_config_default(void);
ALF_API alf_relay_config_t alf_relay_config_default(void);
ALF_API alf_server_config_t alf_server_config_default(void);

ALF_API alf_status_t alf_optimizer_create(
    const alf_optimization_config_t * config,
    alf_optimizer_t ** out_optimizer
);
ALF_API void alf_optimizer_free(alf_optimizer_t * optimizer);
ALF_API alf_status_t alf_optimizer_optimize_request(
    const alf_optimizer_t * optimizer,
    const char * input_json,
    size_t input_len,
    int32_t slot_override,
    char ** out_json,
    size_t * out_len,
    alf_optimization_stats_t * out_stats
);
ALF_API alf_status_t alf_optimizer_optimize_request_ex(
    const alf_optimizer_t * optimizer,
    const char * input_json,
    size_t input_len,
    int32_t slot_override,
    int32_t reasoning_override, /* < 0 => unset, 0 => off, 1 => on */
    int32_t profile_override,   /* <= 0 => unset, 1 => tool_strict, 2 => balanced, 3 => voice_fast */
    char ** out_json,
    size_t * out_len,
    alf_optimization_stats_t * out_stats
);
ALF_API void alf_string_free(char * ptr);

ALF_API alf_status_t alf_relay_create(const alf_relay_config_t * config, alf_relay_t ** out_relay);
ALF_API alf_status_t alf_relay_start(alf_relay_t * relay);
ALF_API void alf_relay_stop(alf_relay_t * relay);
ALF_API void alf_relay_free(alf_relay_t * relay);
ALF_API uint16_t alf_relay_port(const alf_relay_t * relay);
ALF_API alf_status_t alf_relay_get_stats(const alf_relay_t * relay, alf_relay_stats_t * out_stats);
/* Optionally attach a managed server so every relay request resets its idle timer. */
ALF_API void alf_relay_attach_server(alf_relay_t * relay, alf_server_t * server);

ALF_API alf_status_t alf_server_create(const alf_server_config_t * config, alf_server_t ** out_server);
ALF_API alf_status_t alf_server_start(alf_server_t * server, const char * log_file);
ALF_API int alf_server_wait_ready(alf_server_t * server, uint32_t timeout_ms);
ALF_API void alf_server_stop(alf_server_t * server, uint32_t graceful_timeout_ms);
ALF_API void alf_server_free(alf_server_t * server);
ALF_API int alf_server_is_running(alf_server_t * server);
ALF_API uint16_t alf_server_port(const alf_server_t * server);
ALF_API alf_status_t alf_server_base_url(const alf_server_t * server, char * out_buf, size_t out_cap);
ALF_API alf_status_t alf_server_active_backend(const alf_server_t * server, char * out_buf, size_t out_cap);

ALF_API alf_server_state_t alf_server_state(alf_server_t * server);
ALF_API alf_status_t alf_server_switch_model(
    alf_server_t * server,
    const alf_server_config_t * new_config,
    uint32_t timeout_ms
);
ALF_API alf_status_t alf_server_unload(alf_server_t * server, uint32_t graceful_timeout_ms);
ALF_API alf_status_t alf_server_ensure_loaded(alf_server_t * server, uint32_t timeout_ms);
ALF_API void alf_server_touch_activity(alf_server_t * server);
ALF_API alf_status_t alf_server_get_resource_usage(
    alf_server_t * server,
    alf_resource_usage_t * out_usage
);

ALF_API alf_cancel_token_t * alf_cancel_token_create(void);
ALF_API void alf_cancel_token_cancel(alf_cancel_token_t * token);
ALF_API int alf_cancel_token_is_cancelled(const alf_cancel_token_t * token);
ALF_API void alf_cancel_token_free(alf_cancel_token_t * token);

ALF_API alf_status_t alf_catalog_get_json(char ** out_json, size_t * out_len);
ALF_API alf_status_t alf_model_default_cache_root(char * out_buf, size_t out_cap);
ALF_API alf_status_t alf_model_default_cache_dir(char * out_buf, size_t out_cap);
ALF_API alf_status_t alf_runtime_default_dir(const char * version, char * out_buf, size_t out_cap);
ALF_API alf_status_t alf_runtime_ensure_server(
    const char * version,   /* NULL => library default version */
    const char * cache_dir, /* NULL => default cache root */
    alf_cancel_token_t * cancel_token,
    alf_download_progress_cb_t on_progress,
    void * user_data,
    char * out_path,
    size_t out_cap
);
ALF_API alf_status_t alf_model_resolve_cached(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir, /* NULL => default cache dir */
    int verify,             /* 0 => fast sidecar check, non-zero => force full SHA-256 */
    char * out_path,
    size_t out_cap
);
ALF_API alf_status_t alf_model_download(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir, /* NULL => default cache dir */
    alf_cancel_token_t * cancel_token,
    alf_download_progress_cb_t on_progress,
    void * user_data,
    char * out_path,
    size_t out_cap
);
ALF_API alf_status_t alf_model_delete(
    const char * kind,
    const char * name_or_family,
    const char * quant,
    const char * cache_dir /* NULL => default cache dir */
);
ALF_API alf_status_t alf_model_verify_sha256(
    const char * file_path,
    const char * expected_sha256_hex
);

#ifdef __cplusplus
}
#endif

#endif
