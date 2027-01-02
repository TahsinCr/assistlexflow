#include "assistlexflow/local_server.hpp"
#include "assistlexflow/model_manager.hpp"

#include "assistlexflow/client.hpp"
#include "assistlexflow/system.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <psapi.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif
extern char ** environ;
#endif

namespace assistlexflow {
namespace {

std::string to_lower(std::string s) {
    for (char & ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::optional<std::filesystem::path> find_in_path(const std::string & binary_name) {
    const char * path_env = std::getenv("PATH");
    if (!path_env) return std::nullopt;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    std::string_view sv(path_env);
    std::size_t start = 0;
    while (start <= sv.size()) {
        const std::size_t end = sv.find(sep, start);
        const std::string_view dir =
            (end == std::string_view::npos) ? sv.substr(start) : sv.substr(start, end - start);
        if (!dir.empty()) {
            std::filesystem::path candidate = std::filesystem::path(dir) / binary_name;
            std::error_code ec;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return std::filesystem::weakly_canonical(candidate, ec);
            }
        }
        if (end == std::string_view::npos) break;
        start = end + 1;
    }
    return std::nullopt;
}

std::string resolve_active_backend_label(const LocalServerConfig & cfg) {
    if (cfg.device.has_value() && !cfg.device->empty()) {
        const std::string dev = to_lower(*cfg.device);
        if (dev == "none" || dev == "cpu") return "cpu";
        if (dev.rfind("cuda", 0) == 0) return "cuda";
        if (dev.rfind("mtl", 0) == 0 || dev.rfind("metal", 0) == 0) return "metal";
        if (dev.rfind("vulkan", 0) == 0 || dev.rfind("vk", 0) == 0) return "vulkan";
        if (dev.rfind("rocm", 0) == 0 || dev.rfind("hip", 0) == 0) return "rocm";
        if (dev.rfind("sycl", 0) == 0) return "sycl";
        return dev;
    }
    if (cfg.n_gpu_layers.has_value() && *cfg.n_gpu_layers == "0") {
        return "cpu";
    }
    switch (cfg.backend) {
        case ServerBackendMode::Cpu: return "cpu";
        case ServerBackendMode::Cuda: return "cuda";
        case ServerBackendMode::Metal: return "metal";
        case ServerBackendMode::Vulkan: return "vulkan";
        case ServerBackendMode::Gpu: return "gpu";
        case ServerBackendMode::Auto:
        default: return "auto";
    }
}

}  // namespace

std::uint16_t LocalServerConfig::allocate_ephemeral_loopback_port() {
#ifndef _WIN32
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        throw std::runtime_error("failed to create socket for ephemeral port allocation");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        throw std::runtime_error("failed to bind ephemeral loopback socket");
    }
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
        ::close(fd);
        throw std::runtime_error("getsockname failed for ephemeral socket");
    }
    const std::uint16_t port = ntohs(addr.sin_port);
    ::close(fd);
    if (port == 0) {
        throw std::runtime_error("ephemeral port allocation returned 0");
    }
    return port;
#else
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        throw std::runtime_error("WSAStartup failed for ephemeral port allocation");
    }
    const SOCKET fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET) {
        WSACleanup();
        throw std::runtime_error("failed to create socket for ephemeral port allocation");
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        ::closesocket(fd);
        WSACleanup();
        throw std::runtime_error("failed to bind ephemeral loopback socket");
    }
    int len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
        ::closesocket(fd);
        WSACleanup();
        throw std::runtime_error("getsockname failed for ephemeral socket");
    }
    const std::uint16_t port = ntohs(addr.sin_port);
    ::closesocket(fd);
    WSACleanup();
    if (port == 0) {
        throw std::runtime_error("ephemeral port allocation returned 0");
    }
    return port;
#endif
}

std::filesystem::path LocalServerConfig::resolve_server_binary() const {
    if (server.has_value()) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(*server, ec)) {
            throw std::invalid_argument("explicit llama-server binary does not exist");
        }
        return std::filesystem::weakly_canonical(*server, ec);
    }

#ifdef _WIN32
    const std::string bin_name = "llama-server.exe";
#else
    const std::string bin_name = "llama-server";
