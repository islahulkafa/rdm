#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>
#include <vector>

#include "engine/download_task.hpp"
#include "engine/resume_file.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "support/test_server.hpp"

namespace {

void VerifyPatternFile(const std::filesystem::path& p, std::uint64_t expected_size) {
    std::ifstream f(p, std::ios::binary | std::ios::ate);
    ASSERT_TRUE(f.is_open()) << p.string();
    const auto sz = static_cast<std::uint64_t>(f.tellg());
    ASSERT_EQ(sz, expected_size);
    f.seekg(0);
    std::vector<std::byte> buf(1024ULL * 1024ULL);
    std::uint64_t off = 0;
    while (off < sz) {
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), sz - off));
        f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
        ASSERT_EQ(static_cast<std::size_t>(f.gcount()), want);
        for (std::size_t i = 0; i < want; ++i) {
            ASSERT_EQ(buf[i], rdm::testing::PatternByteAt(off + i)) << "at offset " << (off + i);
        }
        off += want;
    }
}

} // namespace

TEST(SegmentedIntegrationTest, DownloadsWith1_4_8_And_32Connections) {
    auto ctx = rdm::IoContext::Create(4).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(64ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_segmented";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    constexpr std::uint64_t kSize = 32ULL * 1024ULL * 1024ULL;
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = kSize;
    route.etag = "\"seg-v1\"";
    server.SetRoute("/big.bin", route);
    ASSERT_TRUE(server.Start());

    for (std::uint32_t conns : {1U, 4U, 8U, 32U}) {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/big.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = std::format("big_{}.bin", conns);
        cfg.max_connections = conns;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << "conns=" << conns << " err=" << res.error().ToString();
        VerifyPatternFile(*res, kSize);
    }

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}

TEST(SegmentedIntegrationTest, PauseResumeIfRangeAndCorruptCtlFallback) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_resume";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    constexpr std::uint64_t kSize = 8ULL * 1024ULL * 1024ULL;
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = kSize;
    route.etag = "\"res-v1\"";
    route.throttle_bps = 2ULL * 1024ULL * 1024ULL;
    server.SetRoute("/resume.bin", route);
    ASSERT_TRUE(server.Start());

    std::filesystem::path part_path;
    {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/resume.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "resume.bin";
        cfg.max_connections = 4;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        task->Start();

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            const auto snap = task->Snapshot();
            if (snap.durable_bytes >= 1024ULL * 1024ULL) {
                part_path = snap.part_path;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        ASSERT_FALSE(part_path.empty());
        task->Pause();
    }

    std::filesystem::path ctl_path = part_path;
    ctl_path += L".ctl";
    ASSERT_TRUE(std::filesystem::exists(part_path));
    ASSERT_TRUE(std::filesystem::exists(ctl_path));

    auto loaded = rdm::LoadResumeFile(ctl_path);
    ASSERT_TRUE(loaded.has_value()) << loaded.error().ToString();
    EXPECT_EQ(loaded->total_size, kSize);
    EXPECT_GT(loaded->durable.TotalBytes(), 0U);

    // Resume from .part + .part.ctl
    {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/resume.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "resume.bin";
        cfg.resume_part_path = part_path;
        cfg.max_connections = 4;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
        VerifyPatternFile(*res, kSize);
        EXPECT_FALSE(std::filesystem::exists(ctl_path));
    }

    // Corrupt .part.ctl -> LoadResumeFile detects CRC mismatch and DownloadTask falls back safely.
    {
        const auto corrupt_part = out_dir / "corrupt.bin.part";
        const auto corrupt_ctl = out_dir / "corrupt.bin.part.ctl";
        {
            std::ofstream f(corrupt_part, std::ios::binary);
            f << "junk";
        }
        {
            std::ofstream f(corrupt_ctl, std::ios::binary);
            f << "RDMC_CORRUPT_HEADER_BYTES";
        }
        EXPECT_FALSE(rdm::LoadResumeFile(corrupt_ctl).has_value());

        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/resume.bin");
        cfg.output_dir = out_dir;
        cfg.preferred_filename = "corrupt_clean.bin";
        cfg.resume_part_path = corrupt_part;
        cfg.max_connections = 4;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << res.error().ToString();
        VerifyPatternFile(*res, kSize);
    }

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}

TEST(SegmentedIntegrationTest, RecoversFromMidstreamResetAndServer429Limits) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_faults";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    constexpr std::uint64_t kSize = 4ULL * 1024ULL * 1024ULL;
    rdm::testing::TestServer server;

    rdm::testing::RouteConfig rst_route;
    rst_route.body_size = kSize;
    rst_route.rst_after_bytes = 256ULL * 1024ULL;
    rst_route.rst_count = 2;
    rst_route.etag = "\"rst\"";
    server.SetRoute("/rst.bin", rst_route);

    rdm::testing::RouteConfig rate_route;
    rate_route.body_size = kSize;
    rate_route.fail_status = 429;
    rate_route.fail_count = 2;
    rate_route.retry_after_sec = 0;
    rate_route.etag = "\"429\"";
    server.SetRoute("/429.bin", rate_route);

    ASSERT_TRUE(server.Start());

    for (const auto* path : {"/rst.bin", "/429.bin"}) {
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor(path);
        cfg.output_dir = out_dir;
        cfg.max_connections = 4;
        cfg.retry_policy.base_delay = std::chrono::milliseconds(50);

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        auto res = done.get_future().get();
        ASSERT_TRUE(res.has_value()) << path << ": " << res.error().ToString();
        VerifyPatternFile(*res, kSize);
    }

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}

TEST(SegmentedIntegrationTest, SameTaskPauseAndResumeReusesPartFile) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_same_task_resume";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    constexpr std::uint64_t kSize = 8ULL * 1024ULL * 1024ULL;
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = kSize;
    route.etag = "\"same-v1\"";
    route.throttle_bps = 2ULL * 1024ULL * 1024ULL;
    server.SetRoute("/same-resume.bin", route);
    ASSERT_TRUE(server.Start());

    rdm::DownloadConfig cfg;
    cfg.url = server.UrlFor("/same-resume.bin");
    cfg.output_dir = out_dir;
    cfg.preferred_filename = "same-resume.bin";
    cfg.max_connections = 4;

    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    std::promise<rdm::Result<std::filesystem::path>> done;
    task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (task->Snapshot().durable_bytes >= 1024ULL * 1024ULL) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    task->Pause();
    const auto paused_snap = task->Snapshot();
    ASSERT_GE(paused_snap.durable_bytes, 1024ULL * 1024ULL);
    ASSERT_FALSE(paused_snap.part_path.empty());
    const std::uint64_t hits_before = server.RequestCount("/same-resume.bin");

    task->Resume();
    const auto resume_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    rdm::TaskSnapshot resumed_snap;
    while (std::chrono::steady_clock::now() < resume_deadline) {
        resumed_snap = task->Snapshot();
        if (resumed_snap.state == rdm::TaskState::Downloading) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(resumed_snap.state, rdm::TaskState::Downloading);
    EXPECT_EQ(resumed_snap.part_path, paused_snap.part_path);
    EXPECT_GE(resumed_snap.durable_bytes, paused_snap.durable_bytes);

    auto res = done.get_future().get();
    ASSERT_TRUE(res.has_value()) << res.error().ToString();
    VerifyPatternFile(*res, kSize);
    EXPECT_GT(server.RequestCount("/same-resume.bin"), hits_before);

    ctx->Stop();
    std::filesystem::remove_all(out_dir);
}
