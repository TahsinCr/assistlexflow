#include "test_harness.hpp"

#include "assistlexflow/assistlexflow.h"

#include <cstring>
#include <string>
#include <thread>

ALF_TEST(c_api_optimizer_roundtrip) {
    alf_optimization_config_t cfg = alf_optimization_config_default();
    ALF_CHECK_EQ(cfg.sampling_profile, 0);
    const char * tools[] = {"lookup"};
    cfg.compact_tools = tools;
    cfg.compact_tools_count = 1;
    cfg.ensure_cache_prompt = 1;

    alf_optimizer_t * opt = nullptr;
    ALF_CHECK_EQ(alf_optimizer_create(&cfg, &opt), ALF_OK);
    ALF_CHECK(opt != nullptr);

    const std::string req = R"({
        "messages": [
            {"role": "assistant", "tool_calls": [{"id": "c1", "type": "function", "function": {"name": "lookup"}}]},
            {"role": "tool", "tool_call_id": "c1", "content": "{ \"a\": 1 }"}
        ]
    })";

    char * out_json = nullptr;
    size_t out_len = 0;
    alf_optimization_stats_t stats{};
    ALF_CHECK_EQ(
        alf_optimizer_optimize_request(opt, req.data(), req.size(), -1, &out_json, &out_len, &stats),
        ALF_OK);
    ALF_CHECK(out_json != nullptr);
    ALF_CHECK_EQ(stats.tool_outputs_compacted, 1u);
    ALF_CHECK(std::strstr(out_json, "\"cache_prompt\":true") != nullptr);

    alf_string_free(out_json);
    alf_optimizer_free(opt);
}

ALF_TEST(c_api_relay_lifecycle_and_stats_roundtrip) {
    alf_relay_config_t rcfg = alf_relay_config_default();
    ALF_CHECK_EQ(rcfg.enable_repetition_guard, 0);
    rcfg.upstream = "http://127.0.0.1:65432";
    rcfg.port = 0;
    rcfg.optimization.prune_redundant_schema_fields = 1;
    rcfg.optimization.normalize_text_whitespace = 1;

    alf_relay_t * relay = nullptr;
    ALF_CHECK_EQ(alf_relay_create(&rcfg, &relay), ALF_OK);
    ALF_CHECK(relay != nullptr);
    ALF_CHECK_EQ(alf_relay_start(relay), ALF_OK);
    ALF_CHECK(alf_relay_port(relay) > 0);

    alf_relay_stats_t stats{};
    ALF_CHECK_EQ(alf_relay_get_stats(relay, &stats), ALF_OK);
    ALF_CHECK_EQ(stats.requests_total, 0u);
    ALF_CHECK_EQ(stats.streams_aborted_repetition, 0u);

    alf_relay_stop(relay);
    alf_relay_free(relay);
}