#endif
    static constexpr std::array<const char *, 4> kProfiles = {"cuda", "metal", "vulkan", "cpu"};
    std::vector<const char *> order;
    const std::string dev_lower = device ? to_lower(*device) : std::string{};
    const char * preferred = nullptr;
    if (dev_lower == "none") {
        preferred = "cpu";
    } else if (!dev_lower.empty()) {
        for (const char * p : kProfiles) {
            if (dev_lower.rfind(p, 0) == 0) {
                preferred = p;
                break;
            }
        }
    }
    if (preferred) order.push_back(preferred);
    for (const char * p : kProfiles) {
        if (p != preferred) order.push_back(p);
    }

    for (const char * profile : order) {
        std::filesystem::path candidate = std::filesystem::path("build") / profile / "bin" / bin_name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return std::filesystem::weakly_canonical(candidate, ec);
        }
    }

    {
        std::error_code ec;
        const auto rt_bin = default_runtime_dir() / "bin" / bin_name;
        if (std::filesystem::is_regular_file(rt_bin, ec)) {
            return std::filesystem::weakly_canonical(rt_bin, ec);
        }
    }

    if (auto installed = find_in_path(bin_name)) {
        return *installed;
    }
    throw std::runtime_error("llama-server not found; build a CMake preset or pass --server");
}

std::vector<std::string> LocalServerConfig::build_command() const {
    if (port == 0) {
        throw std::invalid_argument("port must be between 1 and 65535");
    }
    if (context == 0 || parallel == 0 || (threads.has_value() && *threads == 0)) {
        throw std::invalid_argument("context, parallel, and threads must be positive");
    }
    if (alias.empty() || alias.find(',') != std::string::npos ||
        std::all_of(alias.begin(), alias.end(), [](unsigned char c) { return std::isspace(c); })) {
        throw std::invalid_argument("alias must be a single nonempty model name");
    }

    std::error_code ec;
    if (!std::filesystem::is_regular_file(model, ec)) {
        throw std::invalid_argument("model must be an existing GGUF file");
    }
    const auto resolved_model = std::filesystem::weakly_canonical(model, ec);
    const auto resolved_server = resolve_server_binary();

    const char * reasoning_str = "auto";
    if (reasoning == ReasoningMode::On) reasoning_str = "on";
    if (reasoning == ReasoningMode::Off) reasoning_str = "off";

    std::vector<std::string> cmd = {
        resolved_server.string(),
        "--model", resolved_model.string(),
        "--alias", alias,
        "--host", "127.0.0.1",
        "--port", std::to_string(port),
        "--ctx-size", std::to_string(context),
        "--parallel", std::to_string(parallel),
        "--jinja",
        "--reasoning", reasoning_str,
    };

    if (device.has_value() && !device->empty()) {
        cmd.emplace_back("--device");
        cmd.emplace_back(*device);
    }
    cmd.emplace_back("--n-gpu-layers");
    if (n_gpu_layers.has_value() && !n_gpu_layers->empty()) {
        cmd.emplace_back(*n_gpu_layers);
    } else {
        cmd.emplace_back((device.has_value() && *device == "none") ? "0" : "auto");
    }

    if (threads.has_value()) {
        cmd.emplace_back("--threads");
        cmd.emplace_back(std::to_string(*threads));
    }
    if (cache_reuse.has_value()) {
        cmd.emplace_back("--cache-reuse");
        cmd.emplace_back(std::to_string(*cache_reuse));
    }
    if (kv_unified) {
        cmd.emplace_back("--kv-unified");
    }
    if (flash_attn.has_value() && !flash_attn->empty()) {
        cmd.emplace_back("--flash-attn");
        cmd.emplace_back(*flash_attn);
    }
    if (slot_prompt_similarity.has_value()) {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << *slot_prompt_similarity;
        cmd.emplace_back("--slot-prompt-similarity");
        cmd.emplace_back(oss.str());
    }
    if (spec_type.has_value() && !spec_type->empty()) {
        cmd.emplace_back("--spec-type");
        cmd.emplace_back(*spec_type);
    }
    if (draft_n_max.has_value()) {
        cmd.emplace_back("--spec-draft-n-max");
        cmd.emplace_back(std::to_string(*draft_n_max));
    }
    if (draft_model.has_value()) {
        if (!std::filesystem::is_regular_file(*draft_model, ec)) {
            throw std::invalid_argument("draft_model must be an existing GGUF file");
        }
        cmd.emplace_back("--spec-draft-model");
        cmd.emplace_back(std::filesystem::weakly_canonical(*draft_model, ec).string());
        if (device.has_value() && !device->empty()) {
            cmd.emplace_back("--spec-draft-device");
            cmd.emplace_back(*device);
            cmd.emplace_back("--spec-draft-ngl");
            cmd.emplace_back((*device == "none") ? "0" : "all");
        }
    }
    if (cache_type_k.has_value() && !cache_type_k->empty()) {
        cmd.emplace_back("-ctk");
        cmd.emplace_back(*cache_type_k);
    }
    if (cache_type_v.has_value() && !cache_type_v->empty()) {
        cmd.emplace_back("-ctv");
        cmd.emplace_back(*cache_type_v);
    }
    if (fit.has_value() && !fit->empty()) {
        cmd.emplace_back("--fit");
        cmd.emplace_back(*fit);
    }
    if (chat_template_kwargs.has_value() && !chat_template_kwargs->empty()) {
        cmd.emplace_back("--chat-template-kwargs");
        cmd.emplace_back(*chat_template_kwargs);
    }
    if (batch_size.has_value()) {
        cmd.emplace_back("-b");
        cmd.emplace_back(std::to_string(*batch_size));
    }
    if (ubatch_size.has_value()) {
        cmd.emplace_back("-ub");
        cmd.emplace_back(std::to_string(*ubatch_size));
    }
    if (no_mmap) {
        cmd.emplace_back("--no-mmap");
    }
    if (mlock) {
        cmd.emplace_back("--mlock");
    }
    if (no_kv_offload) {
        cmd.emplace_back("--no-kv-offload");
    }
    for (const auto & extra : extra_args) {
        if (!extra.empty()) {
            cmd.emplace_back(extra);
        }
    }
    if (mmproj.has_value()) {
        if (!std::filesystem::is_regular_file(*mmproj, ec)) {
            throw std::invalid_argument("mmproj must be an existing GGUF file");
        }
        cmd.emplace_back("--mmproj");
        cmd.emplace_back(std::filesystem::weakly_canonical(*mmproj, ec).string());
        if (device.has_value() && *device == "none") {
            cmd.emplace_back("--no-mmproj-offload");
        }
    }
    return cmd;
}

