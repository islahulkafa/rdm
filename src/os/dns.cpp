#include "os/dns.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <memory>

#include "base/utf.hpp"
#include "os/socket.hpp"

namespace rdm {

namespace {

constexpr auto kCacheTtl = std::chrono::seconds(60);

struct DnsResultPayload {
    Result<std::vector<ResolvedEndpoint>> result;
    AsyncDnsResolver::Callback cb;
    std::unique_ptr<IoOp> op;
};

void PostResultToIocp(IoContext& ctx, Result<std::vector<ResolvedEndpoint>> res,
                      AsyncDnsResolver::Callback cb) {
    auto* op = new IoOp();
    auto payload = std::make_shared<DnsResultPayload>(
        DnsResultPayload{std::move(res), std::move(cb), std::unique_ptr<IoOp>(op)});
    op->user_data = payload.get();
    op->owner_ref = payload;
    op->complete = [](IoOp* done_op, DWORD, DWORD) {
        auto* p = static_cast<DnsResultPayload*>(done_op->user_data);
        if (p->cb) {
            p->cb(std::move(p->result));
        }
    };
    ctx.Post(op, ERROR_SUCCESS, 0);
}

} // namespace

AsyncDnsResolver::AsyncDnsResolver(IoContext& ctx, std::size_t worker_count) : ctx_(ctx) {
    const std::size_t count = std::max<std::size_t>(worker_count, 1U);
    workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        workers_.emplace_back([this](std::stop_token st) { WorkerLoop(st); });
    }
}

AsyncDnsResolver::~AsyncDnsResolver() noexcept {
    for (auto& w : workers_) {
        w.request_stop();
    }
    queue_cv_.notify_all();
    workers_.clear();
}

void AsyncDnsResolver::Resolve(std::string ascii_host, std::uint16_t port, Callback cb) {
    EnsureWinsockInitialized();

    const auto now = std::chrono::steady_clock::now();
    {
        std::scoped_lock lock(cache_mutex_);
        const auto it = cache_.find(CacheKey{ascii_host, port});
        if (it != cache_.end() && it->second.expires_at > now && !it->second.endpoints.empty()) {
            PostResultToIocp(ctx_, it->second.endpoints, std::move(cb));
            return;
        }
    }

    {
        std::scoped_lock lock(queue_mutex_);
        jobs_.push(Job{.host = std::move(ascii_host), .port = port, .cb = std::move(cb)});
    }
    queue_cv_.notify_one();
}

void AsyncDnsResolver::WorkerLoop(std::stop_token stop) {
    while (!stop.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(queue_mutex_);
            queue_cv_.wait(lock, stop, [this] { return !jobs_.empty(); });
            if (stop.stop_requested() && jobs_.empty()) {
                return;
            }
            if (jobs_.empty()) {
                continue;
            }
            job = std::move(jobs_.front());
            jobs_.pop();
        }

        auto hw = Utf8ToWide(job.host);
        if (!hw.has_value()) {
            PostResultToIocp(ctx_, std::unexpected(hw.error()), std::move(job.cb));
            continue;
        }
        const std::wstring port_w = std::to_wstring(job.port);

        ADDRINFOW hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        PADDRINFOW res = nullptr;
        const int rc = GetAddrInfoW(hw->c_str(), port_w.c_str(), &hints, &res);
        if (rc != 0) {
            PostResultToIocp(
                ctx_,
                MakeError(ErrorCode::NetworkError,
                          std::format("DNS resolution failed for {}", job.host), rc),
                std::move(job.cb));
            continue;
        }

        std::vector<ResolvedEndpoint> endpoints;
        for (PADDRINFOW cur = res; cur != nullptr; cur = cur->ai_next) {
            if (cur->ai_addr == nullptr ||
                cur->ai_addrlen > static_cast<std::size_t>(sizeof(sockaddr_storage))) {
                continue;
            }
            ResolvedEndpoint ep;
            std::memcpy(&ep.addr, cur->ai_addr, cur->ai_addrlen);
            ep.addr_len = static_cast<int>(cur->ai_addrlen);
            ep.family = cur->ai_family;
            endpoints.push_back(ep);
        }
        FreeAddrInfoW(res);

        if (endpoints.empty()) {
            PostResultToIocp(
                ctx_,
                MakeError(ErrorCode::NetworkError,
                          std::format("No addresses resolved for {}", job.host)),
                std::move(job.cb));
            continue;
        }

        {
            std::scoped_lock lock(cache_mutex_);
            cache_.insert_or_assign(
                CacheKey{job.host, job.port},
                CacheEntry{.endpoints = endpoints,
                           .expires_at = std::chrono::steady_clock::now() + kCacheTtl});
        }
        PostResultToIocp(ctx_, std::move(endpoints), std::move(job.cb));
    }
}

void AsyncDnsResolver::PromoteEndpoint(std::string_view ascii_host, std::uint16_t port,
                                       const ResolvedEndpoint& preferred) {
    std::scoped_lock lock(cache_mutex_);
    const auto it = cache_.find(CacheKey{std::string(ascii_host), port});
    if (it == cache_.end()) {
        return;
    }
    auto& eps = it->second.endpoints;
    for (std::size_t i = 0; i < eps.size(); ++i) {
        if (eps[i].addr_len == preferred.addr_len &&
            std::memcmp(&eps[i].addr, &preferred.addr,
                        static_cast<std::size_t>(preferred.addr_len)) == 0) {
            if (i > 0) {
                std::swap(eps[0], eps[i]);
            }
            return;
        }
    }
}

void AsyncDnsResolver::ClearCache() {
    std::scoped_lock lock(cache_mutex_);
    cache_.clear();
}

} // namespace rdm
