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
#include <filesystem>
#include <future>
#include <thread>
#include <vector>

#include "engine/download_task.hpp"
#include "os/dns.hpp"
#include "os/hash_cng.hpp"
#include "os/iocp.hpp"
#include "os/socket.hpp"
#include "support/test_server.hpp"

namespace {

class MiniSocks5Proxy {
public:
    ~MiniSocks5Proxy() { Stop(); }

    bool Start() {
        rdm::EnsureWinsockInitialized();
        listen_sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listen_sock_ == INVALID_SOCKET) {
            return false;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (bind(listen_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            listen(listen_sock_, SOMAXCONN) != 0) {
            return false;
        }
        int len = sizeof(addr);
        getsockname(listen_sock_, reinterpret_cast<sockaddr*>(&addr), &len);
        port_ = ntohs(addr.sin_port);
        thread_ = std::jthread([this](std::stop_token st) { Loop(st); });
        return true;
    }

    void Stop() {
        thread_.request_stop();
        if (listen_sock_ != INVALID_SOCKET) {
            closesocket(listen_sock_);
            listen_sock_ = INVALID_SOCKET;
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        workers_.clear();
    }

    std::uint16_t Port() const noexcept { return port_; }

private:
    void Loop(std::stop_token st) {
        while (!st.stop_requested()) {
            SOCKET c = accept(listen_sock_, nullptr, nullptr);
            if (c == INVALID_SOCKET) {
                break;
            }
            workers_.emplace_back([c](std::stop_token) { Handle(c); });
        }
    }

    static void Handle(SOCKET c) {
        unsigned char buf[512]{};
        if (recv(c, reinterpret_cast<char*>(buf), 3, MSG_WAITALL) < 3) {
            closesocket(c);
            return;
        }
        const unsigned char resp[2]{0x05, 0x00};
        send(c, reinterpret_cast<const char*>(resp), 2, 0);

        if (recv(c, reinterpret_cast<char*>(buf), 5, MSG_WAITALL) < 5) {
            closesocket(c);
            return;
        }
        const std::size_t host_len = buf[4];
        if (recv(c, reinterpret_cast<char*>(buf + 5), static_cast<int>(host_len + 2),
                 MSG_WAITALL) < static_cast<int>(host_len + 2)) {
            closesocket(c);
            return;
        }
        const std::string host(reinterpret_cast<const char*>(buf + 5), host_len);
        const std::uint16_t port =
            static_cast<std::uint16_t>((buf[5 + host_len] << 8U) | buf[5 + host_len + 1]);

        SOCKET upstream = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(port);
        inet_pton(AF_INET, host.c_str(), &dst.sin_addr);
        if (connect(upstream, reinterpret_cast<sockaddr*>(&dst), sizeof(dst)) != 0) {
            closesocket(upstream);
            closesocket(c);
            return;
        }
        const unsigned char ok_reply[10]{0x05, 0x00, 0x00, 0x01, 127, 0, 0, 1, 0, 0};
        send(c, reinterpret_cast<const char*>(ok_reply), 10, 0);

        auto pump = [](SOCKET from, SOCKET to) {
            char tmp[8192];
            for (;;) {
                int n = recv(from, tmp, sizeof(tmp), 0);
                if (n <= 0) {
                    shutdown(to, SD_SEND);
                    break;
                }
                int off = 0;
                while (off < n) {
                    int s = send(to, tmp + off, n - off, 0);
                    if (s <= 0) {
                        return;
                    }
                    off += s;
                }
            }
        };
        std::jthread t1([=](std::stop_token) { pump(c, upstream); });
        pump(upstream, c);
        t1.join();
        closesocket(upstream);
        closesocket(c);
    }

    SOCKET listen_sock_{INVALID_SOCKET};
    std::uint16_t port_{0};
    std::jthread thread_;
    std::vector<std::jthread> workers_;
};

} // namespace

TEST(PoliciesIntegrationTest, EnforcesChecksumMirrorsRefreshUrlSpeedLimitAndSocks5) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_policies";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    constexpr std::uint64_t kSize = 1024ULL * 1024ULL;
    std::vector<std::byte> expected_data(kSize);
    rdm::testing::FillPattern(0, expected_data);
    const std::string sha256 =
        rdm::CngHash::ComputeHex(rdm::HashAlgorithm::Sha256, expected_data).value();

    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = kSize;
    route.etag = "\"pol\"";
    server.SetRoute("/good.bin", route);

    rdm::testing::RouteConfig expired_route;
    expired_route.fail_status = 403;
    expired_route.fail_count = 10;
    server.SetRoute("/expired.bin", expired_route);
    ASSERT_TRUE(server.Start());

    // 1. Mirror failover + SHA-256 checksum match
    {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/missing_primary.bin");
        cfg.mirrors = {server.UrlFor("/good.bin")};
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "mirror_ok.bin";
        cfg.expected_checksum = "sha256:" + sha256;
        cfg.retry_policy.max_attempts = 2;
        cfg.retry_policy.base_delay = std::chrono::milliseconds(10);

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
    }

    // 2. Checksum mismatch fails with HashMismatch
    {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/good.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "bad_hash.bin";
        cfg.expected_checksum =
            "sha256:0000000000000000000000000000000000000000000000000000000000000000";

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, rdm::ErrorCode::HashMismatch);
    }

    // 3. RefreshUrl recovers after 403 expiration
    {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/expired.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "refreshed.bin";
        cfg.retry_policy.max_attempts = 0;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done1;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done1.set_value(std::move(res)); });
        auto r1 = done1.get_future().get();
        ASSERT_FALSE(r1.has_value());
        EXPECT_EQ(r1.error().code, rdm::ErrorCode::HttpStatus);

        ASSERT_TRUE(task->RefreshUrl(server.UrlFor("/good.bin")).has_value());
        std::promise<rdm::Result<std::filesystem::path>> done2;
        task->Resume([&](rdm::Result<std::filesystem::path> res) { done2.set_value(std::move(res)); });
        auto r2 = done2.get_future().get();
        ASSERT_TRUE(r2.has_value()) << r2.error().ToString();
    }

    // 4. Speed limit + SOCKS5 proxy
    {
        MiniSocks5Proxy proxy;
        ASSERT_TRUE(proxy.Start());

        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/good.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "proxied.bin";
        cfg.max_connections = 1;
        cfg.speed_limit_bps = 1024ULL * 1024ULL; // 1 MiB/s -> ~1s for 1 MiB (minus initial burst)
        cfg.proxy.mode = rdm::ProxyMode::Socks5;
        cfg.proxy.host = "127.0.0.1";
        cfg.proxy.port = proxy.Port();

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
        proxy.Stop();
    }

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}
