#include "assistlexflow/system.hpp"
#include "assistlexflow/model_manager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace assistlexflow {
namespace {

std::string trim_ws(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
        ++i;
    }
    return s.substr(i);
}

#ifdef __linux__
void probe_linux_mem(HardwareProfile & hw) {
    std::ifstream ifs("/proc/meminfo");
    std::string line;
    std::uint64_t total_kb = 0;
    std::uint64_t avail_kb = 0;
    while (std::getline(ifs, line)) {
        if (line.rfind("MemTotal:", 0) == 0) {
            std::istringstream iss(line.substr(9));
            iss >> total_kb;
        } else if (line.rfind("MemAvailable:", 0) == 0) {
            std::istringstream iss(line.substr(13));
            iss >> avail_kb;
        }
    }
    hw.ram_total_mb = static_cast<std::uint32_t>(total_kb / 1024);
    hw.ram_available_mb = static_cast<std::uint32_t>(avail_kb / 1024);
}
#endif

bool probe_nvidia_smi(HardwareProfile & hw) {
#ifdef _WIN32
    FILE * pipe = _popen(
        "nvidia-smi --query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits 2>NUL",
        "r");
#else
    FILE * pipe = popen(
        "nvidia-smi --query-gpu=name,memory.total,memory.free --format=csv,noheader,nounits 2>/dev/null",
        "r");
#endif
    if (!pipe) {
        return false;
    }
    std::array<char, 512> buf{};
    std::string line;
    if (std::fgets(buf.data(), static_cast<int>(buf.size()), pipe)) {
        line = buf.data();
    }
#ifdef _WIN32
    const int rc = _pclose(pipe);
#else
    const int rc = pclose(pipe);
#endif
    if (rc != 0 || line.empty()) {
        return false;
    }
    const std::size_t c1 = line.find(',');
    const std::size_t c2 = (c1 == std::string::npos) ? std::string::npos : line.find(',', c1 + 1);
    if (c1 == std::string::npos || c2 == std::string::npos) {
        return false;
    }
    try {
        const std::string name = trim_ws(line.substr(0, c1));
        const unsigned long total_mb = std::stoul(trim_ws(line.substr(c1 + 1, c2 - c1 - 1)));
        const unsigned long free_mb = std::stoul(trim_ws(line.substr(c2 + 1)));
        if (total_mb == 0) {
            return false;
        }
        hw.cuda_available = true;
        hw.best_device = DeviceKind::Gpu;
        hw.best_backend = "cuda";
        hw.gpu_name = name;
        hw.vram_total_mb = static_cast<std::uint32_t>(total_mb);
        hw.vram_free_mb = static_cast<std::uint32_t>(free_mb);
        return true;
    } catch (...) {
        return false;
    }
}

bool probe_vulkan_runtime() {
#ifdef _WIN32
    const char * sys_dir = std::getenv("SystemRoot");
    if (sys_dir) {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::path(sys_dir) / "System32" / "vulkan-1.dll", ec)) {
            return true;
        }
    }
    return false;
#elif defined(__linux__)
    static constexpr std::array<const char *, 4> kPaths = {
        "/usr/lib/libvulkan.so.1",
        "/usr/lib/x86_64-linux-gnu/libvulkan.so.1",
        "/usr/lib/aarch64-linux-gnu/libvulkan.so.1",
        "/usr/lib64/libvulkan.so.1",
    };
    std::error_code ec;
    for (const char * p : kPaths) {
        if (std::filesystem::exists(p, ec)) {
            return true;
        }
    }
    return false;
#else
    return false;
#endif
}

}  // namespace

HardwareProfile probe_hardware() {
    HardwareProfile hw;
    const unsigned int hc = std::thread::hardware_concurrency();
    hw.cpu_cores = hc > 0 ? static_cast<std::uint32_t>(hc) : 4u;

#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        hw.ram_total_mb = static_cast<std::uint32_t>(mem.ullTotalPhys / (1024ULL * 1024ULL));
        hw.ram_available_mb = static_cast<std::uint32_t>(mem.ullAvailPhys / (1024ULL * 1024ULL));
    }
