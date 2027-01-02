#include "assistlexflow/system.hpp"
#include "assistlexflow/model_manager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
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

std::string_view trim_ws_view(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    return sv;
}

bool parse_u64_decimal(std::string_view sv, std::uint64_t & out) noexcept {
    sv = trim_ws_view(sv);
    if (sv.empty()) return false;
    std::uint64_t val = 0;
    for (char ch : sv) {
        if (ch < '0' || ch > '9') return false;
        const std::uint64_t digit = static_cast<std::uint64_t>(ch - '0');
        if (val > (std::numeric_limits<std::uint64_t>::max() - digit) / 10ULL) return false;
        val = val * 10ULL + digit;
    }
    out = val;
    return true;
}

bool contains_ascii_icase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) return true;
    if (haystack.size() < needle.size()) return false;
    const std::size_t limit = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= limit; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

#ifdef __linux__
void probe_linux_mem(HardwareProfile & hw) noexcept {
    std::FILE * fp = std::fopen("/proc/meminfo", "r");
    if (!fp) return;
    char line[128]{};
    unsigned long long total_kb = 0;
    unsigned long long avail_kb = 0;
    bool got_total = false;
    bool got_avail = false;
    while ((!got_total || !got_avail) && std::fgets(line, sizeof(line), fp)) {
        if (!got_total && std::strncmp(line, "MemTotal:", 9) == 0) {
            if (std::sscanf(line + 9, " %llu", &total_kb) == 1) {
                got_total = true;
            }
        } else if (!got_avail && std::strncmp(line, "MemAvailable:", 13) == 0) {
            if (std::sscanf(line + 13, " %llu", &avail_kb) == 1) {
                got_avail = true;
            }
        }
    }
    std::fclose(fp);
    if (got_total) {
        hw.ram_total_mb = static_cast<std::uint32_t>(total_kb / 1024ULL);
    }
    if (got_avail) {
        hw.ram_available_mb = static_cast<std::uint32_t>(avail_kb / 1024ULL);
    }
}

void probe_linux_drm_vram(HardwareProfile & hw) noexcept {
    std::uint64_t best_total_mb = 0;
    std::uint64_t best_free_mb = 0;
    for (int idx = 0; idx < 8; ++idx) {
        char total_path[96]{};
        std::snprintf(total_path, sizeof(total_path),
                      "/sys/class/drm/card%d/device/mem_info_vram_total", idx);
        std::FILE * tfp = std::fopen(total_path, "r");
        if (!tfp) continue;
        unsigned long long total_bytes = 0;
        const bool ok_total = (std::fscanf(tfp, "%llu", &total_bytes) == 1);
        std::fclose(tfp);
        if (!ok_total || total_bytes == 0) continue;

        unsigned long long used_bytes = 0;
        char used_path[96]{};
        std::snprintf(used_path, sizeof(used_path),
                      "/sys/class/drm/card%d/device/mem_info_vram_used", idx);
        if (std::FILE * ufp = std::fopen(used_path, "r")) {
            (void)std::fscanf(ufp, "%llu", &used_bytes);
            std::fclose(ufp);
        }
        const std::uint64_t total_mb = total_bytes / (1024ULL * 1024ULL);
        const std::uint64_t free_bytes = (total_bytes > used_bytes) ? (total_bytes - used_bytes) : 0ULL;
        const std::uint64_t free_mb = free_bytes / (1024ULL * 1024ULL);
        if (total_mb > best_total_mb) {
            best_total_mb = total_mb;
            best_free_mb = free_mb;
        }
    }
    if (best_total_mb > 0) {
        hw.vram_total_mb = static_cast<std::uint32_t>(best_total_mb);
        hw.vram_free_mb = static_cast<std::uint32_t>(best_free_mb);
    }
}
#endif

