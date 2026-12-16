#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "base/result.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "os/socket.hpp"
#include "os/system_proxy.hpp"
#include "os/tls_schannel.hpp"

namespace rdm {

struct ConnectionKey {
    std::string scheme;
    std::string ascii_host;
    std::uint16_t port{0};
    ProxyMode proxy_mode{ProxyMode::None};
    std::string proxy_host;
    std::uint16_t proxy_port{0};

    auto operator<=>(const ConnectionKey&) const = default;
};

class TransportStream : public std::enable_shared_from_this<TransportStream> {
public:
    using IoCallback = std::function<void(Result<std::size_t>)>;

    static std::shared_ptr<TransportStream> FromPlain(std::shared_ptr<AsyncSocket> sock);
    static std::shared_ptr<TransportStream> FromTls(std::shared_ptr<AsyncTlsStream> tls,
                                                    std::shared_ptr<AsyncSocket> sock);

    void AsyncRead(std::span<std::byte> buf, IoCallback cb);
    [[nodiscard]] std::optional<Result<std::size_t>> TryReadOrAsync(std::span<std::byte> buf,
                                                                    IoCallback cb);
    void AsyncWriteAll(std::vector<std::byte> data, std::function<void(Result<void>)> cb);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept;

private:
    TransportStream(std::shared_ptr<AsyncSocket> sock, std::shared_ptr<AsyncTlsStream> tls) noexcept
        : socket_(std::move(sock)), tls_(std::move(tls)) {}

    void WriteStep(std::shared_ptr<std::vector<std::byte>> data, std::size_t off,
                   std::function<void(Result<void>)> cb);

    std::shared_ptr<AsyncSocket> socket_;
    std::shared_ptr<AsyncTlsStream> tls_;
};

class HttpConnectionPool {
public:
    using AcquireCallback = std::function<void(Result<std::shared_ptr<TransportStream>>)>;

    HttpConnectionPool(IoContext& ctx, AsyncDnsResolver& dns) noexcept;

    void Acquire(const ConnectionKey& key, const ProxyConfig& proxy, const TlsConfig& tls,
                 AcquireCallback cb);
    void Release(const ConnectionKey& key, std::shared_ptr<TransportStream> stream);
    void PruneExpired();
    void Clear();

private:
    struct PooledEntry {
        std::shared_ptr<TransportStream> stream;
        std::chrono::steady_clock::time_point expires_at;
    };

    void ConnectEndpoints(std::vector<ResolvedEndpoint> eps, std::size_t idx, ConnectionKey key,
                          ProxyConfig proxy, TlsConfig tls, std::string connect_host,
                          AcquireCallback cb);

    IoContext& ctx_;
    AsyncDnsResolver& dns_;
    std::mutex mutex_;
    std::map<ConnectionKey, std::vector<PooledEntry>> idle_;
};

} // namespace rdm