std::vector<std::pair<std::string, std::string>> LocalServerConfig::filtered_environment() {
    std::vector<std::pair<std::string, std::string>> env;
#ifndef _WIN32
    if (environ) {
        for (char ** cur = environ; *cur != nullptr; ++cur) {
            std::string_view entry(*cur);
            const std::size_t eq = entry.find('=');
            if (eq == std::string_view::npos) continue;
            const std::string_view key = entry.substr(0, eq);
            if (key.rfind("LLAMA_ARG_", 0) == 0) continue;
            env.emplace_back(std::string(key), std::string(entry.substr(eq + 1)));
        }
    }
#else
    if (LPCH raw_env = GetEnvironmentStringsA()) {
        for (const char * p = raw_env; *p != '\0';) {
            std::string_view entry(p);
            p += entry.size() + 1;
            const std::size_t eq = entry.find('=');
            if (eq == std::string_view::npos || eq == 0) continue;
            const std::string_view key = entry.substr(0, eq);
            if (key.rfind("LLAMA_ARG_", 0) == 0) continue;
            env.emplace_back(std::string(key), std::string(entry.substr(eq + 1)));
        }
        FreeEnvironmentStringsA(raw_env);
    }
#endif
    return env;
}

LocalServerProcess::LocalServerProcess(LocalServerConfig config)
    : config_(std::move(config)),
      active_backend_(resolve_active_backend_label(config_)) {}

LocalServerProcess::~LocalServerProcess() {
    stop_watchdog();
    if (is_running()) {
        stop(3000);
    }
}

std::uint64_t LocalServerProcess::now_ms() const noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

void LocalServerProcess::touch_activity() noexcept {
    last_activity_ms_.store(now_ms(), std::memory_order_relaxed);
}

ServerState LocalServerProcess::state() noexcept {
    std::lock_guard lifecycle(mu_);
    const auto st = static_cast<ServerState>(state_.load(std::memory_order_acquire));
    if ((st == ServerState::Warm || st == ServerState::Loading) && !is_running()) {
        return ServerState::Failed;
    }
    return st;
}