#elif defined(__APPLE__)
    uint64_t mem_bytes = 0;
    size_t size = sizeof(mem_bytes);
    if (sysctlbyname("hw.memsize", &mem_bytes, &size, nullptr, 0) == 0) {
        hw.ram_total_mb = static_cast<std::uint32_t>(mem_bytes / (1024ULL * 1024ULL));
    }
    vm_size_t page_size = 4096;
    mach_port_t host = mach_host_self();
    vm_statistics64_data_t vm_stat{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_page_size(host, &page_size) == KERN_SUCCESS &&
        host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm_stat), &count) ==
            KERN_SUCCESS) {
        const uint64_t free_bytes =
            (static_cast<uint64_t>(vm_stat.free_count) + static_cast<uint64_t>(vm_stat.inactive_count)) *
            static_cast<uint64_t>(page_size);
        hw.ram_available_mb = static_cast<std::uint32_t>(free_bytes / (1024ULL * 1024ULL));
    } else {
        hw.ram_available_mb = hw.ram_total_mb / 2;
    }
    hw.metal_available = true;
    hw.best_device = DeviceKind::IGpu;
    hw.best_backend = "metal";
    hw.gpu_name = "Apple Metal";
    hw.vram_total_mb = static_cast<std::uint32_t>((static_cast<std::uint64_t>(hw.ram_total_mb) * 7ULL) / 10ULL);
    hw.vram_free_mb = static_cast<std::uint32_t>((static_cast<std::uint64_t>(hw.ram_available_mb) * 7ULL) / 10ULL);
    return hw;
#elif defined(__linux__)
    probe_linux_mem(hw);
#endif

    const bool has_cuda = probe_nvidia_smi(hw);
    hw.vulkan_available = probe_vulkan_runtime();
    if (!has_cuda && hw.vulkan_available) {
        hw.best_device = DeviceKind::Gpu;
        hw.best_backend = "vulkan";
        hw.gpu_name = "Vulkan GPU";
    }
    return hw;
}

namespace {

struct BundledBackends {
    bool has_dynamic_plugins = false;
    bool cuda = false;
    bool vulkan = false;
    bool metal = false;
    bool cpu = false;
};

BundledBackends inspect_bundled_backends(const std::optional<std::filesystem::path> & server_path) {
    BundledBackends out;
    if (!server_path.has_value() || server_path->empty()) return out;
    const auto dir = server_path->parent_path();
    if (dir.empty()) return out;
    std::error_code ec;
    const std::filesystem::path search_dirs[] = {dir, dir.parent_path() / "lib"};
    for (const auto & d : search_dirs) {
        if (d.empty() || !std::filesystem::is_directory(d, ec)) continue;
        for (const auto & entry : std::filesystem::directory_iterator(d, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            std::string name = entry.path().filename().string();
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            const bool is_shared =
                name.find(".so") != std::string::npos ||
                name.find(".dylib") != std::string::npos ||
                name.find(".dll") != std::string::npos;
            if (!is_shared) continue;
            if (name.find("ggml-cuda") != std::string::npos) out.cuda = true;
            if (name.find("ggml-metal") != std::string::npos) out.metal = true;
            if (name.find("ggml-vulkan") != std::string::npos) out.vulkan = true;
            if (name.find("ggml-cpu") != std::string::npos) out.cpu = true;
        }
    }
    out.has_dynamic_plugins = out.cuda || out.metal || out.vulkan || out.cpu;
    return out;
}

}  // namespace

LocalServerConfig plan_server_config(
    const HardwareProfile & hw,
    LocalServerConfig user_config,
    std::uint64_t model_bytes_override
) {
    LocalServerConfig cfg = std::move(user_config);
    cfg.auto_scale = false;
    if (cfg.context == 0) {
        cfg.context = 65536;
    }

    const BundledBackends bundled = inspect_bundled_backends(cfg.server);
    const bool use_cuda = hw.cuda_available && (!bundled.has_dynamic_plugins || bundled.cuda);
    const bool use_metal = hw.metal_available && (!bundled.has_dynamic_plugins || bundled.metal);
    const bool use_vulkan = hw.vulkan_available && (!bundled.has_dynamic_plugins || bundled.vulkan);

    std::uint64_t model_bytes = model_bytes_override;
    if (model_bytes == 0 && !cfg.model.empty()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(cfg.model, ec)) {
            model_bytes += std::filesystem::file_size(cfg.model, ec);
        }
        if (cfg.draft_model.has_value() && std::filesystem::is_regular_file(*cfg.draft_model, ec)) {
            model_bytes += std::filesystem::file_size(*cfg.draft_model, ec);
        }
    }
    const std::uint32_t model_mb = static_cast<std::uint32_t>(model_bytes / (1024ULL * 1024ULL));

