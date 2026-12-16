#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/result.hpp"
#include "engine/range_set.hpp"
#include "engine/rate_limiter.hpp"
#include "http/connection_pool.hpp"
#include "http/cookie_jar.hpp"
#include "http/response_parser.hpp"
#include "http/url.hpp"

namespace rdm {

enum class FlowDecision : std::uint8_t { Continue = 0, Pause = 1, Stop = 2 };

struct HttpStreamOptions {
    std::string method{"GET"};
    Url url;
    std::optional<ByteRange> range;
    std::string if_range;
    std::string user_agent{"RapidDownloadManager/0.0.1"};
    std::string referer;
    std::string initial_cookies;
    std::string username;
    std::string password;
    std::vector<std::pair<std::string, std::string>> extra_headers;
    ProxyConfig proxy;
    TlsConfig tls;
    RateLimiter* rate_limiter{nullptr};
    std::chrono::milliseconds stall_timeout{std::chrono::seconds(15)};
    int max_redirects{20};
};

class HttpStreamRequest : public std::enable_shared_from_this<HttpStreamRequest> {
public:
    using HeadersCallback = std::function<bool(const HttpResponseHead&, const Url&)>;
    using DataCallback = std::function<FlowDecision(std::span<const std::byte>)>;
    using DoneCallback = std::function<void(Result<void>)>;

    static std::shared_ptr<HttpStreamRequest> Start(
        IoContext& ctx, HttpConnectionPool& pool, HttpStreamOptions options,
        HeadersCallback on_headers, DataCallback on_data, DoneCallback on_done);

    void Pause() noexcept;
    void Resume();
    void Cancel() noexcept;

private:
    struct Impl;
    HttpStreamRequest() = default;

    void BeginAttempt();
    void SendRequest();
    void ReadLoop();
    [[nodiscard]] bool ProcessReadResult(Result<std::size_t> rd);
    [[nodiscard]] FlowDecision HandleBodyBytes(std::span<const std::byte> bytes,
                                               bool& completed_or_failed);
    void ArmTimer();
    void Finish(Result<void> res, bool can_pool);

    std::unique_ptr<Impl> impl_;
};

} // namespace rdm