std::string LocalServerProcess::last_error_text() const {
    std::lock_guard lifecycle(mu_);
    return last_error_text_;
}

std::uint64_t LocalServerProcess::estimate_model_vram_mb() const {
    std::uint64_t bytes = 0;
    std::error_code ec;
    if (!config_.model.empty() && std::filesystem::is_regular_file(config_.model, ec)) {
        bytes += std::filesystem::file_size(config_.model, ec);
    }
    if (config_.draft_model.has_value() && std::filesystem::is_regular_file(*config_.draft_model, ec)) {
        bytes += std::filesystem::file_size(*config_.draft_model, ec);
    }
    if (config_.n_gpu_layers.has_value() && *config_.n_gpu_layers == "0") {
        return 0;
    }
    const std::uint64_t mb = bytes / (1024ULL * 1024ULL);
    return (mb * 115ULL) / 100ULL;
}

void LocalServerProcess::start_watchdog() {
    stop_watchdog();
    if (config_.idle_timeout_ms == 0) return;
    {
        std::lock_guard wlock(watchdog_mu_);
        watchdog_stop_.store(false, std::memory_order_release);
    }
    touch_activity();
    const std::uint32_t idle_timeout = config_.idle_timeout_ms;
    watchdog_ = std::thread([this, idle_timeout]() {
        while (true) {
            std::uint64_t wait_ms = 50;
            {
                // stop_watchdog can join us while the lifecycle lock is held.
                std::unique_lock lock(mu_, std::try_to_lock);
                if (watchdog_stop_.load(std::memory_order_acquire)) break;
                if (lock) {
                    if (state_.load(std::memory_order_acquire) == static_cast<int>(ServerState::Warm)) {
                        const std::uint64_t last = last_activity_ms_.load(std::memory_order_relaxed);
                        const std::uint64_t cur = now_ms();
                        const std::uint64_t elapsed = (cur >= last) ? (cur - last) : 0;
                        if (elapsed >= idle_timeout) {
                            unload(5000);
                            wait_ms = idle_timeout;
                        } else {
                            // touch_activity() only moves the deadline forward, so sleeping until
                            // the current deadline wakes precisely on expiration with zero polling churn.
                            wait_ms = std::max<std::uint64_t>(1, idle_timeout - elapsed);
                        }
                    } else {
                        wait_ms = std::min<std::uint64_t>(idle_timeout, 250);
                    }
                } else {
                    wait_ms = 10;
                }
            }
            std::unique_lock wlock(watchdog_mu_);
            if (watchdog_cv_.wait_for(wlock, std::chrono::milliseconds(wait_ms), [this]() {
                    return watchdog_stop_.load(std::memory_order_acquire);
                })) {
                break;
            }
        }
    });
}

void LocalServerProcess::stop_watchdog() {
    {
        std::lock_guard wlock(watchdog_mu_);
        watchdog_stop_.store(true, std::memory_order_release);
    }
    watchdog_cv_.notify_all();
    if (watchdog_.joinable() && watchdog_.get_id() != std::this_thread::get_id()) {
        watchdog_.join();
    }
}

void LocalServerProcess::unload(std::uint32_t graceful_timeout_ms) {
    std::lock_guard lifecycle(mu_);
    if (handle_ > 0) stop(graceful_timeout_ms);
    state_.store(static_cast<int>(ServerState::IdleUnloaded), std::memory_order_release);
}

bool LocalServerProcess::ensure_loaded(std::uint32_t timeout_ms) {
    std::lock_guard lifecycle(mu_);
    touch_activity();
    if (is_running() && state_.load(std::memory_order_acquire) == static_cast<int>(ServerState::Warm)) {
        return true;
    }
    if (!is_running()) {
        start(last_log_file_);
    }
    return wait_ready(timeout_ms);
}

bool LocalServerProcess::switch_model(LocalServerConfig new_config, std::uint32_t timeout_ms) {
    std::lock_guard lifecycle(mu_);
    stop_watchdog();
    stop(5000);
    config_ = std::move(new_config);
    active_backend_ = resolve_active_backend_label(config_);
    vram_estimate_valid_ = false;
    start(last_log_file_);
    return wait_ready(timeout_ms);
}

