#define NAPI_VERSION 8
#include <node_api.h>

#include "assistlexflow/assistlexflow.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void throw_alf_error(napi_env env, alf_status_t st) {
    const char * msg = alf_last_error();
    if (!msg || !msg[0]) msg = alf_status_string(st);
    char code_buf[16];
    snprintf(code_buf, sizeof(code_buf), "ALF_%d", (int)st);
    napi_throw_error(env, code_buf, msg ? msg : "AssistLexFlow error");
}

static bool check_alf(napi_env env, alf_status_t st) {
    if (st == ALF_OK) return true;
    throw_alf_error(env, st);
    return false;
}

static char * dup_js_str(napi_env env, napi_value val, size_t * out_len) {
    napi_valuetype vt = napi_undefined;
    if (napi_typeof(env, val, &vt) != napi_ok || vt != napi_string) return NULL;
    size_t len = 0;
    napi_get_value_string_utf8(env, val, NULL, 0, &len);
    char * out = (char *)malloc(len + 1);
    if (out) {
        napi_get_value_string_utf8(env, val, out, len + 1, &len);
        if (out_len) *out_len = len;
    }
    return out;
}

static void set_prop_bool(napi_env env, napi_value obj, const char * k, bool v) {
    napi_value val = NULL;
    napi_get_boolean(env, v, &val);
    napi_set_named_property(env, obj, k, val);
}

static void set_prop_u32(napi_env env, napi_value obj, const char * k, uint32_t v) {
    napi_value val = NULL;
    napi_create_uint32(env, v, &val);
    napi_set_named_property(env, obj, k, val);
}

static void set_prop_u64(napi_env env, napi_value obj, const char * k, uint64_t v) {
    napi_value val = NULL;
    napi_create_double(env, (double)v, &val);
    napi_set_named_property(env, obj, k, val);
}

static void set_prop_str(napi_env env, napi_value obj, const char * k, const char * v) {
    napi_value val = NULL;
    napi_create_string_utf8(env, v ? v : "", NAPI_AUTO_LENGTH, &val);
    napi_set_named_property(env, obj, k, val);
}

static bool get_opt_prop(napi_env env, napi_value obj, const char * k, napi_value * out) {
    bool has = false;
    if (napi_has_named_property(env, obj, k, &has) != napi_ok || !has) return false;
    if (napi_get_named_property(env, obj, k, out) != napi_ok) return false;
    napi_valuetype vt = napi_undefined;
    napi_typeof(env, *out, &vt);
    return vt != napi_undefined && vt != napi_null;
}

static bool opt_bool(napi_env env, napi_value obj, const char * k, bool def) {
    napi_value v = NULL;
    bool out = def;
    if (get_opt_prop(env, obj, k, &v)) napi_get_value_bool(env, v, &out);
    return out;
}

static int32_t opt_i32(napi_env env, napi_value obj, const char * k, int32_t def) {
    napi_value v = NULL;
    int32_t out = def;
    if (get_opt_prop(env, obj, k, &v)) napi_get_value_int32(env, v, &out);
    return out;
}

static uint32_t opt_u32(napi_env env, napi_value obj, const char * k, uint32_t def) {
    napi_value v = NULL;
    uint32_t out = def;
    if (get_opt_prop(env, obj, k, &v)) napi_get_value_uint32(env, v, &out);
    return out;
}

static char * opt_str_alloc(napi_env env, napi_value obj, const char * k) {
    napi_value v = NULL;
    if (!get_opt_prop(env, obj, k, &v)) return NULL;
    return dup_js_str(env, v, NULL);
}

typedef struct opt_cfg_storage {
    char ** tools;
    size_t tools_count;
} opt_cfg_storage_t;

static void free_opt_cfg_storage(opt_cfg_storage_t * st) {
    if (!st || !st->tools) return;
    for (size_t i = 0; i < st->tools_count; ++i) {
        free(st->tools[i]);
    }
    free(st->tools);
    st->tools = NULL;
    st->tools_count = 0;
}

