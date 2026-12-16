#include "http/connection_pool.hpp"

#include <algorithm>
#include <format>

#include "http/proxy.hpp"

namespace rdm {

namespace {
constexpr auto kIdleTtl = std::chrono::seconds(30);
constexpr std::size_t kMaxIdlePerKey = 8;
} // namespace

std::shared_ptr<TransportStream> TransportStream::FromPlain(std::shared_ptr<AsyncSocket> sock) {
    return std::shared_ptr<TransportStream>(new TransportStream(std::move(sock), nullptr));
}

std::shared_ptr<TransportStream> TransportStream::FromTls(std::shared_ptr<AsyncTlsStream> tls,
                                                          std::shared_ptr<AsyncSocket> sock) {
    return std::shared_ptr<TransportStream>(new TransportStream(std::move(sock), std::move(tls)));
}

bool TransportStream::IsOpen() const noexcept {
    return socket_ && socket_->IsOpen();
}

void TransportStream::Close() noexcept {
    if (tls_) {
        tls_->Close();
    } else if (socket_) {
        socket_->Close();
    }
}

void TransportStream::AsyncRead(std::span<std::byte> buf, IoCallback cb) {
    if (auto sync_res = TryReadOrAsync(buf, cb)) {
        cb(std::move(*sync_res));
    }
}

std::optional<Result<std::size_t>> TransportStream::TryReadOrAsync(std::span<std::byte> buf,
                                                                   IoCallback cb) {
    if (tls_) {
        return tls_->TryReadOrAsync(buf, std::move(cb));
    }
    auto shared_cb = std::make_shared<IoCallback>(std::move(cb));
    auto start = socket_->AsyncRecv(buf, [shared_cb](DWORD err, DWORD bytes) {
        if (err != 0) {
            (*shared_cb)(MakeError(ErrorCode::NetworkError, "Socket recv failed",
                                   static_cast<int>(err)));
            return;
        }
        (*shared_cb)(static_cast<std::size_t>(bytes));
    });
    if (!start.pending) {
        if (start.error != 0) {
            return MakeError(ErrorCode::NetworkError, "Socket recv failed",
                             static_cast<int>(start.error));
        }
        return Result<std::size_t>(static_cast<std::size_t>(start.bytes));
    }
    return std::nullopt;
}

void TransportStream::AsyncWriteAll(std::vector<std::byte> data,
                                    std::function<void(Result<void>)> cb) {
    auto buf = std::make_shared<std::vector<std::byte>>(std::move(data));
    WriteStep(std::move(buf), 0, std::move(cb));
}

void TransportStream::WriteStep(std::shared_ptr<std::vector<std::byte>> data, std::size_t off,
                                std::function<void(Result<void>)> cb) {
    if (off >= data->size()) {
        cb({});
        return;
    }
    auto self = shared_from_this();
    auto shared_cb = std::make_shared<std::function<void(Result<void>)>>(std::move(cb));
    const auto slice = std::span<const std::byte>(data->data() + off, data->size() - off);

    if (tls_) {
        tls_->AsyncWrite(slice, [self, data, off, shared_cb](Result<std::size_t> wr) {
            if (!wr.has_value()) {
                (*shared_cb)(std::unexpected(wr.error()));
                return;
            }
            if (*wr == 0) {
                (*shared_cb)(MakeError(ErrorCode::NetworkError, "TLS write returned 0"));
                return;
            }
            self->WriteStep(data, off + *wr, std::move(*shared_cb));
        });
        return;
    }

    while (off < data->size()) {
        const auto cur_slice = std::span<const std::byte>(data->data() + off, data->size() - off);
        auto start = socket_->AsyncSend(
            cur_slice, [self, data, off, shared_cb](DWORD err, DWORD bytes) {
                if (err != 0) {
                    (*shared_cb)(MakeError(ErrorCode::NetworkError, "Socket send failed",
                                           static_cast<int>(err)));
                    return;
                }
                self->WriteStep(data, off + bytes, std::move(*shared_cb));
            });
        if (start.pending) {
            return;
        }
        if (start.error != 0) {
            (*shared_cb)(MakeError(ErrorCode::NetworkError, "Socket send failed",
                                   static_cast<int>(start.error)));
            return;
        }
        off += start.bytes;
    }
    (*shared_cb)({});
}

HttpConnectionPool::HttpConnectionPool(IoContext& ctx, AsyncDnsResolver& dns) noexcept
    : ctx_(ctx), dns_(dns) {}

void HttpConnectionPool::Acquire(const ConnectionKey& key, const ProxyConfig& proxy,
                                 const TlsConfig& tls, AcquireCallback cb) {
    const auto now = std::chrono::steady_clock::now();
    {
        std::scoped_lock lock(mutex_);
        const auto it = idle_.find(key);
        if (it != idle_.end()) {
            while (!it->second.empty()) {
                auto entry = std::move(it->second.back());
                it->second.pop_back();
                if (entry.expires_at > now && entry.stream && entry.stream->IsOpen()) {
                    cb(std::move(entry.stream));
                    return;
                }
            }
        }
    }

    const bool use_proxy = (key.proxy_mode == ProxyMode::Http || key.proxy_mode == ProxyMode::Socks5) &&
                           !key.proxy_host.empty();
    const std::string connect_host = use_proxy ? key.proxy_host : key.ascii_host;
    const std::uint16_t connect_port = use_proxy ? key.proxy_port : key.port;

    auto shared_cb = std::make_shared<AcquireCallback>(std::move(cb));
    dns_.Resolve(connect_host, connect_port,
                 [this, key, proxy, tls, connect_host,
                  shared_cb](Result<std::vector<ResolvedEndpoint>> eps_res) {
                     if (!eps_res.has_value()) {
                         (*shared_cb)(std::unexpected(eps_res.error()));
                         return;
                     }
                     ConnectEndpoints(std::move(*eps_res), 0, key, proxy, tls, connect_host,
                                      std::move(*shared_cb));
                 });
}

void HttpConnectionPool::ConnectEndpoints(std::vector<ResolvedEndpoint> eps, std::size_t idx,
                                          ConnectionKey key, ProxyConfig proxy, TlsConfig tls,
                                          std::string connect_host, AcquireCallback cb) {
    if (idx >= eps.size()) {
        cb(MakeError(ErrorCode::NetworkError, "All resolved endpoints failed to connect"));
        return;
    }

    const auto ep = eps[idx];
    auto sock_res = AsyncSocket::Create(ctx_, ep.family);
    if (!sock_res.has_value()) {
        cb(std::unexpected(sock_res.error()));
        return;
    }
    auto sock = std::move(*sock_res);
    auto shared_cb = std::make_shared<AcquireCallback>(std::move(cb));

    sock->AsyncConnect(
        reinterpret_cast<const sockaddr*>(&ep.addr), ep.addr_len,
        [this, sock, ep, eps = std::move(eps), idx, key = std::move(key), proxy = std::move(proxy),
         tls = std::move(tls), connect_host = std::move(connect_host),
         shared_cb](DWORD err) mutable {
            if (err != 0) {
                sock->Close();
                if (idx + 1 < eps.size()) {
                    ConnectEndpoints(std::move(eps), idx + 1, std::move(key), std::move(proxy),
                                     std::move(tls), std::move(connect_host),
                                     std::move(*shared_cb));
                } else {
                    (*shared_cb)(MakeError(ErrorCode::NetworkError, "TCP connect failed",
                                           static_cast<int>(err)));
                }
                return;
            }

            const std::uint16_t connect_port =
                (key.proxy_mode == ProxyMode::Http || key.proxy_mode == ProxyMode::Socks5)
                    ? key.proxy_port
                    : key.port;
            dns_.PromoteEndpoint(connect_host, connect_port, ep);

            auto finish_tls = [sock, key, tls, shared_cb](Result<void> tunnel_res) {
                if (!tunnel_res.has_value()) {
                    sock->Close();
                    (*shared_cb)(std::unexpected(tunnel_res.error()));
                    return;
                }
                if (key.scheme == "https") {
                    auto tls_stream = AsyncTlsStream::Create(sock, key.ascii_host, tls);
                    tls_stream->AsyncHandshake(
                        [tls_stream, sock, shared_cb](Result<void> hs_res) {
                            if (!hs_res.has_value()) {
                                tls_stream->Close();
                                (*shared_cb)(std::unexpected(hs_res.error()));
                                return;
                            }
                            (*shared_cb)(TransportStream::FromTls(tls_stream, sock));
                        });
                } else {
                    (*shared_cb)(TransportStream::FromPlain(sock));
                }
            };

            if (key.proxy_mode == ProxyMode::Socks5) {
                ProxyTunnel::EstablishSocks5(sock, key.ascii_host, key.port, proxy.username,
                                             proxy.password, finish_tls);
            } else if (key.proxy_mode == ProxyMode::Http && key.scheme == "https") {
                ProxyTunnel::EstablishHttpConnect(sock, key.ascii_host, key.port, proxy.username,
                                                  proxy.password, finish_tls);
            } else {
                finish_tls({});
            }
        });
}

void HttpConnectionPool::Release(const ConnectionKey& key,
                                 std::shared_ptr<TransportStream> stream) {
    if (!stream || !stream->IsOpen()) {
        return;
    }
    std::scoped_lock lock(mutex_);
    auto& list = idle_[key];
    if (list.size() >= kMaxIdlePerKey) {
        stream->Close();
        return;
    }
    list.push_back(PooledEntry{.stream = std::move(stream),
                               .expires_at = std::chrono::steady_clock::now() + kIdleTtl});
}

void HttpConnectionPool::PruneExpired() {
    const auto now = std::chrono::steady_clock::now();
    std::scoped_lock lock(mutex_);
    for (auto it = idle_.begin(); it != idle_.end();) {
        std::erase_if(it->second, [now](const PooledEntry& e) {
            if (e.expires_at <= now || !e.stream || !e.stream->IsOpen()) {
                if (e.stream) {
                    e.stream->Close();
                }
                return true;
            }
            return false;
        });
        if (it->second.empty()) {
            it = idle_.erase(it);
        } else {
            ++it;
        }
    }
}

void HttpConnectionPool::Clear() {
    std::scoped_lock lock(mutex_);
    for (auto& [k, list] : idle_) {
        for (auto& e : list) {
            if (e.stream) {
                e.stream->Close();
            }
        }
    }
    idle_.clear();
}

} // namespace rdm