ResourceUsage LocalServerProcess::resource_usage() {
    std::lock_guard lifecycle(mu_);
    ResourceUsage u;
    u.state = state();
    u.vram_budget_mb = config_.max_vram_mb;
    u.active_threads = config_.threads.value_or(0);
    u.vram_budget_is_advisory = true;
    const std::uint64_t last = last_activity_ms_.load(std::memory_order_relaxed);
    const std::uint64_t cur = now_ms();
    u.idle_elapsed_ms = (last > 0 && cur >= last) ? (cur - last) : 0;

    if (handle_ > 0 && is_running()) {
        if (!vram_estimate_valid_) {
            cached_estimated_vram_mb_ = estimate_model_vram_mb();
            vram_estimate_valid_ = true;
        }
        u.estimated_vram_mb = static_cast<std::uint32_t>(cached_estimated_vram_mb_);
#if defined(_WIN32)
        using GetProcMemFn = BOOL(WINAPI *)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
        static const GetProcMemFn get_mem_info = []() -> GetProcMemFn {
            if (HMODULE k32 = GetModuleHandleA("kernel32.dll")) {
                return reinterpret_cast<GetProcMemFn>(
                    GetProcAddress(k32, "K32GetProcessMemoryInfo"));
            }
            return nullptr;
        }();
        if (get_mem_info) {
            PROCESS_MEMORY_COUNTERS pmc{};
            pmc.cb = sizeof(pmc);
            if (get_mem_info(reinterpret_cast<HANDLE>(handle_), &pmc, sizeof(pmc))) {
                u.rss_mb = static_cast<std::uint32_t>(pmc.WorkingSetSize / (1024ULL * 1024ULL));
            }
        }
#elif defined(__APPLE__)
        proc_taskinfo ti{};
        const int sz = proc_pidinfo(
            static_cast<int>(handle_), PROC_PIDTASKINFO, 0, &ti, static_cast<int>(sizeof(ti)));
        if (sz == static_cast<int>(sizeof(ti))) {
            u.rss_mb = static_cast<std::uint32_t>(ti.pti_resident_size / (1024ULL * 1024ULL));
        }
#else
        bool got_rss = false;
        char statm_path[64]{};
        std::snprintf(statm_path, sizeof(statm_path), "/proc/%lld/statm",
                      static_cast<long long>(handle_));
        const int fd = ::open(statm_path, O_RDONLY);
        if (fd >= 0) {
            char buf[128]{};
            const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
            ::close(fd);
            if (n > 0) {
                buf[n] = '\0';
                unsigned long long total_pages = 0;
                unsigned long long rss_pages = 0;
                if (std::sscanf(buf, "%llu %llu", &total_pages, &rss_pages) == 2) {
                    static const std::uint64_t page_bytes = []() -> std::uint64_t {
                        const long ps = ::sysconf(_SC_PAGESIZE);
                        return ps > 0 ? static_cast<std::uint64_t>(ps) : 4096ULL;
                    }();
                    u.rss_mb = static_cast<std::uint32_t>(
                        (static_cast<std::uint64_t>(rss_pages) * page_bytes) / (1024ULL * 1024ULL));
                    got_rss = true;
                }
            }
        }
        if (!got_rss) {
            char status_path[64]{};
            std::snprintf(status_path, sizeof(status_path), "/proc/%lld/status",
                          static_cast<long long>(handle_));
            if (FILE * fp = std::fopen(status_path, "r")) {
                char line[256]{};
                while (std::fgets(line, sizeof(line), fp)) {
                    unsigned long kb = 0;
                    if (std::sscanf(line, "VmRSS: %lu kB", &kb) == 1) {
                        u.rss_mb = static_cast<std::uint32_t>(kb / 1024UL);
                        break;
                    }
                }
                std::fclose(fp);
            }
        }
#endif
    }
    return u;
}

std::string LocalServerProcess::base_url() const {
    std::lock_guard lifecycle(mu_);
    return "http://127.0.0.1:" + std::to_string(config_.port) + "/v1";
}

std::string LocalServerProcess::active_backend() const {
    std::lock_guard lifecycle(mu_);
    return active_backend_;
}

