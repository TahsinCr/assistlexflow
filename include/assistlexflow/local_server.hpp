#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace assistlexflow {

enum class ReasoningMode {
    Auto,
    On,
    Off,
};

enum class ServerBackendMode {
    Auto = 0,
    Cpu = 1,
    Gpu = 2,
    Vulkan = 3,
    Metal = 4,
    Cuda = 5,
};

enum class ServerState {
    Stopped = 0,
    Loading = 1,
    Warm = 2,
    IdleUnloaded = 3,
    Failed = 4,
};

struct ResourceUsage {
    ServerState state = ServerState::Stopped;
    std::uint32_t rss_mb = 0;
    std::uint32_t estimated_vram_mb = 0;
    std::uint32_t vram_budget_mb = 0;
    std::uint32_t active_threads = 0;
    bool vram_budget_is_advisory = true;
    std::uint64_t idle_elapsed_ms = 0;
};

struct LocalServerConfig {
    std::filesystem::path model;
    std::optional<std::filesystem::path> server;
    std::optional<std::filesystem::path> mmproj;
    std::string alias = "local";
    std::optional<std::string> device;
    std::uint16_t port = 8080;
    std::uint32_t context = 65536;
    std::uint32_t parallel = 1;
    std::optional<std::uint32_t> threads;
    ReasoningMode reasoning = ReasoningMode::Auto;
    std::optional<int> oom_score_adj = 900;
    std::optional<std::uint32_t> cache_reuse;
    bool kv_unified = false;
    std::optional<std::string> flash_attn;
    std::optional<double> slot_prompt_similarity;
    std::optional<std::string> spec_type;
    std::optional<std::filesystem::path> draft_model;
    std::optional<std::uint32_t> draft_n_max;
    std::optional<std::string> cache_type_k;
    std::optional<std::string> cache_type_v;
    std::optional<std::string> fit;
    std::optional<std::string> chat_template_kwargs;
    bool auto_scale = false;
    std::optional<std::string> n_gpu_layers;
    std::optional<std::uint32_t> batch_size;
    std::optional<std::uint32_t> ubatch_size;
    bool no_mmap = false;
    bool mlock = false;
    bool no_kv_offload = false;
    std::uint32_t max_vram_mb = 0;     // 0 => auto; advisory/best-effort VRAM budget
    std::uint32_t max_threads = 0;     // 0 => auto; upper bound on CPU threads
    std::int32_t device_index = -1;    // < 0 => auto
    ServerBackendMode backend = ServerBackendMode::Auto;
    std::uint32_t idle_timeout_ms = 0; // 0 => disabled; keep-warm / auto-unload timeout
    bool auto_provision_server = false;
    std::vector<std::string> extra_args;

    [[nodiscard]] std::filesystem::path resolve_server_binary() const;
    [[nodiscard]] std::vector<std::string> build_command() const;
    [[nodiscard]] static std::vector<std::pair<std::string, std::string>> filtered_environment();
    [[nodiscard]] static std::uint16_t allocate_ephemeral_loopback_port();
};

class LocalServerProcess {
public:
    explicit LocalServerProcess(LocalServerConfig config);
    ~LocalServerProcess();

    LocalServerProcess(const LocalServerProcess &) = delete;
    LocalServerProcess & operator=(const LocalServerProcess &) = delete;

    void start(std::optional<std::filesystem::path> log_file = std::nullopt);
    bool wait_ready(std::uint32_t timeout_ms = 300000);
    int wait_exit();
    void stop(std::uint32_t graceful_timeout_ms = 10000);
    void unload(std::uint32_t graceful_timeout_ms = 10000);
    bool ensure_loaded(std::uint32_t timeout_ms = 300000);
    bool switch_model(LocalServerConfig new_config, std::uint32_t timeout_ms = 300000);
    void touch_activity() noexcept;

    [[nodiscard]] bool is_running();
    [[nodiscard]] ServerState state() noexcept;
    [[nodiscard]] ResourceUsage resource_usage();
    [[nodiscard]] std::uint16_t port() const noexcept { std::lock_guard lock(mu_); return config_.port; }
    [[nodiscard]] std::intptr_t native_pid() const noexcept { std::lock_guard lock(mu_); return handle_; }
    [[nodiscard]] std::string base_url() const;
    [[nodiscard]] std::string active_backend() const;
    [[nodiscard]] std::string last_error_text() const;

private:
    void prepare_for_start();
    void start_watchdog();
    void stop_watchdog();
    std::uint64_t now_ms() const noexcept;
    std::uint64_t estimate_model_vram_mb() const;

    LocalServerConfig config_;
    std::optional<std::filesystem::path> last_log_file_;
    mutable std::recursive_mutex mu_;
    std::intptr_t handle_ = -1;
    std::intptr_t job_handle_ = 0;
    std::optional<int> exit_code_;
    std::atomic<int> state_{static_cast<int>(ServerState::Stopped)};
    std::atomic<std::uint64_t> last_activity_ms_{0};
    std::atomic<bool> watchdog_stop_{false};
    std::mutex watchdog_mu_;
    std::condition_variable watchdog_cv_;
    std::thread watchdog_;
    std::uint64_t cached_estimated_vram_mb_ = 0;
    bool vram_estimate_valid_ = false;
    std::string active_backend_;
    std::string last_error_text_;
};

}  // namespace assistlexflow
