#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstring>
#include <string>
#include <vector>

#include "http/response_parser.hpp"
#include "support/test_server.hpp"

namespace {

std::string SendRawHttp(std::uint16_t port, std::string_view request) {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    EXPECT_NE(s, INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    EXPECT_EQ(connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);

    int sent = 0;
    while (sent < static_cast<int>(request.size())) {
        int n = send(s, request.data() + sent, static_cast<int>(request.size()) - sent, 0);
        if (n <= 0) {
            break;
        }
        sent += n;
    }

    std::string response;
    char buf[4096];
    for (;;) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        response.append(buf, static_cast<std::size_t>(n));
    }
    closesocket(s);
    return response;
}

} // namespace

TEST(TestServerTest, ServesRangesIfRangeAndDeterministicPattern) {
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig cfg;
    cfg.body_size = 4096;
    cfg.etag = "\"v1\"";
    cfg.keep_alive = false;
    server.SetRoute("/file.bin", cfg);
    ASSERT_TRUE(server.Start());

    const std::string raw = SendRawHttp(
        server.Port(),
        "GET /file.bin HTTP/1.1\r\nHost: 127.0.0.1\r\nRange: bytes=100-199\r\nIf-Range: \"v1\"\r\nConnection: close\r\n\r\n");

    rdm::HttpResponseParser parser;
    const auto bytes = std::as_bytes(std::span{raw.data(), raw.size()});
    auto res = parser.Feed(bytes);
    ASSERT_TRUE(res.has_value());
    ASSERT_EQ(res->state, rdm::HttpResponseParser::State::HeadersComplete);
    EXPECT_EQ(parser.Head().status_code, 206);
    EXPECT_EQ(parser.Head().content_length, 100U);

    const std::string body = raw.substr(res->consumed);
    ASSERT_EQ(body.size(), 100U);
    for (std::size_t i = 0; i < 100; ++i) {
        EXPECT_EQ(static_cast<std::byte>(body[i]), rdm::testing::PatternByteAt(100ULL + i));
    }

    // Mismatched If-Range must return 200 with full body.
    const std::string full = SendRawHttp(
        server.Port(),
        "GET /file.bin HTTP/1.1\r\nHost: 127.0.0.1\r\nRange: bytes=100-199\r\nIf-Range: \"v2\"\r\nConnection: close\r\n\r\n");
    rdm::HttpResponseParser parser2;
    auto res2 = parser2.Feed(std::as_bytes(std::span{full.data(), full.size()}));
    ASSERT_TRUE(res2.has_value());
    EXPECT_EQ(parser2.Head().status_code, 200);
    EXPECT_EQ(full.size() - res2->consumed, 4096U);
}

TEST(TestServerTest, ServesChunkedRedirectsAndBasicAuth) {
    rdm::testing::TestServer server;

    rdm::testing::RouteConfig redir;
    redir.redirect_to = "/secret";
    redir.redirect_status = 307;
    redir.keep_alive = false;
    server.SetRoute("/go", redir);

    rdm::testing::RouteConfig secret;
    secret.use_literal_body = true;
    secret.literal_body = "HelloChunked";
    secret.chunked = true;
    secret.basic_user = "alice";
    secret.basic_pass = "pw";
    secret.keep_alive = false;
    server.SetRoute("/secret", secret);
    ASSERT_TRUE(server.Start());

    const std::string r1 =
        SendRawHttp(server.Port(), "GET /go HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    EXPECT_NE(r1.find("307 Temporary Redirect"), std::string::npos);
    EXPECT_NE(r1.find("Location: /secret"), std::string::npos);

    const std::string r2 =
        SendRawHttp(server.Port(), "GET /secret HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    EXPECT_NE(r2.find("401 Unauthorized"), std::string::npos);

    const std::string r3 = SendRawHttp(
        server.Port(),
        "GET /secret HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Basic YWxpY2U6cHc=\r\nConnection: close\r\n\r\n");
    EXPECT_NE(r3.find("200 OK"), std::string::npos);
    EXPECT_NE(r3.find("Transfer-Encoding: chunked"), std::string::npos);
    EXPECT_NE(r3.find("HelloChunked"), std::string::npos);
}