static void parse_opt_cfg(
    napi_env env,
    napi_value obj,
    alf_optimization_config_t * cfg,
    opt_cfg_storage_t * storage
) {
    *cfg = alf_optimization_config_default();
    storage->tools = NULL;
    storage->tools_count = 0;
    if (!obj) return;
    napi_valuetype vt = napi_undefined;
    if (napi_typeof(env, obj, &vt) != napi_ok || vt != napi_object) return;

    napi_value arr = NULL;
    bool is_arr = false;
    if (get_opt_prop(env, obj, "compactTools", &arr) &&
        napi_is_array(env, arr, &is_arr) == napi_ok && is_arr) {
        uint32_t n = 0;
        napi_get_array_length(env, arr, &n);
        if (n > 0) {
            storage->tools = (char **)calloc(n, sizeof(char *));
            if (storage->tools) {
                size_t valid = 0;
                for (uint32_t i = 0; i < n; ++i) {
                    napi_value item = NULL;
                    if (napi_get_element(env, arr, i, &item) == napi_ok) {
                        char * s = dup_js_str(env, item, NULL);
                        if (s) storage->tools[valid++] = s;
                    }
                }
                storage->tools_count = valid;
                cfg->compact_tools = (const char * const *)storage->tools;
                cfg->compact_tools_count = valid;
            }
        }
    }

    cfg->compact_all_tool_json = opt_bool(env, obj, "compactAllToolJson", false) ? 1 : 0;
    cfg->compact_tool_arguments = opt_bool(env, obj, "compactToolArguments", false) ? 1 : 0;
    cfg->compact_tool_schemas = opt_bool(env, obj, "compactToolSchemas", false) ? 1 : 0;
    cfg->sort_tools_canonically = opt_bool(env, obj, "sortToolsCanonically", false) ? 1 : 0;
    cfg->deduplicate_tool_outputs = opt_bool(env, obj, "deduplicateToolOutputs", false) ? 1 : 0;
    cfg->dedup_min_bytes = (size_t)opt_u32(env, obj, "dedupMinBytes", 256);
    cfg->ensure_cache_prompt = opt_bool(env, obj, "ensureCachePrompt", false) ? 1 : 0;
    cfg->default_slot_id = opt_i32(env, obj, "defaultSlotId", -1);
    cfg->prune_redundant_schema_fields =
        opt_bool(env, obj, "pruneRedundantSchemaFields", false) ? 1 : 0;
    cfg->prune_old_tool_outputs = opt_bool(env, obj, "pruneOldToolOutputs", false) ? 1 : 0;
    cfg->keep_recent_tool_turns = (size_t)opt_u32(env, obj, "keepRecentToolTurns", 2);
    cfg->prune_min_bytes = (size_t)opt_u32(env, obj, "pruneMinBytes", 2048);
    cfg->prune_preview_bytes = (size_t)opt_u32(env, obj, "prunePreviewBytes", 256);
    cfg->normalize_text_whitespace = opt_bool(env, obj, "normalizeTextWhitespace", false) ? 1 : 0;
    cfg->default_reasoning = opt_i32(env, obj, "defaultReasoning", -1);
    cfg->sampling_profile = opt_i32(env, obj, "samplingProfile", 0);
}

static void finalize_optimizer(napi_env env, void * data, void * hint) {
    (void)env;
    (void)hint;
    if (data) alf_optimizer_free((alf_optimizer_t *)data);
}

static void finalize_relay(napi_env env, void * data, void * hint) {
    (void)env;
    (void)hint;
    if (data) {
        alf_relay_stop((alf_relay_t *)data);
        alf_relay_free((alf_relay_t *)data);
    }
}

static void finalize_server(napi_env env, void * data, void * hint) {
    (void)env;
    (void)hint;
    if (data) {
        alf_server_stop((alf_server_t *)data, 3000);
        alf_server_free((alf_server_t *)data);
    }
}

static const napi_type_tag optimizer_tag = {0x443192d17b9c45a1ULL, 0xb8b5d1a4204fdc41ULL};
static const napi_type_tag relay_tag = {0x443192d17b9c45a1ULL, 0xb8b5d1a4204fdc42ULL};
static const napi_type_tag server_tag = {0x443192d17b9c45a1ULL, 0xb8b5d1a4204fdc43ULL};

static napi_value wrap_handle(napi_env env, void * ptr, const napi_type_tag * tag, napi_finalize release) {
    napi_value obj = NULL;
    if (napi_create_object(env, &obj) != napi_ok ||
        napi_type_tag_object(env, obj, tag) != napi_ok ||
        napi_wrap(env, obj, ptr, release, NULL, NULL) != napi_ok) {
        release(env, ptr, NULL);
        napi_throw_error(env, NULL, "Failed to wrap native handle");
        return NULL;
    }
    return obj;
}