void LocalServerProcess::prepare_for_start() {
    if (config_.auto_provision_server && !config_.server.has_value()) {
        try {
            (void)config_.resolve_server_binary();
        } catch (const std::exception &) {
            const auto res = ensure_llama_server_runtime();
            if (!res.ok()) {
                throw std::runtime_error(
                    "failed to auto-provision llama-server: " + res.message);
            }
            config_.server = res.path;
        }
    }
    if (config_.auto_scale) {
        config_ = plan_server_config(probe_hardware(), std::move(config_));
    }
    active_backend_ = resolve_active_backend_label(config_);
    if (config_.port == 0) {
        config_.port = LocalServerConfig::allocate_ephemeral_loopback_port();
    }
}

#ifndef _WIN32

void LocalServerProcess::start(std::optional<std::filesystem::path> log_file) {
    std::lock_guard lifecycle(mu_);
    if (handle_ > 0) {
        throw std::runtime_error("llama-server process already started");
    }
    prepare_for_start();
    const auto cmd = config_.build_command();
    const auto env_pairs = LocalServerConfig::filtered_environment();

    char oom_buf[16]{};
    std::size_t oom_len = 0;
    if (config_.oom_score_adj.has_value()) {
        const int n = std::snprintf(oom_buf, sizeof(oom_buf), "%d\n", *config_.oom_score_adj);
        if (n > 0 && static_cast<std::size_t>(n) < sizeof(oom_buf)) {
            oom_len = static_cast<std::size_t>(n);
        }
    }

    int log_fd = -1;
    if (log_file.has_value()) {
        if (log_file->has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(log_file->parent_path(), ec);
        }
        log_fd = ::open(log_file->c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (log_fd < 0) {
            throw std::runtime_error("failed to open llama-server log file");
        }
    }

    // Prepare execve argv/envp in the parent BEFORE fork() so the child executes
    // only async-signal-safe syscalls without touching the heap allocator lock.
    std::vector<std::string> env_strings;
    env_strings.reserve(env_pairs.size());
    for (const auto & [k, v] : env_pairs) {
        std::string item;
        item.reserve(k.size() + 1 + v.size());
        item.append(k);
        item.push_back('=');
        item.append(v);
        env_strings.push_back(std::move(item));
    }
    std::vector<char *> argv_ptrs;
    argv_ptrs.reserve(cmd.size() + 1);
    for (const auto & arg : cmd) {
        argv_ptrs.push_back(const_cast<char *>(arg.c_str()));
    }
    argv_ptrs.push_back(nullptr);

    std::vector<char *> env_ptrs;
    env_ptrs.reserve(env_strings.size() + 1);
    for (auto & e : env_strings) {
        env_ptrs.push_back(e.data());
    }
    env_ptrs.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) {
        if (log_fd >= 0) ::close(log_fd);
        throw std::runtime_error("fork failed when launching llama-server");
    }

    if (pid == 0) {
        (void)::setsid();
        if (oom_len > 0) {
            const int oom_fd = ::open("/proc/self/oom_score_adj", O_WRONLY);
            if (oom_fd >= 0) {
                (void)::write(oom_fd, oom_buf, oom_len);
                ::close(oom_fd);
            }
        }
        if (log_fd >= 0) {
            ::dup2(log_fd, STDOUT_FILENO);
            ::dup2(log_fd, STDERR_FILENO);
            ::close(log_fd);
        }
        ::execve(argv_ptrs[0], argv_ptrs.data(), env_ptrs.data());
        ::_exit(127);
    }

    if (log_fd >= 0) ::close(log_fd);
    handle_ = static_cast<std::intptr_t>(pid);
    last_log_file_ = log_file;
    exit_code_.reset();
    cached_estimated_vram_mb_ = estimate_model_vram_mb();
    vram_estimate_valid_ = true;
    state_.store(static_cast<int>(ServerState::Loading), std::memory_order_release);
    touch_activity();
}

bool LocalServerProcess::is_running() {
    std::lock_guard lifecycle(mu_);
    if (handle_ <= 0) return false;
    int status = 0;
    const pid_t res = ::waitpid(static_cast<pid_t>(handle_), &status, WNOHANG);
    if (res == 0) return true;
    if (res > 0) {
        if (WIFEXITED(status)) {
            exit_code_ = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            exit_code_ = 128 + WTERMSIG(status);
        } else {
            exit_code_ = 1;
        }
        handle_ = -1;
    }
    return false;
}

