#pragma once

#include "assistlexflow/local_server.hpp"

#include <cstdint>
#include <string>

namespace assistlexflow {

enum class DeviceKind {
    Cpu = 0,
    IGpu = 1,
    Gpu = 2,
};

struct HardwareProfile {
    DeviceKind best_device = DeviceKind::Cpu;
    std::uint32_t vram_total_mb = 0;
    std::uint32_t vram_free_mb = 0;
    std::uint32_t ram_total_mb = 0;
    std::uint32_t ram_available_mb = 0;
    std::uint32_t cpu_cores = 1;
    bool cuda_available = false;
    bool vulkan_available = false;
    bool metal_available = false;
    std::string best_backend = "cpu";
    std::string gpu_name;
};

[[nodiscard]] HardwareProfile probe_hardware();

[[nodiscard]] LocalServerConfig plan_server_config(
    const HardwareProfile & hw,
    LocalServerConfig user_config,
    std::uint64_t model_bytes_override = 0
);

}  // namespace assistlexflow