static void * unwrap_ptr(napi_env env, napi_value val, const napi_type_tag * tag, const char * label) {
    bool matches = false;
    void * ptr = NULL;
    if (napi_check_object_type_tag(env, val, tag, &matches) != napi_ok || !matches ||
        napi_unwrap(env, val, &ptr) != napi_ok || !ptr) {
        napi_throw_type_error(env, NULL, label);
        return NULL;
    }
    return ptr;
}

static napi_value js_version(napi_env env, napi_callback_info info) {
    (void)info;
    napi_value out = NULL;
    napi_create_string_utf8(env, alf_version(), NAPI_AUTO_LENGTH, &out);
    return out;
}

static napi_value js_abi_version(napi_env env, napi_callback_info info) {
    (void)info;
    napi_value out = NULL;
    napi_create_uint32(env, alf_abi_version(), &out);
    return out;
}

static napi_value js_hardware_profile(napi_env env, napi_callback_info info) {
    (void)info;
    alf_hardware_profile_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.struct_size = sizeof(hw);
    if (!check_alf(env, alf_get_hardware_profile(&hw))) return NULL;

    const char * dev = "cpu";
    if (hw.best_device == ALF_DEVICE_GPU) dev = "gpu";
    else if (hw.best_device == ALF_DEVICE_IGPU) dev = "igpu";

    napi_value out = NULL;
    napi_create_object(env, &out);
    set_prop_str(env, out, "bestDevice", dev);
    set_prop_u32(env, out, "vramTotalMb", hw.vram_total_mb);
    set_prop_u32(env, out, "vramFreeMb", hw.vram_free_mb);
    set_prop_u32(env, out, "ramTotalMb", hw.ram_total_mb);
    set_prop_u32(env, out, "ramAvailableMb", hw.ram_available_mb);
    set_prop_u32(env, out, "cpuCores", hw.cpu_cores);
    set_prop_bool(env, out, "cudaAvailable", hw.cuda_available != 0);
    set_prop_bool(env, out, "vulkanAvailable", hw.vulkan_available != 0);
    set_prop_bool(env, out, "metalAvailable", hw.metal_available != 0);
    set_prop_str(env, out, "bestBackend", hw.best_backend);
    set_prop_str(env, out, "gpuName", hw.gpu_name);
    return out;
}

static napi_value js_optimizer_create(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);

    alf_optimization_config_t cfg;
    opt_cfg_storage_t storage;
    parse_opt_cfg(env, argc >= 1 ? args[0] : NULL, &cfg, &storage);

    alf_optimizer_t * opt = NULL;
    const alf_status_t st = alf_optimizer_create(&cfg, &opt);
    free_opt_cfg_storage(&storage);
    if (!check_alf(env, st)) return NULL;

    return wrap_handle(env, opt, &optimizer_tag, finalize_optimizer);
}

static napi_value js_optimizer_optimize(napi_env env, napi_callback_info info) {
    size_t argc = 5;
    napi_value args[5] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    if (argc < 2) {
        napi_throw_type_error(env, NULL, "Expected (handle, requestJson, ...)");
        return NULL;
    }
    alf_optimizer_t * opt = (alf_optimizer_t *)unwrap_ptr(env, args[0], &optimizer_tag, "Invalid optimizer handle");
    if (!opt) return NULL;

    size_t in_len = 0;
    char * in_str = dup_js_str(env, args[1], &in_len);
    if (!in_str) {
        napi_throw_type_error(env, NULL, "requestJson must be a string");
        return NULL;
    }
    int32_t slot = -1;
    int32_t reasoning = -1;
    int32_t profile = 0;
    if (argc >= 3) {
        napi_valuetype vt = napi_undefined;
        napi_typeof(env, args[2], &vt);
        if (vt == napi_number) napi_get_value_int32(env, args[2], &slot);
    }
    if (argc >= 4) {
        napi_valuetype vt = napi_undefined;
        napi_typeof(env, args[3], &vt);
        if (vt == napi_number) napi_get_value_int32(env, args[3], &reasoning);
    }
    if (argc >= 5) {
        napi_valuetype vt = napi_undefined;
        napi_typeof(env, args[4], &vt);
        if (vt == napi_number) napi_get_value_int32(env, args[4], &profile);
    }

    char * out_json = NULL;
    size_t out_len = 0;
    alf_optimization_stats_t stats;
    memset(&stats, 0, sizeof(stats));
    const alf_status_t st = alf_optimizer_optimize_request_ex(
        opt, in_str, in_len, slot, reasoning, profile, &out_json, &out_len, &stats);
    free(in_str);
    if (!check_alf(env, st)) return NULL;

    napi_value body_val = NULL;
    napi_create_string_utf8(env, out_json ? out_json : "", out_len, &body_val);
    if (out_json) alf_string_free(out_json);

    napi_value stats_obj = NULL;
    napi_create_object(env, &stats_obj);
    set_prop_u64(env, stats_obj, "bytesIn", stats.bytes_in);
    set_prop_u64(env, stats_obj, "bytesOut", stats.bytes_out);
    set_prop_u64(env, stats_obj, "toolOutputsCompacted", stats.tool_outputs_compacted);
    set_prop_u64(env, stats_obj, "toolArgumentsCompacted", stats.tool_arguments_compacted);
    set_prop_u64(env, stats_obj, "toolOutputsDeduplicated", stats.tool_outputs_deduplicated);
    set_prop_u64(env, stats_obj, "schemasCompacted", stats.schemas_compacted);
    set_prop_u64(env, stats_obj, "toolsSorted", stats.tools_sorted);
    set_prop_u64(env, stats_obj, "durationUs", stats.duration_us);
    set_prop_u64(env, stats_obj, "schemaFieldsPruned", stats.schema_fields_pruned);
    set_prop_u64(env, stats_obj, "toolOutputsPruned", stats.tool_outputs_pruned);
    set_prop_u64(env, stats_obj, "whitespaceNormalized", stats.whitespace_normalized);

    napi_value out = NULL;
    napi_create_object(env, &out);
    napi_set_named_property(env, out, "body", body_val);
    napi_set_named_property(env, out, "stats", stats_obj);
    return out;
}

