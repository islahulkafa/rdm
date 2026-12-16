#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "http/response_parser.hpp"
#include "os/iocp.hpp"
#include "os/socket.hpp"
#include "os/tls_schannel.hpp"
#include "support/test_server.hpp"

namespace {

rdm::Result<std::shared_ptr<rdm::AsyncTlsStream>> ConnectTls(
    rdm::IoContext& ctx, std::uint16_t port, std::string target_host,
    const rdm::TlsConfig& cfg) {
    auto sock_res = rdm::AsyncSocket::Create(ctx, AF_INET);
    if (!sock_res.has_value()) {
        return std::unexpected(sock_res.error());
    }
    auto sock = std::move(*sock_res);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    std::promise<DWORD> conn_p;
    sock->AsyncConnect(reinterpret_cast<const sockaddr*>(&addr), sizeof(addr),
                       [&](DWORD err) { conn_p.set_value(err); });
    const DWORD conn_err = conn_p.get_future().get();
    if (conn_err != 0) {
        return rdm::MakeError(rdm::ErrorCode::NetworkError, "Connect failed",
                              static_cast<int>(conn_err));
    }

    auto tls = rdm::AsyncTlsStream::Create(std::move(sock), std::move(target_host), cfg);
    std::promise<rdm::Result<void>> hs_p;
    tls->AsyncHandshake([&](rdm::Result<void> res) { hs_p.set_value(std::move(res)); });
    auto hs = hs_p.get_future().get();
    if (!hs.has_value()) {
        return std::unexpected(hs.error());
    }
    return tls;
}

} // namespace

TEST(TlsSchannelTest, HandshakesAndTransfersLargePayloadOverLoopback) {
    constexpr std::uint64_t kSize = 2ULL * 1024ULL * 1024ULL;
    rdm::testing::TestServer server(
        rdm::testing::TestServerOptions{.use_tls = true, .tls_cn = "localhost"});
    rdm::testing::RouteConfig route;
    route.body_size = kSize;
    route.keep_alive = false;
    server.SetRoute("/payload.bin", route);
    ASSERT_TRUE(server.Start());

    auto ctx = rdm::IoContext::Create(2).value();
    rdm::TlsConfig cfg;
    const auto cert = server.CertificateDer();
    cfg.extra_trust_roots.emplace_back(cert.begin(), cert.end());

    auto tls_res = ConnectTls(*ctx, server.Port(), "localhost", cfg);
    ASSERT_TRUE(tls_res.has_value()) << tls_res.error().ToString();
    auto tls = *tls_res;

    const std::string req =
        "GET /payload.bin HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    std::promise<rdm::Result<std::size_t>> write_p;
    tls->AsyncWrite(std::as_bytes(std::span{req.data(), req.size()}),
                    [&](rdm::Result<std::size_t> res) { write_p.set_value(std::move(res)); });
    auto wr = write_p.get_future().get();
    ASSERT_TRUE(wr.has_value()) << wr.error().ToString();
    EXPECT_EQ(*wr, req.size());

    std::vector<std::byte> raw_resp;
    std::vector<std::byte> scratch(65536);
    for (;;) {
        std::promise<rdm::Result<std::size_t>> rp;
        tls->AsyncRead(scratch, [&](rdm::Result<std::size_t> res) { rp.set_value(std::move(res)); });
        auto r = rp.get_future().get();
        ASSERT_TRUE(r.has_value()) << r.error().ToString();
        if (*r == 0) {
            break;
        }
        raw_resp.insert(raw_resp.end(), scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(*r));
    }

    rdm::HttpResponseParser parser;
    auto parsed = parser.Feed(raw_resp);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->state, rdm::HttpResponseParser::State::HeadersComplete);
    EXPECT_EQ(parser.Head().status_code, 200);

    const std::size_t body_len = raw_resp.size() - parsed->consumed;
    ASSERT_EQ(body_len, kSize);
    for (std::size_t i = 0; i < body_len; ++i) {
        ASSERT_EQ(raw_resp[parsed->consumed + i], rdm::testing::PatternByteAt(i));
    }

    tls->Close();
    ctx->Stop();
}

TEST(TlsSchannelTest, RejectsUntrustedWrongHostAndExpiredCertificates) {
    auto ctx = rdm::IoContext::Create(2).value();

    // 1. Untrusted certificate
    {
        rdm::testing::TestServer server(
            rdm::testing::TestServerOptions{.use_tls = true, .tls_cn = "localhost"});
        ASSERT_TRUE(server.Start());
        rdm::TlsConfig empty_cfg;
        auto res = ConnectTls(*ctx, server.Port(), "localhost", empty_cfg);
        EXPECT_FALSE(res.has_value());
    }

    // 2. Wrong hostname
    {
        rdm::testing::TestServer server(rdm::testing::TestServerOptions{
            .use_tls = true, .tls_cn = "wrong.example", .include_localhost_san = false});
        ASSERT_TRUE(server.Start());
        rdm::TlsConfig cfg;
        const auto cert = server.CertificateDer();
        cfg.extra_trust_roots.emplace_back(cert.begin(), cert.end());
        auto res = ConnectTls(*ctx, server.Port(), "localhost", cfg);
        EXPECT_FALSE(res.has_value());
    }

    // 3. Expired certificate
    {
        rdm::testing::TestServer server(rdm::testing::TestServerOptions{
            .use_tls = true, .tls_cn = "localhost", .expired_cert = true});
        ASSERT_TRUE(server.Start());
        rdm::TlsConfig cfg;
        const auto cert = server.CertificateDer();
        cfg.extra_trust_roots.emplace_back(cert.begin(), cert.end());
        auto res = ConnectTls(*ctx, server.Port(), "localhost", cfg);
        EXPECT_FALSE(res.has_value());
    }

    ctx->Stop();
}