void refresh_os_memory(HardwareProfile & hw) noexcept {
#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        hw.ram_total_mb = static_cast<std::uint32_t>(mem.ullTotalPhys / (1024ULL * 1024ULL));
        hw.ram_available_mb = static_cast<std::uint32_t>(mem.ullAvailPhys / (1024ULL * 1024ULL));
    }
#elif defined(__APPLE__)
    if (hw.ram_total_mb == 0) {
        uint64_t mem_bytes = 0;
        size_t size = sizeof(mem_bytes);
        if (sysctlbyname("hw.memsize", &mem_bytes, &size, nullptr, 0) == 0) {
            hw.ram_total_mb = static_cast<std::uint32_t>(mem_bytes / (1024ULL * 1024ULL));
        }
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
#elif defined(__linux__)
    probe_linux_mem(hw);
#endif
}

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
    const std::string_view sv(line);
    const std::size_t c1 = sv.find(',');
    const std::size_t c2 = (c1 == std::string_view::npos) ? std::string_view::npos : sv.find(',', c1 + 1);
    if (c1 == std::string_view::npos || c2 == std::string_view::npos) {
        return false;
    }
    std::uint64_t total_mb = 0;
    std::uint64_t free_mb = 0;
    if (!parse_u64_decimal(sv.substr(c1 + 1, c2 - c1 - 1), total_mb) ||
        !parse_u64_decimal(sv.substr(c2 + 1), free_mb) ||
        total_mb == 0) {
        return false;
    }
    hw.cuda_available = true;
    hw.best_device = DeviceKind::Gpu;
    hw.best_backend = "cuda";
    hw.gpu_name = std::string(trim_ws_view(sv.substr(0, c1)));
    hw.vram_total_mb = static_cast<std::uint32_t>(total_mb);
    hw.vram_free_mb = static_cast<std::uint32_t>(free_mb);
    return true;
}

bool probe_vulkan_runtime() {
    static const bool cached = []() -> bool {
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
        static constexpr std::array<const char *, 5> kPaths = {
            "/usr/lib/libvulkan.so.1",
            "/usr/lib/x86_64-linux-gnu/libvulkan.so.1",
            "/usr/lib/aarch64-linux-gnu/libvulkan.so.1",
            "/usr/lib64/libvulkan.so.1",
            "/usr/local/lib/libvulkan.so.1",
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
    }();
    return cached;
}

HardwareProfile probe_hardware_uncached() {
    HardwareProfile hw;
    const unsigned int hc = std::thread::hardware_concurrency();
    hw.cpu_cores = hc > 0 ? static_cast<std::uint32_t>(hc) : 4u;

    refresh_os_memory(hw);

#if defined(__APPLE__)
    hw.metal_available = true;
    hw.best_device = DeviceKind::IGpu;
    hw.best_backend = "metal";
    hw.gpu_name = "Apple Metal";
    hw.vram_total_mb = static_cast<std::uint32_t>((static_cast<std::uint64_t>(hw.ram_total_mb) * 7ULL) / 10ULL);
    hw.vram_free_mb = static_cast<std::uint32_t>((static_cast<std::uint64_t>(hw.ram_available_mb) * 7ULL) / 10ULL);
    return hw;
#else
    const bool has_cuda = probe_nvidia_smi(hw);
    hw.vulkan_available = probe_vulkan_runtime();
    if (!has_cuda && hw.vulkan_available) {
        hw.best_device = DeviceKind::Gpu;
        hw.best_backend = "vulkan";
        hw.gpu_name = "Vulkan GPU";
#ifdef __linux__
        probe_linux_drm_vram(hw);
#endif
    }
    return hw;
#endif
}

}  // namespace

