#include "http/proxy.hpp"

#include <array>
#include <cstddef>
#include <format>
#include <vector>

#include "http/auth.hpp"
#include "http/response_parser.hpp"

namespace rdm {

namespace {

void SendAllAsync(std::shared_ptr<AsyncSocket> socket, std::shared_ptr<std::vector<std::byte>> buf,
                  std::size_t off, std::function<void(Result<void>)> done) {
    while (off < buf->size()) {
        const auto slice = std::span<const std::byte>(buf->data() + off, buf->size() - off);
        auto start = socket->AsyncSend(
            slice, [socket, buf, off, done](DWORD err, DWORD bytes) mutable {
                if (err != 0) {
                    done(MakeError(ErrorCode::NetworkError, "Proxy send failed",
                                   static_cast<int>(err)));
                    return;
                }
                SendAllAsync(socket, buf, off + bytes, std::move(done));
            });
        if (start.pending) {
            return;
        }
        if (start.error != 0) {
            done(MakeError(ErrorCode::NetworkError, "Proxy send failed",
                           static_cast<int>(start.error)));
            return;
        }
        off += start.bytes;
    }
    done({});
}

void RecvExactAsync(std::shared_ptr<AsyncSocket> socket,
                    std::shared_ptr<std::vector<std::byte>> buf, std::size_t want,
                    std::function<void(Result<void>)> done) {
    while (buf->size() < want) {
        const std::size_t cur = buf->size();
        buf->resize(want);
        const auto slice = std::span<std::byte>(buf->data() + cur, want - cur);
        auto start = socket->AsyncRecv(
            slice, [socket, buf, cur, want, done](DWORD err, DWORD bytes) mutable {
                if (err != 0 || bytes == 0) {
                    buf->resize(cur);
                    done(MakeError(ErrorCode::NetworkError, "Proxy connection closed",
                                   static_cast<int>(err)));
                    return;
                }
                buf->resize(cur + bytes);
                RecvExactAsync(socket, buf, want, std::move(done));
            });
        if (start.pending) {
            return;
        }
        if (start.error != 0 || start.bytes == 0) {
            buf->resize(cur);
            done(MakeError(ErrorCode::NetworkError, "Proxy connection closed",
                           static_cast<int>(start.error)));
            return;
        }
        buf->resize(cur + start.bytes);
    }
    done({});
}

} // namespace

void ProxyTunnel::EstablishHttpConnect(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                                       std::uint16_t target_port, std::string username,
                                       std::string password, Callback cb) {
    std::string req =
        std::format("CONNECT {}:{} HTTP/1.1\r\nHost: {}:{}\r\nProxy-Connection: keep-alive\r\n",
                    target_host, target_port, target_host, target_port);
    if (!username.empty() || !password.empty()) {
        req += std::format("Proxy-Authorization: {}\r\n", BuildBasicAuthorization(username, password));
    }
    req += "\r\n";

    auto send_buf = std::make_shared<std::vector<std::byte>>(req.size());
    std::memcpy(send_buf->data(), req.data(), req.size());

    struct ConnectCtx {
        HttpResponseParser parser;
        std::array<std::byte, 4096> scratch{};
        Callback cb;
    };
    auto ctx = std::make_shared<ConnectCtx>();
    ctx->cb = std::move(cb);

    auto read_resp = std::make_shared<std::function<void()>>();
    *read_resp = [socket, ctx, read_resp]() {
        for (;;) {
            auto start = socket->AsyncRecv(ctx->scratch, [socket, ctx, read_resp](DWORD err,
                                                                                   DWORD bytes) {
                if (err != 0 || bytes == 0) {
                    *read_resp = nullptr;
                    ctx->cb(MakeError(ErrorCode::NetworkError, "HTTP CONNECT failed",
                                      static_cast<int>(err)));
                    return;
                }
                auto parsed =
                    ctx->parser.Feed(std::span<const std::byte>(ctx->scratch.data(), bytes));
                if (!parsed.has_value()) {
                    *read_resp = nullptr;
                    ctx->cb(std::unexpected(parsed.error()));
                    return;
                }
                if (parsed->state == HttpResponseParser::State::HeadersComplete) {
                    *read_resp = nullptr;
                    if (ctx->parser.Head().status_code == 200) {
                        ctx->cb({});
                    } else {
                        ctx->cb(MakeError(ErrorCode::HttpStatus, "HTTP CONNECT rejected",
                                          ctx->parser.Head().status_code));
                    }
                    return;
                }
                (*read_resp)();
            });
            if (start.pending) {
                return;
            }
            if (start.error != 0 || start.bytes == 0) {
                *read_resp = nullptr;
                ctx->cb(MakeError(ErrorCode::NetworkError, "HTTP CONNECT failed",
                                  static_cast<int>(start.error)));
                return;
            }
            auto parsed =
                ctx->parser.Feed(std::span<const std::byte>(ctx->scratch.data(), start.bytes));
            if (!parsed.has_value()) {
                *read_resp = nullptr;
                ctx->cb(std::unexpected(parsed.error()));
                return;
            }
            if (parsed->state == HttpResponseParser::State::HeadersComplete) {
                *read_resp = nullptr;
                if (ctx->parser.Head().status_code == 200) {
                    ctx->cb({});
                } else {
                    ctx->cb(MakeError(ErrorCode::HttpStatus, "HTTP CONNECT rejected",
                                      ctx->parser.Head().status_code));
                }
                return;
            }
        }
    };

    SendAllAsync(socket, std::move(send_buf), 0, [ctx, read_resp](Result<void> sr) {
        if (!sr.has_value()) {
            *read_resp = nullptr;
            ctx->cb(std::unexpected(sr.error()));
            return;
        }
        (*read_resp)();
    });
}

void ProxyTunnel::EstablishSocks5(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                                  std::uint16_t target_port, std::string username,
                                  std::string password, Callback cb) {
    if (target_host.size() > 255 || username.size() > 255 || password.size() > 255) {
        cb(MakeError(ErrorCode::InvalidArgument, "SOCKS5 field exceeds 255 bytes"));
        return;
    }
    const bool has_auth = !username.empty() || !password.empty();
    auto greet = std::make_shared<std::vector<std::byte>>();
    greet->push_back(std::byte{0x05});
    if (has_auth) {
        greet->push_back(std::byte{0x02});
        greet->push_back(std::byte{0x00});
        greet->push_back(std::byte{0x02});
    } else {
        greet->push_back(std::byte{0x01});
        greet->push_back(std::byte{0x00});
    }

    auto shared_cb = std::make_shared<Callback>(std::move(cb));

    auto send_connect = [socket, target_host = std::move(target_host), target_port,
                         shared_cb]() {
        auto req = std::make_shared<std::vector<std::byte>>();
        req->push_back(std::byte{0x05}); // VER
        req->push_back(std::byte{0x01}); // CMD CONNECT
        req->push_back(std::byte{0x00}); // RSV
        req->push_back(std::byte{0x03}); // ATYP DOMAINNAME
        req->push_back(static_cast<std::byte>(target_host.size()));
        for (const char c : target_host) {
            req->push_back(static_cast<std::byte>(c));
        }
        req->push_back(static_cast<std::byte>((target_port >> 8U) & 0xFFU));
        req->push_back(static_cast<std::byte>(target_port & 0xFFU));

        SendAllAsync(socket, std::move(req), 0, [socket, shared_cb](Result<void> sr) {
            if (!sr.has_value()) {
                (*shared_cb)(std::unexpected(sr.error()));
                return;
            }
            auto hdr = std::make_shared<std::vector<std::byte>>();
            RecvExactAsync(socket, hdr, 4, [socket, hdr, shared_cb](Result<void> rr) {
                if (!rr.has_value()) {
                    (*shared_cb)(std::unexpected(rr.error()));
                    return;
                }
                if ((*hdr)[0] != std::byte{0x05} || (*hdr)[1] != std::byte{0x00}) {
                    (*shared_cb)(MakeError(ErrorCode::NetworkError, "SOCKS5 CONNECT rejected",
                                           std::to_integer<int>((*hdr)[1])));
                    return;
                }
                const auto atyp = std::to_integer<int>((*hdr)[3]);
                if (atyp == 0x01) {
                    auto tail = std::make_shared<std::vector<std::byte>>();
                    RecvExactAsync(socket, tail, 6, [shared_cb](Result<void> tr) {
                        (*shared_cb)(tr);
                    });
                } else if (atyp == 0x04) {
                    auto tail = std::make_shared<std::vector<std::byte>>();
                    RecvExactAsync(socket, tail, 18, [shared_cb](Result<void> tr) {
                        (*shared_cb)(tr);
                    });
                } else if (atyp == 0x03) {
                    auto len_b = std::make_shared<std::vector<std::byte>>();
                    RecvExactAsync(socket, len_b, 1, [socket, len_b, shared_cb](Result<void> lr) {
                        if (!lr.has_value()) {
                            (*shared_cb)(std::unexpected(lr.error()));
                            return;
                        }
                        const std::size_t rem =
                            static_cast<std::size_t>(std::to_integer<std::uint8_t>((*len_b)[0])) + 2;
                        auto tail = std::make_shared<std::vector<std::byte>>();
                        RecvExactAsync(socket, tail, rem, [shared_cb](Result<void> tr) {
                            (*shared_cb)(tr);
                        });
                    });
                } else {
                    (*shared_cb)(MakeError(ErrorCode::ProtocolError, "Unknown SOCKS5 ATYP"));
                }
            });
        });
    };

    SendAllAsync(socket, std::move(greet), 0,
                 [socket, has_auth, username = std::move(username), password = std::move(password),
                  send_connect, shared_cb](Result<void> sr) mutable {
                     if (!sr.has_value()) {
                         (*shared_cb)(std::unexpected(sr.error()));
                         return;
                     }
                     auto resp = std::make_shared<std::vector<std::byte>>();
                     RecvExactAsync(
                         socket, resp, 2,
                         [socket, resp, has_auth, username = std::move(username),
                          password = std::move(password), send_connect,
                          shared_cb](Result<void> rr) {
                             if (!rr.has_value()) {
                                 (*shared_cb)(std::unexpected(rr.error()));
                                 return;
                             }
                             const std::uint8_t method =
                                 std::to_integer<std::uint8_t>((*resp)[1]);
                             if ((*resp)[0] != std::byte{0x05} || method == 0xFF) {
                                 (*shared_cb)(
                                     MakeError(ErrorCode::NetworkError, "SOCKS5 auth unsupported"));
                                 return;
                             }
                             if (method == 0x00) {
                                 send_connect();
                                 return;
                             }
                             if (method == 0x02 && has_auth) {
                                 auto auth = std::make_shared<std::vector<std::byte>>();
                                 auth->push_back(std::byte{0x01});
                                 auth->push_back(static_cast<std::byte>(username.size()));
                                 for (const char c : username) {
                                     auth->push_back(static_cast<std::byte>(c));
                                 }
                                 auth->push_back(static_cast<std::byte>(password.size()));
                                 for (const char c : password) {
                                     auth->push_back(static_cast<std::byte>(c));
                                 }
                                 SendAllAsync(
                                     socket, std::move(auth), 0,
                                     [socket, send_connect, shared_cb](Result<void> asr) {
                                         if (!asr.has_value()) {
                                             (*shared_cb)(std::unexpected(asr.error()));
                                             return;
                                         }
                                         auto aresp = std::make_shared<std::vector<std::byte>>();
                                         RecvExactAsync(
                                             socket, aresp, 2,
                                             [aresp, send_connect, shared_cb](Result<void> arr) {
                                                 if (!arr.has_value()) {
                                                     (*shared_cb)(std::unexpected(arr.error()));
                                                     return;
                                                 }
                                                 if ((*aresp)[1] != std::byte{0x00}) {
                                                     (*shared_cb)(MakeError(
                                                         ErrorCode::PermissionDenied,
                                                         "SOCKS5 auth failed"));
                                                     return;
                                                 }
                                                 send_connect();
                                             });
                                     });
                                 return;
                             }
                             (*shared_cb)(
                                 MakeError(ErrorCode::ProtocolError, "Unexpected SOCKS5 method"));
                         });
                 });
}

} // namespace rdm
