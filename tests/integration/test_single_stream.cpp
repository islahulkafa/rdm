#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <future>
#include <vector>

#include "engine/download_task.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "support/test_server.hpp"

namespace {

std::vector<std::byte> ReadWholeFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    EXPECT_TRUE(f.is_open());
    const auto sz = static_cast<std::size_t>(f.tellg());
    f.seekg(0);
    std::vector<std::byte> buf(sz);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

} // namespace

TEST(SingleStreamIntegrationTest, DownloadsHttpHttpsRedirectsChunkedAndNoRange) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_single_stream";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    // 1. Plain HTTP with redirect + Content-Disposition
    {
        rdm::testing::TestServer server;
        rdm::testing::RouteConfig redir;
        redir.redirect_to = "/real";
        redir.redirect_status = 302;
        server.SetRoute("/start", redir);

        rdm::testing::RouteConfig target;
        target.body_size = 512ULL * 1024ULL;
        target.content_disposition = R"(attachment; filename="ubuntu.iso")";
        server.SetRoute("/real", target);
        ASSERT_TRUE(server.Start());

        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/start");
        cfg.output_dir = out_dir;
        cfg.max_connections = 1;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
        EXPECT_EQ(res->filename(), "ubuntu.iso");
        const auto data = ReadWholeFile(*res);
        ASSERT_EQ(data.size(), 512ULL * 1024ULL);
        for (std::size_t i = 0; i < data.size(); ++i) {
            ASSERT_EQ(data[i], rdm::testing::PatternByteAt(i));
        }
    }

    // 2. HTTPS + chunked + no-Range + Basic Auth
    {
        rdm::testing::TestServer server(
            rdm::testing::TestServerOptions{.use_tls = true, .tls_cn = "localhost"});
        rdm::testing::RouteConfig route;
        route.body_size = 300000;
        route.support_ranges = false;
        route.chunked = true;
        route.basic_user = "bob";
        route.basic_pass = "s3cr3t";
        server.SetRoute("/stream", route);
        ASSERT_TRUE(server.Start());

        rdm::DownloadConfig cfg;
        cfg.url = std::format("https://bob:s3cr3t@localhost:{}/stream", server.Port());
        cfg.output_dir = out_dir;
        cfg.max_connections = 4; // Must gracefully degrade to 1 when server lacks Range/content-length.
        const auto cert = server.CertificateDer();
        cfg.tls.extra_trust_roots.emplace_back(cert.begin(), cert.end());

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
        const auto data = ReadWholeFile(*res);
        ASSERT_EQ(data.size(), 300000U);
        for (std::size_t i = 0; i < data.size(); ++i) {
            ASSERT_EQ(data[i], rdm::testing::PatternByteAt(i));
        }
    }

    // 3. 404 and bad certificate fail cleanly
    {
        rdm::testing::TestServer server;
        ASSERT_TRUE(server.Start());

        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/missing.bin");
        cfg.output_dir = out_dir;
        cfg.retry_policy.max_attempts = 0;
        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, rdm::ErrorCode::HttpStatus);
        EXPECT_EQ(res.error().detail_code, 404);
    }

    {
        rdm::testing::TestServer server(
            rdm::testing::TestServerOptions{.use_tls = true, .tls_cn = "localhost"});
        rdm::testing::RouteConfig route;
        route.body_size = 1024;
        server.SetRoute("/a", route);
        ASSERT_TRUE(server.Start());

        rdm::DownloadConfig cfg;
        cfg.url = std::format("https://localhost:{}/a", server.Port());
        cfg.output_dir = out_dir;
        cfg.retry_policy.max_attempts = 0;
        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_FALSE(res.has_value());
        EXPECT_EQ(res.error().code, rdm::ErrorCode::TlsError);
    }

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}
