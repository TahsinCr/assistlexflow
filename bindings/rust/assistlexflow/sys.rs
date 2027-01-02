#![allow(non_camel_case_types, non_snake_case, non_upper_case_globals)]

use std::os::raw::{c_char, c_int, c_void};

pub const ALF_ABI_VERSION_MAJOR: u32 = 2;
pub const ALF_ABI_VERSION_MINOR: u32 = 0;
pub const ALF_ABI_VERSION_PATCH: u32 = 0;
pub const ALF_ABI_VERSION: u32 =
    (ALF_ABI_VERSION_MAJOR << 16) | (ALF_ABI_VERSION_MINOR << 8) | ALF_ABI_VERSION_PATCH;

#[repr(C)]
pub struct alf_optimizer_t {
    _private: [u8; 0],
}
#[repr(C)]
pub struct alf_relay_t {
    _private: [u8; 0],
}
#[repr(C)]
pub struct alf_server_t {
    _private: [u8; 0],
}
#[repr(C)]
pub struct alf_cancel_token_t {
    _private: [u8; 0],
}

pub type alf_status_t = c_int;
pub const ALF_OK: alf_status_t = 0;
pub const ALF_ERR_INVALID_ARG: alf_status_t = 1;
pub const ALF_ERR_IO: alf_status_t = 2;
pub const ALF_ERR_JSON: alf_status_t = 3;
pub const ALF_ERR_RUNTIME: alf_status_t = 4;
pub const ALF_ERR_OOM: alf_status_t = 5;
pub const ALF_ERR_MODEL_LOAD: alf_status_t = 6;
pub const ALF_ERR_CONTEXT_OVERFLOW: alf_status_t = 7;
pub const ALF_ERR_CANCELLED: alf_status_t = 8;
pub const ALF_ERR_TIMEOUT: alf_status_t = 9;
pub const ALF_ERR_NOT_FOUND: alf_status_t = 10;
pub const ALF_ERR_NETWORK: alf_status_t = 11;
pub const ALF_ERR_CHECKSUM: alf_status_t = 12;
pub const ALF_ERR_UNSUPPORTED: alf_status_t = 13;

pub type alf_device_type_t = c_int;
pub const ALF_DEVICE_CPU: alf_device_type_t = 0;
pub const ALF_DEVICE_IGPU: alf_device_type_t = 1;
pub const ALF_DEVICE_GPU: alf_device_type_t = 2;

pub type alf_backend_mode_t = c_int;
pub const ALF_BACKEND_AUTO: alf_backend_mode_t = 0;
pub const ALF_BACKEND_CPU: alf_backend_mode_t = 1;
pub const ALF_BACKEND_GPU: alf_backend_mode_t = 2;
pub const ALF_BACKEND_VULKAN: alf_backend_mode_t = 3;
pub const ALF_BACKEND_METAL: alf_backend_mode_t = 4;
pub const ALF_BACKEND_CUDA: alf_backend_mode_t = 5;

pub type alf_server_state_t = c_int;
pub const ALF_SERVER_STOPPED: alf_server_state_t = 0;
pub const ALF_SERVER_LOADING: alf_server_state_t = 1;
pub const ALF_SERVER_WARM: alf_server_state_t = 2;
pub const ALF_SERVER_IDLE_UNLOADED: alf_server_state_t = 3;
pub const ALF_SERVER_FAILED: alf_server_state_t = 4;

