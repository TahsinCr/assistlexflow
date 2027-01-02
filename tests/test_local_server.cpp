#include "test_harness.hpp"

#include "assistlexflow/local_server.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#ifdef __linux__
#include <unistd.h>
#endif

using assistlexflow::LocalServerConfig;
using assistlexflow::ReasoningMode;

ALF_TEST(local_server_strips_implicit_llama_arg_env) {
#ifndef _WIN32
    setenv("LLAMA_ARG_CTX_SIZE", "9999", 1);
    setenv("CUDA_VISIBLE_DEVICES", "0", 1);
    const auto env = LocalServerConfig::filtered_environment();
    bool saw_cuda = false;
    bool saw_llama_arg = false;
    for (const auto & [k, v] : env) {
        if (k == "CUDA_VISIBLE_DEVICES" && v == "0") saw_cuda = true;
        if (k.rfind("LLAMA_ARG_", 0) == 0) saw_llama_arg = true;
    }
    unsetenv("LLAMA_ARG_CTX_SIZE");
    ALF_CHECK(saw_cuda);
    ALF_CHECK(!saw_llama_arg);
#endif
}

ALF_TEST(local_server_builds_cpu_and_gpu_commands_safely) {
    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_dir";
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "fake_llama_server";
    const auto fake_model = tmp / "model.gguf";
    const auto fake_mmproj = tmp / "mmproj.gguf";
    {
        std::ofstream(fake_server) << "";
        std::ofstream(fake_model) << "";
        std::ofstream(fake_mmproj) << "";
    }

    LocalServerConfig cpu_cfg;
    cpu_cfg.server = fake_server;
    cpu_cfg.model = fake_model;
    cpu_cfg.mmproj = fake_mmproj;
    cpu_cfg.device = "none";
    cpu_cfg.reasoning = ReasoningMode::Off;
    const auto cpu_cmd = cpu_cfg.build_command();

    bool has_ngl_0 = false;
    bool has_no_mmproj_offload = false;
    bool has_reasoning_off = false;
    for (std::size_t i = 0; i < cpu_cmd.size(); ++i) {
        if (cpu_cmd[i] == "--n-gpu-layers" && i + 1 < cpu_cmd.size() && cpu_cmd[i + 1] == "0") {
            has_ngl_0 = true;
        }
        if (cpu_cmd[i] == "--no-mmproj-offload") has_no_mmproj_offload = true;
        if (cpu_cmd[i] == "--reasoning" && i + 1 < cpu_cmd.size() && cpu_cmd[i + 1] == "off") {
            has_reasoning_off = true;
        }
    }
    ALF_CHECK(has_ngl_0);
    ALF_CHECK(has_no_mmproj_offload);
    ALF_CHECK(has_reasoning_off);

    LocalServerConfig gpu_cfg;
    gpu_cfg.server = fake_server;
    gpu_cfg.model = fake_model;
    gpu_cfg.device = "CUDA0";
    const auto gpu_cmd = gpu_cfg.build_command();
    bool has_ngl_auto = false;
    for (std::size_t i = 0; i < gpu_cmd.size(); ++i) {
        if (gpu_cmd[i] == "--n-gpu-layers" && i + 1 < gpu_cmd.size() && gpu_cmd[i + 1] == "auto") {
            has_ngl_auto = true;
        }
    }
    ALF_CHECK(has_ngl_auto);

    std::filesystem::remove_all(tmp);
}

ALF_TEST(local_server_allocates_ephemeral_port_and_kv_flags) {
    const std::uint16_t p1 = LocalServerConfig::allocate_ephemeral_loopback_port();
    const std::uint16_t p2 = LocalServerConfig::allocate_ephemeral_loopback_port();
    ALF_CHECK(p1 > 0);
    ALF_CHECK(p2 > 0);

    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_kv";
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "fake_llama_server";
    const auto fake_model = tmp / "model.gguf";
    {
        std::ofstream(fake_server) << "";
        std::ofstream(fake_model) << "";
    }

    LocalServerConfig cfg;
    cfg.server = fake_server;
    cfg.model = fake_model;
    cfg.port = p1;
    cfg.parallel = 2;
    cfg.cache_reuse = 64;
    cfg.kv_unified = true;
    cfg.flash_attn = "on";
    cfg.slot_prompt_similarity = 0.25;

    const auto cmd = cfg.build_command();
    auto has_pair = [&](const std::string & k, const std::string & v) {
        for (std::size_t i = 0; i + 1 < cmd.size(); ++i) {
            if (cmd[i] == k && cmd[i + 1] == v) return true;
        }
        return false;
    };
    auto has_flag = [&](const std::string & f) {
        for (const auto & item : cmd) {
            if (item == f) return true;
        }
        return false;
    };

    ALF_CHECK(has_pair("--parallel", "2"));
    ALF_CHECK(has_pair("--cache-reuse", "64"));
    ALF_CHECK(has_flag("--kv-unified"));
    ALF_CHECK(has_pair("--flash-attn", "on"));
    ALF_CHECK(has_pair("--slot-prompt-similarity", "0.25"));

    std::filesystem::remove_all(tmp);
}

