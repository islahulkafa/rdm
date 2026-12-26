#include "http/proxy.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace {

using namespace std::chrono_literals;
using namespace std::string_view_literals;

constexpr auto kTimeout = 5s;
constexpr DWORD kSocketTimeoutMs = 5000;
constexpr auto kTargetHost = "target.test";
constexpr std::uint16_t kTargetPort = 443;
constexpr auto kSocksConnect = "\x05\x01\x00\x03\x0b"
                               "target.test"
                               "\x01\xbb"sv;
constexpr auto kIpv4Bind = "\x05\x00\x00\x01\x7f\x00\x00\x01\x1f\x90"sv;

struct TestSocket {
    TestSocket() = default;
    ~TestSocket() {
        if (value != INVALID_SOCKET) {
            closesocket(value);
        }
    }
    TestSocket(const TestSocket&) = delete;
    TestSocket& operator=(const TestSocket&) = delete;
    TestSocket(TestSocket&&) = delete;
    TestSocket& operator=(TestSocket&&) = delete;

    SOCKET value{INVALID_SOCKET};
};

class ProxyTunnelTest : public testing::Test {
protected:
    using TunnelFuture = std::future<rdm::Result<void>>;

    void SetUp() override {
        rdm::EnsureWinsockInitialized();
        TestSocket listener;
        listener.value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ASSERT_NE(listener.value, INVALID_SOCKET);

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ASSERT_EQ(
            bind(listener.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)), 0);
        ASSERT_EQ(listen(listener.value, 1), 0);
        int length = sizeof(address);
        ASSERT_EQ(getsockname(listener.value, reinterpret_cast<sockaddr*>(&address), &length), 0);

        auto context = rdm::IoContext::Create(1);
        ASSERT_TRUE(context.has_value()) << context.error().ToString();
        context_ = std::move(*context);
        auto client = rdm::AsyncSocket::Create(*context_, AF_INET);
        ASSERT_TRUE(client.has_value()) << client.error().ToString();
        client_ = std::move(*client);

        const auto connected = std::make_shared<std::promise<DWORD>>();
        auto ready = connected->get_future();
        client_->AsyncConnect(reinterpret_cast<const sockaddr*>(&address), sizeof(address),
                              [connected](DWORD error) { connected->set_value(error); });
        ASSERT_EQ(ready.wait_for(kTimeout), std::future_status::ready);
        ASSERT_EQ(ready.get(), 0U);