    if (!cfg.device.has_value()) {
        const std::string dev_idx = (cfg.device_index >= 0) ? std::to_string(cfg.device_index) : "0";
        switch (cfg.backend) {
            case ServerBackendMode::Cpu:
                cfg.device = "none";
                break;
            case ServerBackendMode::Cuda:
                cfg.device = (bundled.has_dynamic_plugins && !bundled.cuda) ? "none" : ("CUDA" + dev_idx);
                break;
            case ServerBackendMode::Vulkan:
                cfg.device = (bundled.has_dynamic_plugins && !bundled.vulkan) ? "none" : ("Vulkan" + dev_idx);
                break;
            case ServerBackendMode::Metal:
                if (bundled.has_dynamic_plugins && !bundled.metal) cfg.device = "none";
                break;
            case ServerBackendMode::Gpu:
            case ServerBackendMode::Auto:
            default:
                if (use_cuda) cfg.device = "CUDA" + dev_idx;
                else if (use_metal) { /* unified Metal */ }
                else if (use_vulkan) cfg.device = "Vulkan" + dev_idx;
                else cfg.device = "none";
                break;
        }
    }

    const bool is_cpu =
        (cfg.device.has_value() && *cfg.device == "none") ||
        (cfg.backend == ServerBackendMode::Cpu) ||
        (!use_cuda && !use_metal && !use_vulkan);

    if (!cfg.threads.has_value()) {
        if (is_cpu) {
            cfg.threads = std::max<std::uint32_t>(1u, hw.cpu_cores > 2 ? hw.cpu_cores - 2 : hw.cpu_cores);
        } else {
            cfg.threads = std::clamp<std::uint32_t>(hw.cpu_cores / 2, 2u, 8u);
        }
    }
    if (cfg.max_threads > 0 && cfg.threads.has_value() && *cfg.threads > cfg.max_threads) {
        cfg.threads = cfg.max_threads;
    }

    if (is_cpu) {
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "0";
        if (!cfg.cache_type_k.has_value()) cfg.cache_type_k = "q8_0";
        if (!cfg.cache_type_v.has_value()) cfg.cache_type_v = "q8_0";
        return cfg;
    }

    if (!cfg.flash_attn.has_value()) {
        cfg.flash_attn = "on";
    }

    std::uint32_t effective_vram_mb = (hw.vram_free_mb > 0) ? hw.vram_free_mb : hw.vram_total_mb;
    if (cfg.max_vram_mb > 0) {
        effective_vram_mb = (effective_vram_mb > 0)
            ? std::min(effective_vram_mb, cfg.max_vram_mb)
            : cfg.max_vram_mb;
    }
    const std::uint32_t kv_margin_mb = std::max<std::uint32_t>(2048u, (cfg.context / 8192u) * 1024u);
    if (effective_vram_mb > 0 && model_mb > 0 && (model_mb + kv_margin_mb >= effective_vram_mb)) {
        if (!cfg.cache_type_k.has_value()) cfg.cache_type_k = "q8_0";
        if (!cfg.cache_type_v.has_value()) cfg.cache_type_v = "q8_0";
        if (!cfg.fit.has_value()) cfg.fit = "off";
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "auto";
    } else if (effective_vram_mb > 0 && model_mb > 0 && (effective_vram_mb >= model_mb + kv_margin_mb * 2u)) {
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "all";
    } else {
        if (!cfg.cache_type_k.has_value()) cfg.cache_type_k = "q8_0";
        if (!cfg.cache_type_v.has_value()) cfg.cache_type_v = "q8_0";
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "auto";
    }

    return cfg;
}

}  // namespace assistlexflow