#[repr(C)]
#[derive(Debug, Clone)]
pub struct alf_hardware_profile_t {
    pub struct_size: u32,
    pub best_device: alf_device_type_t,
    pub vram_total_mb: u32,
    pub vram_free_mb: u32,
    pub ram_total_mb: u32,
    pub ram_available_mb: u32,
    pub cpu_cores: u32,
    pub cuda_available: c_int,
    pub vulkan_available: c_int,
    pub metal_available: c_int,
    pub best_backend: [c_char; 32],
    pub gpu_name: [c_char; 128],
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct alf_optimization_config_t {
    pub struct_size: u32,
    pub compact_tools: *const *const c_char,
    pub compact_tools_count: usize,
    pub compact_all_tool_json: c_int,
    pub compact_tool_arguments: c_int,
    pub compact_tool_schemas: c_int,
    pub sort_tools_canonically: c_int,
    pub deduplicate_tool_outputs: c_int,
    pub dedup_min_bytes: usize,
    pub ensure_cache_prompt: c_int,
    pub default_slot_id: i32,
    pub prune_redundant_schema_fields: c_int,
    pub prune_old_tool_outputs: c_int,
    pub keep_recent_tool_turns: usize,
    pub prune_min_bytes: usize,
    pub prune_preview_bytes: usize,
    pub normalize_text_whitespace: c_int,
    pub default_reasoning: i32,
    pub sampling_profile: i32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct alf_optimization_stats_t {
    pub bytes_in: u64,
    pub bytes_out: u64,
    pub tool_outputs_compacted: u64,
    pub tool_arguments_compacted: u64,
    pub tool_outputs_deduplicated: u64,
    pub schemas_compacted: u64,
    pub tools_sorted: u64,
    pub duration_us: u64,
    pub schema_fields_pruned: u64,
    pub tool_outputs_pruned: u64,
    pub whitespace_normalized: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct alf_relay_config_t {
    pub struct_size: u32,
    pub upstream: *const c_char,
    pub port: u16,
    pub max_connections: u32,
    pub max_body_bytes: usize,
    pub timeout_ms: u32,
    pub emit_stats_headers: c_int,
    pub optimization: alf_optimization_config_t,
    pub enable_repetition_guard: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct alf_relay_stats_t {
    pub requests_total: u64,
    pub requests_active: u64,
    pub requests_rejected_capacity: u64,
    pub requests_rejected_size: u64,
    pub upstream_errors: u64,
    pub bytes_in_total: u64,
    pub bytes_out_total: u64,
    pub bytes_saved_total: u64,
    pub tool_outputs_compacted_total: u64,
    pub tool_outputs_deduplicated_total: u64,
    pub optimization_us_total: u64,
    pub streams_aborted_repetition: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy)]
pub struct alf_server_config_t {
    pub struct_size: u32,
    pub model: *const c_char,
    pub server: *const c_char,
    pub alias: *const c_char,
    pub device: *const c_char,
    pub port: u16,
    pub context: u32,
    pub parallel: u32,
    pub threads: u32,
    pub reasoning: i32,
    pub auto_scale: c_int,
    pub n_gpu_layers: *const c_char,
    pub cache_type_k: *const c_char,
    pub cache_type_v: *const c_char,
    pub fit: *const c_char,
    pub flash_attn: *const c_char,
    pub spec_type: *const c_char,
    pub draft_model: *const c_char,
    pub draft_n_max: u32,
    pub batch_size: u32,
    pub ubatch_size: u32,
    pub kv_unified: c_int,
    pub no_mmap: c_int,
    pub mlock: c_int,
    pub no_kv_offload: c_int,
    pub oom_score_adj: i32,
    pub max_vram_mb: u32,
    pub max_threads: u32,
    pub device_index: i32,
    pub backend: i32,
    pub idle_timeout_ms: u32,
    pub auto_provision_server: c_int,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default)]
pub struct alf_resource_usage_t {
    pub struct_size: u32,
    pub state: alf_server_state_t,
    pub rss_mb: u32,
    pub estimated_vram_mb: u32,
    pub vram_budget_mb: u32,
    pub active_threads: u32,
    pub vram_budget_is_advisory: c_int,
    pub idle_elapsed_ms: u64,
}

pub type alf_download_progress_cb_t =
    Option<extern "C" fn(downloaded_bytes: u64, total_bytes: u64, user_data: *mut c_void) -> c_int>;

extern "C" {
    pub fn alf_version() -> *const c_char;
    pub fn alf_abi_version() -> u32;
    pub fn alf_status_string(status: alf_status_t) -> *const c_char;
    pub fn alf_last_error() -> *const c_char;
    pub fn alf_last_error_code() -> alf_status_t;

    pub fn alf_get_hardware_profile(out_profile: *mut alf_hardware_profile_t) -> alf_status_t;

    pub fn alf_optimization_config_default() -> alf_optimization_config_t;
    pub fn alf_relay_config_default() -> alf_relay_config_t;
    pub fn alf_server_config_default() -> alf_server_config_t;

    pub fn alf_optimizer_create(
        config: *const alf_optimization_config_t,
        out_optimizer: *mut *mut alf_optimizer_t,
    ) -> alf_status_t;
    pub fn alf_optimizer_free(optimizer: *mut alf_optimizer_t);
    pub fn alf_optimizer_optimize_request(
        optimizer: *const alf_optimizer_t,
        input_json: *const c_char,
        input_len: usize,
        slot_override: i32,
        out_json: *mut *mut c_char,
        out_len: *mut usize,
        out_stats: *mut alf_optimization_stats_t,
    ) -> alf_status_t;
    pub fn alf_optimizer_optimize_request_ex(
        optimizer: *const alf_optimizer_t,
        input_json: *const c_char,
        input_len: usize,
        slot_override: i32,
        reasoning_override: i32,
        profile_override: i32,
        out_json: *mut *mut c_char,
        out_len: *mut usize,
        out_stats: *mut alf_optimization_stats_t,
    ) -> alf_status_t;
    pub fn alf_string_free(ptr: *mut c_char);

    pub fn alf_relay_create(
        config: *const alf_relay_config_t,
        out_relay: *mut *mut alf_relay_t,
    ) -> alf_status_t;
    pub fn alf_relay_start(relay: *mut alf_relay_t) -> alf_status_t;
    pub fn alf_relay_stop(relay: *mut alf_relay_t);
    pub fn alf_relay_free(relay: *mut alf_relay_t);
    pub fn alf_relay_port(relay: *const alf_relay_t) -> u16;
    pub fn alf_relay_get_stats(
        relay: *const alf_relay_t,
        out_stats: *mut alf_relay_stats_t,
    ) -> alf_status_t;
    pub fn alf_relay_attach_server(relay: *mut alf_relay_t, server: *mut alf_server_t);

    pub fn alf_server_create(
        config: *const alf_server_config_t,
        out_server: *mut *mut alf_server_t,
    ) -> alf_status_t;
    pub fn alf_server_start(server: *mut alf_server_t, log_file: *const c_char) -> alf_status_t;
    pub fn alf_server_wait_ready(server: *mut alf_server_t, timeout_ms: u32) -> c_int;
    pub fn alf_server_stop(server: *mut alf_server_t, graceful_timeout_ms: u32);
    pub fn alf_server_free(server: *mut alf_server_t);
    pub fn alf_server_is_running(server: *mut alf_server_t) -> c_int;
    pub fn alf_server_port(server: *const alf_server_t) -> u16;
    pub fn alf_server_base_url(
        server: *const alf_server_t,
        out_buf: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;
    pub fn alf_server_active_backend(
        server: *const alf_server_t,
        out_buf: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;

    pub fn alf_server_state(server: *mut alf_server_t) -> alf_server_state_t;
    pub fn alf_server_switch_model(
        server: *mut alf_server_t,
        new_config: *const alf_server_config_t,
        timeout_ms: u32,
    ) -> alf_status_t;
    pub fn alf_server_unload(server: *mut alf_server_t, graceful_timeout_ms: u32) -> alf_status_t;
    pub fn alf_server_ensure_loaded(server: *mut alf_server_t, timeout_ms: u32) -> alf_status_t;
    pub fn alf_server_touch_activity(server: *mut alf_server_t);
    pub fn alf_server_get_resource_usage(
        server: *mut alf_server_t,
        out_usage: *mut alf_resource_usage_t,
    ) -> alf_status_t;

    pub fn alf_cancel_token_create() -> *mut alf_cancel_token_t;
    pub fn alf_cancel_token_cancel(token: *mut alf_cancel_token_t);
    pub fn alf_cancel_token_is_cancelled(token: *const alf_cancel_token_t) -> c_int;
    pub fn alf_cancel_token_free(token: *mut alf_cancel_token_t);

    pub fn alf_catalog_get_json(out_json: *mut *mut c_char, out_len: *mut usize) -> alf_status_t;
    pub fn alf_model_default_cache_root(out_buf: *mut c_char, out_cap: usize) -> alf_status_t;
    pub fn alf_model_default_cache_dir(out_buf: *mut c_char, out_cap: usize) -> alf_status_t;
    pub fn alf_runtime_default_dir(
        version: *const c_char,
        out_buf: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;
    pub fn alf_runtime_ensure_server(
        version: *const c_char,
        cache_dir: *const c_char,
        cancel_token: *mut alf_cancel_token_t,
        on_progress: alf_download_progress_cb_t,
        user_data: *mut c_void,
        out_path: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;
    pub fn alf_model_resolve_cached(
        kind: *const c_char,
        name_or_family: *const c_char,
        quant: *const c_char,
        cache_dir: *const c_char,
        verify: c_int,
        out_path: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;
    pub fn alf_model_download(
        kind: *const c_char,
        name_or_family: *const c_char,
        quant: *const c_char,
        cache_dir: *const c_char,
        cancel_token: *mut alf_cancel_token_t,
        on_progress: alf_download_progress_cb_t,
        user_data: *mut c_void,
        out_path: *mut c_char,
        out_cap: usize,
    ) -> alf_status_t;
    pub fn alf_model_delete(
        kind: *const c_char,
        name_or_family: *const c_char,
        quant: *const c_char,
        cache_dir: *const c_char,
    ) -> alf_status_t;
    pub fn alf_model_verify_sha256(
        file_path: *const c_char,
        expected_sha256_hex: *const c_char,
    ) -> alf_status_t;
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::mem::size_of;

    #[test]
    fn abi_struct_sizes_match_c_defaults() {
        unsafe {
            assert_eq!(alf_abi_version(), ALF_ABI_VERSION);
            assert_eq!(
                alf_optimization_config_default().struct_size as usize,
                size_of::<alf_optimization_config_t>()
            );
            assert_eq!(
                alf_relay_config_default().struct_size as usize,
                size_of::<alf_relay_config_t>()
            );
            assert_eq!(
                alf_server_config_default().struct_size as usize,
                size_of::<alf_server_config_t>()
            );
        }
    }
}
