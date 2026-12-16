#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <queue>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "base/result.hpp"
#include "os/iocp.hpp"

namespace rdm {

struct ResolvedEndpoint {
    sockaddr_storage addr{};
    int addr_len{0};
    int family{AF_UNSPEC};
};

class AsyncDnsResolver {
public:
    using Callback = std::function<void(Result<std::vector<ResolvedEndpoint>>)>;

    explicit AsyncDnsResolver(IoContext& ctx, std::size_t worker_count = 2);
    ~AsyncDnsResolver() noexcept;

    AsyncDnsResolver(const AsyncDnsResolver&) = delete;
    AsyncDnsResolver& operator=(const AsyncDnsResolver&) = delete;
    AsyncDnsResolver(AsyncDnsResolver&&) = delete;
    AsyncDnsResolver& operator=(AsyncDnsResolver&&) = delete;

    void Resolve(std::string ascii_host, std::uint16_t port, Callback cb);
    void PromoteEndpoint(std::string_view ascii_host, std::uint16_t port,
                         const ResolvedEndpoint& preferred);
    void ClearCache();

private:
    struct CacheKey {
        std::string host;
        std::uint16_t port{0};
        auto operator<=>(const CacheKey&) const = default;
    };

    struct CacheEntry {
        std::vector<ResolvedEndpoint> endpoints;
        std::chrono::steady_clock::time_point expires_at{};
    };

    struct Job {
        std::string host;
        std::uint16_t port{0};
        Callback cb;
    };

    void WorkerLoop(std::stop_token stop);

    IoContext& ctx_;
    std::mutex cache_mutex_;
    std::map<CacheKey, CacheEntry> cache_;

    std::mutex queue_mutex_;
    std::condition_variable_any queue_cv_;
    std::queue<Job> jobs_;
    std::vector<std::jthread> workers_;
};

} // namespace rdm