int LocalServerProcess::wait_exit() {
    std::unique_lock lifecycle(mu_);
    // A warm server may be reaped by its idle watchdog while the CLI waits.
    while (watchdog_.joinable() && watchdog_.get_id() != std::this_thread::get_id() && is_running()) {
        lifecycle.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        lifecycle.lock();
    }
    if (handle_ <= 0) {
        return exit_code_.value_or(0);
    }
    int status = 0;
    while (::waitpid(static_cast<pid_t>(handle_), &status, 0) < 0) {
        if (errno == EINTR) continue;
        handle_ = -1;
        return 1;
    }
    handle_ = -1;
    if (WIFEXITED(status)) {
        exit_code_ = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        exit_code_ = 128 + WTERMSIG(status);
    } else {
        exit_code_ = 1;
    }
    return *exit_code_;
}

void LocalServerProcess::stop(std::uint32_t graceful_timeout_ms) {
    std::lock_guard lifecycle(mu_);
    if (watchdog_.get_id() != std::this_thread::get_id()) {
        stop_watchdog();
    }
    if (handle_ <= 0) {
        if (state_.load(std::memory_order_acquire) != static_cast<int>(ServerState::IdleUnloaded)) {
            state_.store(static_cast<int>(ServerState::Stopped), std::memory_order_release);
        }
        return;
    }
    const pid_t pid = static_cast<pid_t>(handle_);
    if (::kill(-pid, SIGTERM) != 0) {
        (void)::kill(pid, SIGTERM);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(graceful_timeout_ms);
    int poll_ms = 2;
    while (std::chrono::steady_clock::now() < deadline) {
        if (!is_running()) {
            state_.store(static_cast<int>(ServerState::Stopped), std::memory_order_release);
            return;
        }
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (rem <= 0) break;
        std::this_thread::sleep_for(
            std::chrono::milliseconds(std::min<long long>(poll_ms, rem)));
        if (poll_ms < 20) poll_ms = std::min(20, poll_ms * 2);
    }
    if (is_running()) {
        (void)::kill(-pid, SIGKILL);
        (void)::kill(pid, SIGKILL);
        wait_exit();
    }
    state_.store(static_cast<int>(ServerState::Stopped), std::memory_order_release);
}

#else

namespace {

std::string quote_windows_arg(const std::string & arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string::npos) {
        return arg;
    }
    std::string out = "\"";
    for (std::size_t i = 0; i < arg.size(); ++i) {
        std::size_t bs = 0;
        while (i < arg.size() && arg[i] == '\\') {
            ++bs;
            ++i;
        }
        if (i == arg.size()) {
            out.append(bs * 2, '\\');
            break;
        }
        if (arg[i] == '"') {
            out.append(bs * 2 + 1, '\\');
            out.push_back('"');
        } else {
            out.append(bs, '\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace

void LocalServerProcess::start(std::optional<std::filesystem::path> log_file) {
    std::lock_guard lifecycle(mu_);
    if (handle_ > 0) {
        throw std::runtime_error("llama-server process already started");
    }
    prepare_for_start();
    const auto cmd = config_.build_command();
    const auto env_pairs = LocalServerConfig::filtered_environment();

    std::string cmd_line;
    for (std::size_t i = 0; i < cmd.size(); ++i) {
        if (i > 0) cmd_line.push_back(' ');
        cmd_line += quote_windows_arg(cmd[i]);
    }
    std::string env_block;
    for (const auto & [k, v] : env_pairs) {
        env_block += k + "=" + v;
        env_block.push_back('\0');
    }
    env_block.push_back('\0');

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE log_h = INVALID_HANDLE_VALUE;
    if (log_file.has_value()) {
        if (log_file->has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(log_file->parent_path(), ec);
        }
        log_h = CreateFileA(
            log_file->string().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (log_h == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("failed to open llama-server log file");
        }
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    if (log_h != INVALID_HANDLE_VALUE) {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdOutput = log_h;
        si.hStdError = log_h;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }

    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(
            cmd[0].c_str(), cmd_line.data(), nullptr, nullptr,
            log_h != INVALID_HANDLE_VALUE ? TRUE : FALSE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED,
            env_block.data(), nullptr, &si, &pi)) {
        if (log_h != INVALID_HANDLE_VALUE) CloseHandle(log_h);
        throw std::runtime_error("CreateProcessA failed when launching llama-server");
    }
    if (log_h != INVALID_HANDLE_VALUE) {
        CloseHandle(log_h);
    }

    HANDLE job = CreateJobObjectA(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
        AssignProcessToJobObject(job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    handle_ = reinterpret_cast<std::intptr_t>(pi.hProcess);
    job_handle_ = reinterpret_cast<std::intptr_t>(job);
    last_log_file_ = log_file;
    exit_code_.reset();
    cached_estimated_vram_mb_ = estimate_model_vram_mb();
    vram_estimate_valid_ = true;
    state_.store(static_cast<int>(ServerState::Loading), std::memory_order_release);
    touch_activity();
}

bool LocalServerProcess::is_running() {
    std::lock_guard lifecycle(mu_);
    if (handle_ <= 0) return false;
    HANDLE proc = reinterpret_cast<HANDLE>(handle_);
    const DWORD wait = WaitForSingleObject(proc, 0);
    if (wait == WAIT_TIMEOUT) return true;
    DWORD code = 0;
    GetExitCodeProcess(proc, &code);
    exit_code_ = static_cast<int>(code);
    CloseHandle(proc);
    if (job_handle_ != 0) {
        CloseHandle(reinterpret_cast<HANDLE>(job_handle_));
        job_handle_ = 0;
    }
    handle_ = -1;
    return false;
}

int LocalServerProcess::wait_exit() {
    std::unique_lock lifecycle(mu_);
    // A warm server may be reaped by its idle watchdog while the CLI waits.
    while (watchdog_.joinable() && watchdog_.get_id() != std::this_thread::get_id() && is_running()) {
        lifecycle.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        lifecycle.lock();
    }
    if (handle_ <= 0) {
        return exit_code_.value_or(0);
    }
    HANDLE proc = reinterpret_cast<HANDLE>(handle_);
    WaitForSingleObject(proc, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(proc, &code);
    exit_code_ = static_cast<int>(code);
    CloseHandle(proc);
    if (job_handle_ != 0) {
        CloseHandle(reinterpret_cast<HANDLE>(job_handle_));
        job_handle_ = 0;
    }
    handle_ = -1;
    return *exit_code_;
}

void LocalServerProcess::stop(std::uint32_t) {
    std::lock_guard lifecycle(mu_);
    if (watchdog_.get_id() != std::this_thread::get_id()) {
        stop_watchdog();
    }
    if (handle_ <= 0) {
        if (state_.load(std::memory_order_acquire) != static_cast<int>(ServerState::IdleUnloaded)) {
            state_.store(static_cast<int>(ServerState::Stopped), std::memory_order_release);
        }
        return;
    }
    HANDLE proc = reinterpret_cast<HANDLE>(handle_);
    TerminateProcess(proc, 0);
    wait_exit();
    state_.store(static_cast<int>(ServerState::Stopped), std::memory_order_release);
}

#endif

bool LocalServerProcess::wait_ready(std::uint32_t timeout_ms) {
    std::lock_guard lifecycle(mu_);
    ChatEndpoint client("http://127.0.0.1:" + std::to_string(config_.port) + "/v1", std::nullopt, 500);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    static constexpr std::array<std::uint32_t, 6> kBackoffMs = {10, 15, 25, 40, 60, 80};
    std::size_t backoff_idx = 0;
    while (true) {
        if (!is_running()) {
            state_.store(static_cast<int>(ServerState::Failed), std::memory_order_release);
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            break;
        }
        const auto rem_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        const std::uint32_t probe_timeout = static_cast<std::uint32_t>(
            std::clamp<std::uint64_t>(rem_ms, 50u, 500u));
        if (client.health(probe_timeout)) {
            state_.store(static_cast<int>(ServerState::Warm), std::memory_order_release);
            touch_activity();
            start_watchdog();
            return true;
        }
        const auto after_probe = std::chrono::steady_clock::now();
        if (after_probe >= deadline) {
            break;
        }
        const auto rem_after = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - after_probe).count());
        const std::uint64_t sleep_ms = std::min<std::uint64_t>(kBackoffMs[backoff_idx], rem_after);
        if (backoff_idx + 1 < kBackoffMs.size()) {
            ++backoff_idx;
        }
        if (sleep_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
        }
    }
    state_.store(static_cast<int>(ServerState::Failed), std::memory_order_release);
    last_error_text_ = "timed out waiting for llama-server readiness";
    return false;
}

}  // namespace assistlexflow