ALF_TEST(local_server_builds_speculative_and_kv_quant_flags) {
    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_spec";
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "fake_llama_server";
    const auto fake_model = tmp / "model.gguf";
    const auto fake_draft = tmp / "draft.gguf";
    {
        std::ofstream(fake_server) << "";
        std::ofstream(fake_model) << "";
        std::ofstream(fake_draft) << "";
    }

    LocalServerConfig cfg;
    cfg.server = fake_server;
    cfg.model = fake_model;
    cfg.device = "CUDA0";
    cfg.port = 18088;
    cfg.spec_type = "draft-dflash";
    cfg.draft_model = fake_draft;
    cfg.draft_n_max = 3;
    cfg.cache_type_k = "q8_0";
    cfg.cache_type_v = "q8_0";
    cfg.fit = "off";

    const auto cmd = cfg.build_command();
    auto has_pair = [&](const std::string & k, const std::string & v) {
        for (std::size_t i = 0; i + 1 < cmd.size(); ++i) {
            if (cmd[i] == k && cmd[i + 1] == v) return true;
        }
        return false;
    };

    ALF_CHECK(has_pair("--spec-type", "draft-dflash"));
    ALF_CHECK(has_pair("--spec-draft-n-max", "3"));
    ALF_CHECK(has_pair("--spec-draft-device", "CUDA0"));
    ALF_CHECK(has_pair("--spec-draft-ngl", "all"));
    ALF_CHECK(has_pair("-ctk", "q8_0"));
    ALF_CHECK(has_pair("-ctv", "q8_0"));
    ALF_CHECK(has_pair("--fit", "off"));

    std::filesystem::remove_all(tmp);
}