ALF_TEST(c_api_abi_hardware_and_server_config_defaults) {
    ALF_CHECK_EQ(alf_abi_version(), static_cast<uint32_t>(ALF_ABI_VERSION));
    alf_hardware_profile_t hw{};
    hw.struct_size = sizeof(hw);
    ALF_CHECK_EQ(alf_get_hardware_profile(&hw), ALF_OK);
    ALF_CHECK(hw.cpu_cores >= 1u);
    ALF_CHECK(hw.ram_total_mb > 0u);
    ALF_CHECK(hw.best_backend[0] != '\0');

    const alf_server_config_t scfg = alf_server_config_default();
    ALF_CHECK_EQ(scfg.struct_size, static_cast<uint32_t>(sizeof(alf_server_config_t)));
    ALF_CHECK_EQ(scfg.context, 65536u);
    ALF_CHECK_EQ(scfg.oom_score_adj, 900);

    alf_optimization_config_t ocfg = alf_optimization_config_default();
    alf_optimizer_t * opt = nullptr;
    ALF_CHECK_EQ(alf_optimizer_create(&ocfg, &opt), ALF_OK);
    const std::string req = R"({"model":"local","messages":[{"role":"user","content":"hi"}]})";
    char * out_json = nullptr;
    size_t out_len = 0;
    alf_optimization_stats_t stats{};
    ALF_CHECK_EQ(
        alf_optimizer_optimize_request_ex(
            opt, req.data(), req.size(), -1, 0, 2, &out_json, &out_len, &stats),
        ALF_OK);
    ALF_CHECK(out_json != nullptr);
    ALF_CHECK(std::strstr(out_json, "\"enable_thinking\":false") != nullptr);
    ALF_CHECK(std::strstr(out_json, "\"temperature\":0.6") != nullptr);
    alf_string_free(out_json);
    alf_optimizer_free(opt);

    alf_server_config_t srv_cfg = alf_server_config_default();
    srv_cfg.model = "dummy.gguf";
    srv_cfg.port = 8089;
    alf_server_t * srv = nullptr;
    ALF_CHECK_EQ(alf_server_create(&srv_cfg, &srv), ALF_OK);
    ALF_CHECK(srv != nullptr);
    char small_buf[4]{};
    ALF_CHECK_EQ(alf_server_base_url(srv, small_buf, sizeof(small_buf)), ALF_ERR_INVALID_ARG);
    char ok_buf[64]{};
    ALF_CHECK_EQ(alf_server_base_url(srv, ok_buf, sizeof(ok_buf)), ALF_OK);
    ALF_CHECK_EQ(std::string(ok_buf), "http://127.0.0.1:8089/v1");
    char be_small[2]{};
    ALF_CHECK_EQ(alf_server_active_backend(srv, be_small, sizeof(be_small)), ALF_ERR_INVALID_ARG);
    char be_buf[32]{};
    ALF_CHECK_EQ(alf_server_active_backend(srv, be_buf, sizeof(be_buf)), ALF_OK);
    ALF_CHECK(!std::string(be_buf).empty());
    alf_server_free(srv);
}

ALF_TEST(c_api_sizes_outputs_and_attachment_lifetime) {
    auto cfg = alf_server_config_default();
    cfg.model = "offline.gguf";
    alf_server_t * server = nullptr;
    --cfg.struct_size;
    ALF_CHECK_EQ(alf_server_create(&cfg, &server), ALF_ERR_INVALID_ARG);
    ALF_CHECK(!server);
    ++cfg.struct_size;
    ALF_CHECK_EQ(alf_server_create(&cfg, &server), ALF_OK);
    alf_resource_usage_t usage{};
    usage.struct_size = sizeof(usage) - 1;
    usage.rss_mb = 42;
    ALF_CHECK_EQ(alf_server_get_resource_usage(server, &usage), ALF_ERR_INVALID_ARG);
    ALF_CHECK_EQ(usage.rss_mb, 42u);
    usage.struct_size = sizeof(usage);
    ALF_CHECK_EQ(alf_server_get_resource_usage(server, &usage), ALF_OK);
    cfg.struct_size = 0;
    ALF_CHECK_EQ(alf_server_switch_model(server, &cfg, 0), ALF_ERR_INVALID_ARG);

    auto rc = alf_relay_config_default();
    rc.upstream = "http://127.0.0.1:8080";
    alf_relay_t * relay = nullptr;
    rc.optimization.compact_tools_count = 1;
    ALF_CHECK_EQ(alf_relay_create(&rc, &relay), ALF_ERR_INVALID_ARG);
    rc.optimization.compact_tools_count = 0;
    ALF_CHECK_EQ(alf_relay_create(&rc, &relay), ALF_OK);
    alf_relay_attach_server(relay, server);
    alf_server_free(server);
    alf_relay_attach_server(relay, nullptr);
    alf_relay_free(relay);
}

ALF_TEST(c_api_failure_outputs_and_thread_local_errors) {
    char sentinel = 'x';
    char * json = &sentinel;
    size_t len = 1;
    ALF_CHECK_EQ(alf_optimizer_optimize_request(nullptr, "", 0, -1, &json, &len, nullptr),
                 ALF_ERR_INVALID_ARG);
    ALF_CHECK(!json && len == 0);
    ALF_CHECK_EQ(alf_last_error_code(), ALF_ERR_INVALID_ARG);
    auto * token = alf_cancel_token_create();
    ALF_CHECK(token);
    alf_status_t other = ALF_OK;
    std::thread worker([&] {
        other = alf_last_error_code();
        alf_cancel_token_cancel(token);
    });
    worker.join();
    ALF_CHECK_EQ(other, ALF_OK);
    ALF_CHECK(alf_cancel_token_is_cancelled(token));
    alf_cancel_token_free(token);
}