HardwareProfile probe_hardware() {
    using Clock = std::chrono::steady_clock;
    static std::mutex cache_mu;
    static bool initialized = false;
    static HardwareProfile cached_hw;
    static Clock::time_point last_probe{};

    const auto now = Clock::now();
    {
        std::lock_guard lock(cache_mu);
        if (initialized) {
            const auto ttl = cached_hw.cuda_available
                ? std::chrono::seconds(5)
                : std::chrono::seconds(30);
            if ((now - last_probe) < ttl) {
                HardwareProfile out = cached_hw;
                // Keep fast OS RAM availability fresh without spawning external tools.
                refresh_os_memory(out);
#if defined(__APPLE__)
                out.vram_free_mb = static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(out.ram_available_mb) * 7ULL) / 10ULL);
#endif
                return out;
            }
        }
    }

    HardwareProfile fresh = probe_hardware_uncached();
    {
        std::lock_guard lock(cache_mu);
        cached_hw = fresh;
        last_probe = Clock::now();
        initialized = true;
    }
    return fresh;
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
    const auto parent = dir.parent_path();
    std::error_code ec;
    const std::filesystem::path search_dirs[] = {dir, parent / "lib", parent / "_libs"};
    for (const auto & d : search_dirs) {
        if (d.empty() || !std::filesystem::is_directory(d, ec)) continue;
        for (const auto & entry : std::filesystem::directory_iterator(d, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec) && !entry.is_symlink(ec)) continue;
            const std::string name = entry.path().filename().string();
            const std::string_view sv(name);
            const bool is_shared =
                contains_ascii_icase(sv, ".so") ||
                contains_ascii_icase(sv, ".dylib") ||
                contains_ascii_icase(sv, ".dll");
            if (!is_shared || !contains_ascii_icase(sv, "ggml-")) continue;
            if (contains_ascii_icase(sv, "ggml-cuda")) out.cuda = true;
            if (contains_ascii_icase(sv, "ggml-metal")) out.metal = true;
            if (contains_ascii_icase(sv, "ggml-vulkan")) out.vulkan = true;
            if (contains_ascii_icase(sv, "ggml-cpu")) out.cpu = true;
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
        (!cfg.device.has_value() && !use_cuda && !use_metal && !use_vulkan);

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

    // Dynamic KV sharing prevents static ctx/parallel fragmentation when serving multiple slots.
    if (cfg.parallel > 1 && !cfg.kv_unified) {
        cfg.kv_unified = true;
    }

    if (cfg.draft_model.has_value() && !cfg.draft_n_max.has_value()) {
        cfg.draft_n_max = is_cpu ? 4u : 8u;
    }

    if (is_cpu) {
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "0";
        if (!cfg.cache_type_k.has_value()) cfg.cache_type_k = "q8_0";
        if (!cfg.cache_type_v.has_value()) cfg.cache_type_v = "q8_0";
        if (!cfg.flash_attn.has_value()) cfg.flash_attn = "auto";
        if (!cfg.batch_size.has_value()) cfg.batch_size = 512u;
        if (!cfg.ubatch_size.has_value()) cfg.ubatch_size = 256u;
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
        if (!cfg.batch_size.has_value()) cfg.batch_size = 1024u;
        if (!cfg.ubatch_size.has_value()) cfg.ubatch_size = 512u;
    } else if (effective_vram_mb > 0 && model_mb > 0 && (effective_vram_mb >= model_mb + kv_margin_mb * 2u)) {
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "all";
        if (!cfg.batch_size.has_value()) cfg.batch_size = 2048u;
        if (!cfg.ubatch_size.has_value()) cfg.ubatch_size = 1024u;
    } else {
        if (!cfg.cache_type_k.has_value()) cfg.cache_type_k = "q8_0";
        if (!cfg.cache_type_v.has_value()) cfg.cache_type_v = "q8_0";
        if (!cfg.n_gpu_layers.has_value()) cfg.n_gpu_layers = "auto";
        if (!cfg.batch_size.has_value()) cfg.batch_size = 2048u;
        if (!cfg.ubatch_size.has_value()) cfg.ubatch_size = 512u;
    }

    return cfg;
}

}  // namespace assistlexflow