        fd_set readable{};
        FD_SET(listener.value, &readable);
        const timeval timeout{static_cast<long>(kTimeout.count()), 0};
        ASSERT_EQ(select(0, &readable, nullptr, nullptr, &timeout), 1);
        peer_.value = accept(listener.value, nullptr, nullptr);
        ASSERT_NE(peer_.value, INVALID_SOCKET);
        for (const int option : {SO_RCVTIMEO, SO_SNDTIMEO}) {
            ASSERT_EQ(setsockopt(peer_.value, SOL_SOCKET, option,
                                 reinterpret_cast<const char*>(&kSocketTimeoutMs),
                                 sizeof(kSocketTimeoutMs)),
                      0);
        }
    }

    void TearDown() override {
        if (client_) {
            client_->Close();
        }
        if (context_) {
            context_->Stop();
        }
    }

    [[nodiscard]] TunnelFuture StartHttp(std::string username = {}, std::string password = {}) {
        return StartTunnel(rdm::ProxyTunnel::EstablishHttpConnect, std::move(username),
                           std::move(password));
    }

    [[nodiscard]] TunnelFuture StartSocks(std::string username = {}, std::string password = {}) {
        return StartTunnel(rdm::ProxyTunnel::EstablishSocks5, std::move(username),
                           std::move(password));
    }

    [[nodiscard]] std::string ReadHttpRequest() const {
        std::string request;
        std::array<char, 256> buffer{};
        while (request.size() < 4096 && !request.ends_with("\r\n\r\n")) {
            const int n = recv(peer_.value, buffer.data(), static_cast<int>(buffer.size()), 0);
            if (n <= 0) {
                break;
            }
            request.append(buffer.data(), static_cast<std::size_t>(n));
        }
        return request;
    }

    [[nodiscard]] std::string ReadBytes(std::size_t size) const {
        std::string bytes(size, '\0');
        std::size_t offset = 0;
        while (offset < size) {
            const int n =
                recv(peer_.value, bytes.data() + offset, static_cast<int>(size - offset), 0);
            if (n <= 0) {
                break;
            }
            offset += static_cast<std::size_t>(n);
        }
        bytes.resize(offset);
        return bytes;
    }

    [[nodiscard]] bool Reply(std::string_view bytes) const {
        while (!bytes.empty()) {
            const int n = send(peer_.value, bytes.data(), static_cast<int>(bytes.size()), 0);
            if (n <= 0) {
                return false;
            }
            bytes.remove_prefix(static_cast<std::size_t>(n));
        }
        return true;
    }

    [[nodiscard]] int FinishReply() const { return shutdown(peer_.value, SD_SEND); }

    void ExpectSuccess(TunnelFuture done) const {
        ASSERT_EQ(done.wait_for(kTimeout), std::future_status::ready);
        const auto result = done.get();
        EXPECT_TRUE(result.has_value()) << result.error().ToString();
    }

    void ExpectError(TunnelFuture done, rdm::ErrorCode code, std::optional<int> detail = {}) const {
        ASSERT_EQ(done.wait_for(kTimeout), std::future_status::ready);
        const auto result = done.get();
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, code) << result.error().ToString();
        if (detail) {
            EXPECT_EQ(result.error().detail_code, *detail);
        }
    }

private:
    [[nodiscard]] TunnelFuture StartTunnel(decltype(&rdm::ProxyTunnel::EstablishHttpConnect) start,
                                           std::string username, std::string password) {
        const auto done = std::make_shared<std::promise<rdm::Result<void>>>();
        auto result = done->get_future();
        start(client_, kTargetHost, kTargetPort, std::move(username), std::move(password),
              [done](rdm::Result<void> status) { done->set_value(std::move(status)); });
        return result;
    }

    std::unique_ptr<rdm::IoContext> context_;
    std::shared_ptr<rdm::AsyncSocket> client_;
    TestSocket peer_;
};

TEST_F(ProxyTunnelTest, HttpConnectSendsTargetAndAccepts200) {
    auto done = StartHttp();
    const auto request = ReadHttpRequest();
    ASSERT_TRUE(request.ends_with("\r\n\r\n"));
    EXPECT_TRUE(request.starts_with("CONNECT target.test:443 HTTP/1.1\r\n"));
    EXPECT_NE(request.find("\r\nHost: target.test:443\r\n"), std::string::npos);
    EXPECT_EQ(request.find("Proxy-Authorization:"), std::string::npos);
    ASSERT_TRUE(Reply("HTTP/1.1 200 Connection Established\r\n\r\n"));
    ExpectSuccess(std::move(done));
}

TEST_F(ProxyTunnelTest, HttpConnectSendsBasicProxyAuthorization) {
    auto done = StartHttp("user", "pass");
    const auto request = ReadHttpRequest();
    ASSERT_TRUE(request.ends_with("\r\n\r\n"));
    EXPECT_NE(request.find("\r\nProxy-Authorization: Basic dXNlcjpwYXNz\r\n"), std::string::npos);
    ASSERT_TRUE(Reply("HTTP/1.1 200 Connection Established\r\n\r\n"));
    ExpectSuccess(std::move(done));
}

TEST_F(ProxyTunnelTest, HttpConnectReportsProxyAuthenticationRequired) {
    auto done = StartHttp();
    ASSERT_TRUE(ReadHttpRequest().ends_with("\r\n\r\n"));
    ASSERT_TRUE(Reply("HTTP/1.1 407 Proxy Authentication Required\r\n"
                      "Proxy-Authenticate: Basic realm=\"test\"\r\n\r\n"));
    ExpectError(std::move(done), rdm::ErrorCode::HttpStatus, 407);
}