static napi_value js_close(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value obj = NULL;
    void * ptr = NULL;
    napi_get_cb_info(env, info, &argc, &obj, NULL, NULL);
    const napi_type_tag * tags[] = {&optimizer_tag, &relay_tag, &server_tag};
    const napi_finalize release[] = {finalize_optimizer, finalize_relay, finalize_server};
    for (size_t i = 0; argc && i < 3; ++i) {
        bool matches = false;
        if (napi_check_object_type_tag(env, obj, tags[i], &matches) == napi_ok && matches) {
            if (napi_remove_wrap(env, obj, &ptr) == napi_ok) release[i](env, ptr, NULL);
            return NULL;
        }
    }
    napi_throw_type_error(env, NULL, "Invalid native handle");
    return NULL;
}

static napi_value js_relay_create(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);

    alf_relay_config_t cfg = alf_relay_config_default();
    opt_cfg_storage_t storage;
    storage.tools = NULL;
    storage.tools_count = 0;
    char * upstream = NULL;

    if (argc >= 1 && args[0]) {
        napi_valuetype vt = napi_undefined;
        if (napi_typeof(env, args[0], &vt) == napi_ok && vt == napi_object) {
            upstream = opt_str_alloc(env, args[0], "upstream");
            if (upstream) cfg.upstream = upstream;
            cfg.port = (uint16_t)opt_u32(env, args[0], "port", 8081);
            cfg.max_connections = opt_u32(env, args[0], "maxConnections", 8);
            cfg.max_body_bytes = (size_t)opt_u32(env, args[0], "maxBodyBytes", 8u * 1024u * 1024u);
            cfg.timeout_ms = opt_u32(env, args[0], "timeoutMs", 120000);
            cfg.emit_stats_headers = opt_bool(env, args[0], "emitStatsHeaders", false) ? 1 : 0;
            cfg.enable_repetition_guard =
                opt_bool(env, args[0], "enableRepetitionGuard", false) ? 1 : 0;
            napi_value opt_obj = NULL;
            if (get_opt_prop(env, args[0], "optimization", &opt_obj)) {
                parse_opt_cfg(env, opt_obj, &cfg.optimization, &storage);
            }
        }
    }

    alf_relay_t * relay = NULL;
    const alf_status_t st = alf_relay_create(&cfg, &relay);
    free(upstream);
    free_opt_cfg_storage(&storage);
    if (!check_alf(env, st)) return NULL;

    return wrap_handle(env, relay, &relay_tag, finalize_relay);
}

static napi_value js_relay_start(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_relay_t * relay = (alf_relay_t *)unwrap_ptr(env, args[0], &relay_tag, "Invalid relay handle");
    if (!relay) return NULL;
    check_alf(env, alf_relay_start(relay));
    return NULL;
}

static napi_value js_relay_stop(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_relay_t * relay = (alf_relay_t *)unwrap_ptr(env, args[0], &relay_tag, "Invalid relay handle");
    if (relay) alf_relay_stop(relay);
    return NULL;
}

