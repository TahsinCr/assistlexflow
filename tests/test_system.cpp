#include "test_harness.hpp"

#include "assistlexflow/system.hpp"

#include <cstdint>

using assistlexflow::DeviceKind;
using assistlexflow::HardwareProfile;
using assistlexflow::LocalServerConfig;
using assistlexflow::plan_server_config;
using assistlexflow::probe_hardware;

ALF_TEST(system_probe_hardware_returns_sane_host_metrics) {
    const HardwareProfile hw = probe_hardware();
    ALF_CHECK(hw.cpu_cores >= 1u);
    ALF_CHECK(hw.ram_total_mb > 0u);
    ALF_CHECK(!hw.best_backend.empty());
}

ALF_TEST(system_plan_server_config_scales_per_hardware_and_respects_overrides) {
    constexpr std::uint64_t k3Gb = 3072ULL * 1024ULL * 1024ULL;

    // 1. Tight 6 GB CUDA GPU -> q8_0 KV, flash_attn=on, fit=off, CUDA0, context >= 65536
    HardwareProfile tight_gpu;
    tight_gpu.best_device = DeviceKind::Gpu;
    tight_gpu.vram_total_mb = 6144;
    tight_gpu.vram_free_mb = 5000;
    tight_gpu.ram_total_mb = 16384;
    tight_gpu.cpu_cores = 12;
    tight_gpu.cuda_available = true;
    tight_gpu.best_backend = "cuda";

    LocalServerConfig base_cfg;
    const LocalServerConfig tight_planned = plan_server_config(tight_gpu, base_cfg, k3Gb);
    ALF_CHECK(tight_planned.device == "CUDA0");
    ALF_CHECK(tight_planned.cache_type_k == "q8_0");
    ALF_CHECK(tight_planned.cache_type_v == "q8_0");
    ALF_CHECK(tight_planned.flash_attn == "on");
    ALF_CHECK(tight_planned.fit == "off");
    ALF_CHECK(tight_planned.n_gpu_layers == "auto");
    ALF_CHECK_EQ(tight_planned.threads.value_or(0), 6u);
    ALF_CHECK(tight_planned.context >= 65536u);

    // 2. Ample 24 GB CUDA GPU -> f16 KV (cache types left unset), n_gpu_layers=all
    HardwareProfile ample_gpu = tight_gpu;
    ample_gpu.vram_total_mb = 24576;
    ample_gpu.vram_free_mb = 22000;
    const LocalServerConfig ample_planned = plan_server_config(ample_gpu, base_cfg, k3Gb);
    ALF_CHECK(ample_planned.device == "CUDA0");
    ALF_CHECK(!ample_planned.cache_type_k.has_value());
    ALF_CHECK(!ample_planned.cache_type_v.has_value());
    ALF_CHECK(ample_planned.n_gpu_layers == "all");

    // 3. CPU-only host -> device=none, ngl=0, threads=cpu_cores-2, q8_0 KV
    HardwareProfile cpu_only;
    cpu_only.best_device = DeviceKind::Cpu;
    cpu_only.cpu_cores = 8;
    cpu_only.ram_total_mb = 16384;
    cpu_only.best_backend = "cpu";
    const LocalServerConfig cpu_planned = plan_server_config(cpu_only, base_cfg, k3Gb);
    ALF_CHECK(cpu_planned.device == "none");
    ALF_CHECK(cpu_planned.n_gpu_layers == "0");
    ALF_CHECK_EQ(cpu_planned.threads.value_or(0), 6u);
    ALF_CHECK(cpu_planned.cache_type_k == "q8_0");

    // 4. Explicit user overrides NEVER get overwritten by auto-scaler
    LocalServerConfig custom_cfg;
    custom_cfg.device = "Vulkan0";
    custom_cfg.n_gpu_layers = "18";
    custom_cfg.cache_type_k = "f16";
    custom_cfg.cache_type_v = "f16";
    custom_cfg.threads = 3;
    custom_cfg.fit = "on";
    const LocalServerConfig custom_planned = plan_server_config(tight_gpu, custom_cfg, k3Gb);
    ALF_CHECK(custom_planned.device == "Vulkan0");
    ALF_CHECK(custom_planned.n_gpu_layers == "18");
    ALF_CHECK(custom_planned.cache_type_k == "f16");
    ALF_CHECK(custom_planned.cache_type_v == "f16");
    ALF_CHECK_EQ(custom_planned.threads.value_or(0), 3u);
    ALF_CHECK(custom_planned.fit == "on");

    // 5. Batch/ubatch sizing, CPU flash_attn=auto, multi-slot kv_unified, and explicit GPU override on CPU hw
    ALF_CHECK_EQ(tight_planned.batch_size.value_or(0), 1024u);
    ALF_CHECK_EQ(tight_planned.ubatch_size.value_or(0), 512u);
    ALF_CHECK_EQ(ample_planned.batch_size.value_or(0), 2048u);
    ALF_CHECK_EQ(ample_planned.ubatch_size.value_or(0), 1024u);
    ALF_CHECK_EQ(cpu_planned.batch_size.value_or(0), 512u);
    ALF_CHECK_EQ(cpu_planned.ubatch_size.value_or(0), 256u);
    ALF_CHECK(cpu_planned.flash_attn == "auto");
    ALF_CHECK(!ample_planned.kv_unified);

    LocalServerConfig multi_slot_cfg;
    multi_slot_cfg.parallel = 4;
    multi_slot_cfg.batch_size = 768;
    multi_slot_cfg.ubatch_size = 192;
    const LocalServerConfig multi_planned = plan_server_config(ample_gpu, multi_slot_cfg, k3Gb);
    ALF_CHECK(multi_planned.kv_unified);
    ALF_CHECK_EQ(multi_planned.batch_size.value_or(0), 768u);
    ALF_CHECK_EQ(multi_planned.ubatch_size.value_or(0), 192u);

    LocalServerConfig forced_gpu_on_cpu_hw;
    forced_gpu_on_cpu_hw.device = "Vulkan0";
    const LocalServerConfig forced_planned = plan_server_config(cpu_only, forced_gpu_on_cpu_hw, k3Gb);
    ALF_CHECK(forced_planned.device == "Vulkan0");
    ALF_CHECK(forced_planned.n_gpu_layers != "0");
    ALF_CHECK(forced_planned.flash_attn == "on");

    // 6. Repeated probe_hardware() uses cache consistently without error
    const HardwareProfile hw1 = probe_hardware();
    const HardwareProfile hw2 = probe_hardware();
    ALF_CHECK_EQ(hw1.cpu_cores, hw2.cpu_cores);
    ALF_CHECK_EQ(hw1.best_backend, hw2.best_backend);
    ALF_CHECK_EQ(hw1.ram_total_mb, hw2.ram_total_mb);
}
