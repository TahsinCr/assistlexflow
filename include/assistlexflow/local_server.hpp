#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace assistlexflow {

enum class ReasoningMode {
    Auto,
    On,
    Off,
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

    [[nodiscard]] bool is_running();
    [[nodiscard]] std::uint16_t port() const noexcept { return config_.port; }
    [[nodiscard]] std::intptr_t native_pid() const noexcept { return handle_; }
    [[nodiscard]] std::string base_url() const;

private:
    LocalServerConfig config_;
    std::intptr_t handle_ = -1;
    std::intptr_t job_handle_ = 0;
    std::optional<int> exit_code_;
};

}  // namespace assistlexflow
