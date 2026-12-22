#pragma once

#include "assistlexflow/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace assistlexflow {

class RelayServer {
public:
    explicit RelayServer(RelayConfig config);
    ~RelayServer();

    RelayServer(const RelayServer &) = delete;
    RelayServer & operator=(const RelayServer &) = delete;

    // Starts listening on 127.0.0.1 in a background accept thread.
    void start();
    void stop();

    // Blocks until stop() is called from another thread or signal handler.
    void serve_forever();

    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] std::uint16_t port() const noexcept;
    [[nodiscard]] std::string base_url() const;
    [[nodiscard]] RelayStatsSnapshot stats() const noexcept;
    void set_activity_callback(std::function<void()> cb);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace assistlexflow