ALF_TEST(local_server_defaults_context_65536_and_isolates_child_oom_score) {
    LocalServerConfig defaults;
    ALF_CHECK(defaults.context >= 65536U);
    ALF_CHECK_EQ(defaults.context, 65536U);
    ALF_CHECK(defaults.oom_score_adj.has_value());
    ALF_CHECK_EQ(*defaults.oom_score_adj, 900);

#ifdef __linux__
    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_oom";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "llama-server";
    const auto fake_model = tmp / "model.gguf";
    {
        std::ofstream srv(fake_server);
        srv << "#!/bin/sh\nsleep 5\n";
    }
    std::filesystem::permissions(
        fake_server,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::owner_exec);
    { std::ofstream mdl(fake_model); mdl << "gguf"; }

    LocalServerConfig cfg;
    cfg.server = fake_server;
    cfg.model = fake_model;

    const auto cmd = cfg.build_command();
    bool has_default_ctx = false;
    for (std::size_t i = 0; i + 1 < cmd.size(); ++i) {
        if (cmd[i] == "--ctx-size" && cmd[i + 1] == "65536") {
            has_default_ctx = true;
            break;
        }
    }
    ALF_CHECK(has_default_ctx);

    assistlexflow::LocalServerProcess proc(cfg);
    proc.start();
    const auto pid = static_cast<pid_t>(proc.native_pid());
    ALF_CHECK(pid > 0);

    bool oom_adjusted = false;
    bool new_session = false;
    for (int attempt = 0; attempt < 50; ++attempt) {
        std::ifstream ifs("/proc/" + std::to_string(pid) + "/oom_score_adj");
        int score = -1;
        if (ifs >> score && score == 900) {
            oom_adjusted = true;
        }
        if (::getsid(pid) == pid) {
            new_session = true;
        }
        if (oom_adjusted && new_session) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    proc.stop(500);
    std::filesystem::remove_all(tmp);

    ALF_CHECK(oom_adjusted);
    ALF_CHECK(new_session);
#endif
}

ALF_TEST(local_server_builds_deep_tuning_override_flags) {
    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_deep";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "llama-server";
    const auto fake_model = tmp / "model.gguf";
    { std::ofstream f(fake_server); f << "stub"; }
    { std::ofstream f(fake_model); f << "gguf"; }

    LocalServerConfig cfg;
    cfg.server = fake_server;
    cfg.model = fake_model;
    cfg.device = "CUDA0";
    cfg.n_gpu_layers = "22";
    cfg.batch_size = 1024;
    cfg.ubatch_size = 256;
    cfg.no_mmap = true;
    cfg.mlock = true;
    cfg.no_kv_offload = true;
    cfg.extra_args = {"--seed", "1234"};

    const auto cmd = cfg.build_command();
    auto has_flag = [&](const std::string & f) {
        for (const auto & item : cmd) {
            if (item == f) return true;
        }
        return false;
    };
    auto has_pair = [&](const std::string & k, const std::string & v) {
        for (std::size_t i = 0; i + 1 < cmd.size(); ++i) {
            if (cmd[i] == k && cmd[i + 1] == v) return true;
        }
        return false;
    };
    ALF_CHECK(has_pair("--n-gpu-layers", "22"));
    ALF_CHECK(has_pair("-b", "1024"));
    ALF_CHECK(has_pair("-ub", "256"));
    ALF_CHECK(has_flag("--no-mmap"));
    ALF_CHECK(has_flag("--mlock"));
    ALF_CHECK(has_flag("--no-kv-offload"));
    ALF_CHECK(has_pair("--seed", "1234"));

    std::filesystem::remove_all(tmp);
}

ALF_TEST(local_server_fast_watchdog_teardown_and_resource_usage) {
#ifdef __linux__
    const auto tmp = std::filesystem::temp_directory_path() / "assistlexflow_test_watchdog";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    const auto fake_server = tmp / "llama-server";
    const auto fake_model = tmp / "model.gguf";
    {
        std::ofstream srv(fake_server);
        srv << "#!/bin/sh\nsleep 30\n";
    }
    std::filesystem::permissions(
        fake_server,
        std::filesystem::perms::owner_read | std::filesystem::perms::owner_write |
            std::filesystem::perms::owner_exec);
    {
        std::ofstream mdl(fake_model, std::ios::binary);
        std::string pad(2 * 1024 * 1024, 'G');
        mdl.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }

    LocalServerConfig cfg;
    cfg.server = fake_server;
    cfg.model = fake_model;
    cfg.port = LocalServerConfig::allocate_ephemeral_loopback_port();
    cfg.idle_timeout_ms = 60000;
    cfg.n_gpu_layers = "all";

    assistlexflow::LocalServerProcess proc(cfg);
    proc.start();
    ALF_CHECK(proc.is_running());

    const auto usage = proc.resource_usage();
    ALF_CHECK_EQ(usage.estimated_vram_mb, 2u);
    ALF_CHECK(usage.vram_budget_is_advisory);

    const auto t0 = std::chrono::steady_clock::now();
    proc.stop(1000);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    ALF_CHECK(!proc.is_running());
    ALF_CHECK(elapsed_ms < 500);

    std::filesystem::remove_all(tmp);
#endif
}

ALF_TEST(local_server_active_backend_reflects_device_and_mode) {
    LocalServerConfig cpu_cfg;
    cpu_cfg.model = "offline.gguf";
    cpu_cfg.device = "none";
    assistlexflow::LocalServerProcess cpu_srv(cpu_cfg);
    ALF_CHECK_EQ(cpu_srv.active_backend(), "cpu");

    LocalServerConfig vk_cfg;
    vk_cfg.model = "offline.gguf";
    vk_cfg.device = "Vulkan0";
    assistlexflow::LocalServerProcess vk_srv(vk_cfg);
    ALF_CHECK_EQ(vk_srv.active_backend(), "vulkan");

    LocalServerConfig cuda_cfg;
    cuda_cfg.model = "offline.gguf";
    cuda_cfg.backend = assistlexflow::ServerBackendMode::Cuda;
    assistlexflow::LocalServerProcess cuda_srv(cuda_cfg);
    ALF_CHECK_EQ(cuda_srv.active_backend(), "cuda");

    LocalServerConfig mtl_cfg;
    mtl_cfg.model = "offline.gguf";
    mtl_cfg.device = "MTL0";
    assistlexflow::LocalServerProcess mtl_srv(mtl_cfg);
    ALF_CHECK_EQ(mtl_srv.active_backend(), "metal");
}