TEST_F(ProxyTunnelTest, HttpConnectRejectsMalformedStatusLine) {
    auto done = StartHttp();
    ASSERT_TRUE(ReadHttpRequest().ends_with("\r\n\r\n"));
    ASSERT_TRUE(Reply("Not an HTTP response\r\n\r\n"));
    ExpectError(std::move(done), rdm::ErrorCode::ProtocolError);
}

TEST_F(ProxyTunnelTest, HttpConnectReportsEofBeforeHeadersComplete) {
    auto done = StartHttp();
    ASSERT_TRUE(ReadHttpRequest().ends_with("\r\n\r\n"));
    ASSERT_TRUE(Reply("HTTP/1.1 200 Connection Established\r\n"));
    ASSERT_EQ(FinishReply(), 0);
    ExpectError(std::move(done), rdm::ErrorCode::NetworkError);
}

TEST_F(ProxyTunnelTest, Socks5NoAuthAcceptsIpv4BindReply) {
    auto done = StartSocks();
    ASSERT_EQ(ReadBytes(3), "\x05\x01\x00"sv);
    ASSERT_TRUE(Reply("\x05\x00"sv));
    ASSERT_EQ(ReadBytes(kSocksConnect.size()), kSocksConnect);
    ASSERT_TRUE(Reply(kIpv4Bind));
    ExpectSuccess(std::move(done));
}

TEST_F(ProxyTunnelTest, Socks5UsernamePasswordAuthAcceptsDomainBindReply) {
    auto done = StartSocks("user", "pass");
    ASSERT_EQ(ReadBytes(4), "\x05\x02\x00\x02"sv);
    ASSERT_TRUE(Reply("\x05\x02"sv));
    ASSERT_EQ(ReadBytes(11), "\x01\x04"
                             "user"
                             "\x04"
                             "pass"sv);
    ASSERT_TRUE(Reply("\x01\x00"sv));
    ASSERT_EQ(ReadBytes(kSocksConnect.size()), kSocksConnect);
    ASSERT_TRUE(Reply("\x05\x00\x00\x03\x0a"
                      "proxy.test"
                      "\x1f\x90"sv));
    ExpectSuccess(std::move(done));
}

TEST_F(ProxyTunnelTest, Socks5UsernamePasswordAuthReportsRejectedCredentials) {
    auto done = StartSocks("user", "pass");
    ASSERT_EQ(ReadBytes(4), "\x05\x02\x00\x02"sv);
    ASSERT_TRUE(Reply("\x05\x02"sv));
    ASSERT_EQ(ReadBytes(11), "\x01\x04"
                             "user"
                             "\x04"
                             "pass"sv);
    ASSERT_TRUE(Reply("\x01\x01"sv));
    ExpectError(std::move(done), rdm::ErrorCode::PermissionDenied);
}

TEST_F(ProxyTunnelTest, Socks5RejectsUnexpectedNegotiationVersion) {
    auto done = StartSocks();
    ASSERT_EQ(ReadBytes(3), "\x05\x01\x00"sv);
    ASSERT_TRUE(Reply("\x04\x00"sv));
    ExpectError(std::move(done), rdm::ErrorCode::NetworkError);
}

TEST_F(ProxyTunnelTest, Socks5ReportsConnectRefusedReply) {
    auto done = StartSocks();
    ASSERT_EQ(ReadBytes(3), "\x05\x01\x00"sv);
    ASSERT_TRUE(Reply("\x05\x00"sv));
    ASSERT_EQ(ReadBytes(kSocksConnect.size()), kSocksConnect);
    ASSERT_TRUE(Reply("\x05\x05\x00\x01\x00\x00\x00\x00\x00\x00"sv));
    ExpectError(std::move(done), rdm::ErrorCode::NetworkError, 0x05);
}

} // namespace