static napi_value js_relay_port(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_relay_t * relay = (alf_relay_t *)unwrap_ptr(env, args[0], &relay_tag, "Invalid relay handle");
    if (!relay) return NULL;
    napi_value out = NULL;
    napi_create_uint32(env, alf_relay_port(relay), &out);
    return out;
}

static napi_value js_relay_stats(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_relay_t * relay = (alf_relay_t *)unwrap_ptr(env, args[0], &relay_tag, "Invalid relay handle");
    if (!relay) return NULL;
    alf_relay_stats_t s;
    memset(&s, 0, sizeof(s));
    if (!check_alf(env, alf_relay_get_stats(relay, &s))) return NULL;

    napi_value out = NULL;
    napi_create_object(env, &out);
    set_prop_u64(env, out, "requestsTotal", s.requests_total);
    set_prop_u64(env, out, "requestsActive", s.requests_active);
    set_prop_u64(env, out, "requestsRejectedCapacity", s.requests_rejected_capacity);
    set_prop_u64(env, out, "requestsRejectedSize", s.requests_rejected_size);
    set_prop_u64(env, out, "upstreamErrors", s.upstream_errors);
    set_prop_u64(env, out, "bytesInTotal", s.bytes_in_total);
    set_prop_u64(env, out, "bytesOutTotal", s.bytes_out_total);
    set_prop_u64(env, out, "bytesSavedTotal", s.bytes_saved_total);
    set_prop_u64(env, out, "toolOutputsCompactedTotal", s.tool_outputs_compacted_total);
    set_prop_u64(env, out, "toolOutputsDeduplicatedTotal", s.tool_outputs_deduplicated_total);
    set_prop_u64(env, out, "optimizationUsTotal", s.optimization_us_total);
    set_prop_u64(env, out, "streamsAbortedRepetition", s.streams_aborted_repetition);
    return out;
}

static napi_value js_server_create(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    if (argc < 1) {
        napi_throw_type_error(env, NULL, "Expected server config");
        return NULL;
    }

    alf_server_config_t cfg = alf_server_config_default();
    char * model = opt_str_alloc(env, args[0], "model");
    char * server = opt_str_alloc(env, args[0], "server");
    char * alias = opt_str_alloc(env, args[0], "alias");
    char * device = opt_str_alloc(env, args[0], "device");
    char * ngl = opt_str_alloc(env, args[0], "nGpuLayers");
    char * ctk = opt_str_alloc(env, args[0], "cacheTypeK");
    char * ctv = opt_str_alloc(env, args[0], "cacheTypeV");
    char * fit = opt_str_alloc(env, args[0], "fit");
    char * fa = opt_str_alloc(env, args[0], "flashAttn");
    char * spec = opt_str_alloc(env, args[0], "specType");
    char * draft = opt_str_alloc(env, args[0], "draftModel");

    cfg.model = model;
    cfg.server = server;
    if (alias) cfg.alias = alias;
    cfg.device = device;
    cfg.port = (uint16_t)opt_u32(env, args[0], "port", 8080);
    cfg.context = opt_u32(env, args[0], "context", 65536);
    cfg.parallel = opt_u32(env, args[0], "parallel", 1);
    cfg.threads = opt_u32(env, args[0], "threads", 0);
    cfg.reasoning = opt_i32(env, args[0], "reasoning", 0);
    cfg.auto_scale = opt_bool(env, args[0], "autoScale", false) ? 1 : 0;
    cfg.n_gpu_layers = ngl;
    cfg.cache_type_k = ctk;
    cfg.cache_type_v = ctv;
    cfg.fit = fit;
    cfg.flash_attn = fa;
    cfg.spec_type = spec;
    cfg.draft_model = draft;
    cfg.draft_n_max = opt_u32(env, args[0], "draftNMax", 0);
    cfg.batch_size = opt_u32(env, args[0], "batchSize", 0);
    cfg.ubatch_size = opt_u32(env, args[0], "ubatchSize", 0);
    cfg.kv_unified = opt_bool(env, args[0], "kvUnified", false) ? 1 : 0;
    cfg.no_mmap = opt_bool(env, args[0], "noMmap", false) ? 1 : 0;
    cfg.mlock = opt_bool(env, args[0], "mlock", false) ? 1 : 0;
    cfg.no_kv_offload = opt_bool(env, args[0], "noKvOffload", false) ? 1 : 0;
    cfg.oom_score_adj = opt_i32(env, args[0], "oomScoreAdj", 900);
    cfg.auto_provision_server = opt_bool(env, args[0], "autoProvisionServer", false) ? 1 : 0;

    alf_server_t * srv = NULL;
    const alf_status_t st = alf_server_create(&cfg, &srv);
    free(model);
    free(server);
    free(alias);
    free(device);
    free(ngl);
    free(ctk);
    free(ctv);
    free(fit);
    free(fa);
    free(spec);
    free(draft);
    if (!check_alf(env, st)) return NULL;

    return wrap_handle(env, srv, &server_tag, finalize_server);
}

