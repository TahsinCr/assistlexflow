#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assistlexflow {

struct ChatResponse {
    int status = 0;
    std::string body;
    std::optional<std::string> saved_bytes_header;
    std::optional<std::string> opt_us_header;
};

using HeaderList = std::vector<std::pair<std::string, std::string>>;

class ChatEndpoint {
public:
    explicit ChatEndpoint(
        std::string base_url,
        std::optional<std::string> api_key = std::nullopt,
        std::uint32_t timeout_ms = 120000
    );
    ~ChatEndpoint();

    ChatEndpoint(const ChatEndpoint &) = delete;
    ChatEndpoint & operator=(const ChatEndpoint &) = delete;
    ChatEndpoint(ChatEndpoint &&) noexcept;
    ChatEndpoint & operator=(ChatEndpoint &&) noexcept;

    [[nodiscard]] ChatResponse complete(
        std::string_view json_payload,
        const HeaderList & extra_headers = {}
    ) const;

    // Streams parsed JSON chunks from SSE `data:` frames. Return false from callback to abort early.
    void stream_chat(
        std::string_view json_payload,
        const std::function<bool(std::string_view json_chunk)> & on_chunk,
        const HeaderList & extra_headers = {}
    ) const;

    [[nodiscard]] bool health(std::uint32_t timeout_ms = 1000) const;
    [[nodiscard]] const std::string & base_url() const noexcept { return base_url_; }

private:
    struct Impl;
    std::string base_url_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace assistlexflow