static napi_value js_server_start(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    char * log_file = (argc >= 2) ? dup_js_str(env, args[1], NULL) : NULL;
    const alf_status_t st = alf_server_start(srv, log_file);
    free(log_file);
    check_alf(env, st);
    return NULL;
}

static napi_value js_server_wait_ready(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    uint32_t timeout_ms = 300000;
    if (argc >= 2) napi_get_value_uint32(env, args[1], &timeout_ms);
    napi_value out = NULL;
    napi_get_boolean(env, alf_server_wait_ready(srv, timeout_ms) != 0, &out);
    return out;
}

static napi_value js_server_stop(napi_env env, napi_callback_info info) {
    size_t argc = 2;
    napi_value args[2] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    uint32_t timeout_ms = 10000;
    if (argc >= 2) napi_get_value_uint32(env, args[1], &timeout_ms);
    alf_server_stop(srv, timeout_ms);
    return NULL;
}

static napi_value js_server_is_running(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    napi_value out = NULL;
    napi_get_boolean(env, alf_server_is_running(srv) != 0, &out);
    return out;
}

static napi_value js_server_port(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    napi_value out = NULL;
    napi_create_uint32(env, alf_server_port(srv), &out);
    return out;
}

static napi_value js_server_base_url(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    char buf[128];
    if (!check_alf(env, alf_server_base_url(srv, buf, sizeof(buf)))) return NULL;
    napi_value out = NULL;
    napi_create_string_utf8(env, buf, NAPI_AUTO_LENGTH, &out);
    return out;
}

static napi_value js_server_active_backend(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value args[1] = {NULL};
    napi_get_cb_info(env, info, &argc, args, NULL, NULL);
    alf_server_t * srv = (alf_server_t *)unwrap_ptr(env, args[0], &server_tag, "Invalid server handle");
    if (!srv) return NULL;
    char buf[64];
    if (!check_alf(env, alf_server_active_backend(srv, buf, sizeof(buf)))) return NULL;
    napi_value out = NULL;
    napi_create_string_utf8(env, buf, NAPI_AUTO_LENGTH, &out);
    return out;
}

#define ALF_REG(NAME, FN) \
    do { \
        napi_value fn_val = NULL; \
        napi_create_function(env, NAME, NAPI_AUTO_LENGTH, FN, NULL, &fn_val); \
        napi_set_named_property(env, exports, NAME, fn_val); \
    } while (0)

static napi_value init_module(napi_env env, napi_value exports) {
    if (alf_abi_version() != ALF_ABI_VERSION) {
        napi_throw_error(env, NULL, "AssistLexFlow native ABI mismatch");
        return NULL;
    }
    ALF_REG("version", js_version);
    ALF_REG("abiVersion", js_abi_version);
    ALF_REG("hardwareProfile", js_hardware_profile);
    ALF_REG("optimizerCreate", js_optimizer_create);
    ALF_REG("optimizerOptimize", js_optimizer_optimize);
    ALF_REG("close", js_close);
    ALF_REG("relayCreate", js_relay_create);
    ALF_REG("relayStart", js_relay_start);
    ALF_REG("relayStop", js_relay_stop);
    ALF_REG("relayPort", js_relay_port);
    ALF_REG("relayStats", js_relay_stats);
    ALF_REG("serverCreate", js_server_create);
    ALF_REG("serverStart", js_server_start);
    ALF_REG("serverWaitReady", js_server_wait_ready);
    ALF_REG("serverStop", js_server_stop);
    ALF_REG("serverIsRunning", js_server_is_running);
    ALF_REG("serverPort", js_server_port);
    ALF_REG("serverBaseUrl", js_server_base_url);
    ALF_REG("serverActiveBackend", js_server_active_backend);
    return exports;
}

NAPI_MODULE(NODE_GYP_MODULE_NAME, init_module)
