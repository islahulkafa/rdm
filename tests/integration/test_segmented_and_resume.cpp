#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <thread>
#include <vector>

#include "engine/download_task.hpp"
#include "engine/resume_file.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "os/paths.hpp"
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

TEST(SegmentedIntegrationTest, RejectsKnownSizeBeforeCreatingPartFile) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(4ULL * 1024ULL * 1024ULL);

    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_disk_preflight";
    std::filesystem::remove_all(out_dir);
    const auto nested = out_dir / "missing" / "nested";

    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    // Advertise a large sparse-compatible length, but stop sending after two small chunks.
    constexpr std::uint64_t kDeclaredSize = 8ULL * 1024ULL * 1024ULL * 1024ULL * 1024ULL;
    const auto disk = rdm::QueryDiskSpace(out_dir.parent_path());
    ASSERT_TRUE(disk);
    if (disk->available_bytes >= kDeclaredSize) {
        GTEST_SKIP() << "Fixture requires less than 8 TiB available in the temp directory";
    }
    route.body_size = kDeclaredSize;
    route.throttle_bps = 1024ULL * 1024ULL;
    route.rst_after_bytes = 128ULL * 1024ULL;
    server.SetRoute("/range.bin", route);
    route.support_ranges = false;
    server.SetRoute("/sequential.bin", route);
    ASSERT_TRUE(server.Start());

    for (const auto* const path : {"/range.bin", "/sequential.bin"}) {
        SCOPED_TRACE(path);
        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor(path);
        cfg.output_dir = nested;
        cfg.preferred_filename = "oversized.bin";
        cfg.max_connections = 1;
        cfg.retry_policy.max_attempts = 0;

        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> done;
        task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
        const auto result = done.get_future().get();
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().code, rdm::ErrorCode::DiskFull) << result.error().ToString();
        EXPECT_FALSE(std::filesystem::exists(nested / "oversized.bin.part"));
        std::filesystem::remove_all(out_dir);
    }

    ctx->Stop();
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

namespace {
using namespace std::chrono_literals;

bool WaitForSnapshot(const std::shared_ptr<rdm::DownloadTask>& task, auto predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    do {
        if (predicate(task->Snapshot())) {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

TEST(SegmentedIntegrationTest, ResumesWhenServerReturnsFullBodyForMatchingIfRange) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = 4096;
    route.etag = "\"stable\"";
    route.require_if_match_instead_of_if_range = true;
    server.SetRoute("/range.bin", route);
    ASSERT_TRUE(server.Start());

    rdm::DownloadConfig cfg;
    cfg.url = server.UrlFor("/range.bin");
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_if_range_compat";
    cfg.resume_part_path = cfg.output_dir / "range.bin.part";
    cfg.max_connections = 1;
    cfg.restart_on_resource_change = false;
    std::filesystem::remove_all(cfg.output_dir);
    std::filesystem::create_directories(cfg.output_dir);
    std::vector<std::byte> prefix(1024);
    rdm::testing::FillPattern(0, prefix);
    {
        std::ofstream part(cfg.resume_part_path, std::ios::binary);
        part.write(reinterpret_cast<const char*>(prefix.data()),
                   static_cast<std::streamsize>(prefix.size()));
    }
    rdm::ResumeState checkpoint;
    checkpoint.original_url = cfg.url;
    checkpoint.etag = route.etag;
    checkpoint.has_total_size = true;
    checkpoint.total_size = route.body_size;
    checkpoint.durable.Insert(0, prefix.size());
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(cfg.output_dir / "range.bin.part.ctl", checkpoint));
    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    task->Start();
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& snapshot) {
        return snapshot.state == rdm::TaskState::Completed || snapshot.state == rdm::TaskState::Failed;
    }));
    ASSERT_EQ(task->Snapshot().state, rdm::TaskState::Completed);
    EXPECT_EQ(server.RequestCount("/range.bin"), 2U);
    VerifyPatternFile(task->Snapshot().final_path, route.body_size);
    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}

TEST(SegmentedIntegrationTest, RefreshAddressResumesValidatedPartWithNewHeaders) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = 4ULL * 1024ULL * 1024ULL;
    route.etag = "\"stable\"";
    route.throttle_bps = 2ULL * 1024ULL * 1024ULL;
    server.SetRoute("/v1.bin", route);
    ASSERT_TRUE(server.Start());
    rdm::DownloadConfig cfg;
    cfg.url = server.UrlFor("/v1.bin");
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_refresh_part";
    std::filesystem::remove_all(cfg.output_dir);
    std::filesystem::create_directories(cfg.output_dir);
    cfg.max_connections = 1;
    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    task->Start();
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) { return s.durable_bytes > 0; }));
    task->Pause();
    const auto paused = task->Snapshot();
    ASSERT_EQ(paused.state, rdm::TaskState::Paused);
    auto expired = route;
    expired.fail_status = 403;
    expired.fail_count = 100;
    server.SetRoute("/v1.bin", expired);
    const auto referer = server.UrlFor("/page");
    route.required_headers = {{"referer", referer}, {"cookie", "session=fresh"},
                              {"user-agent", "Browser/2"}, {"if-range", route.etag}};
    server.SetRoute("/v2.bin", route);
    const auto fresh = server.UrlFor("/v2.bin");
    task->RefreshAddress(fresh, referer, "session=fresh", "Browser/2");
    task->Resume();
    const auto resumed = task->Snapshot();
    EXPECT_EQ(resumed.final_url, fresh);
    EXPECT_EQ(resumed.part_path, paused.part_path);
    EXPECT_GE(resumed.durable_bytes, paused.durable_bytes);
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) {
        return s.state == rdm::TaskState::Completed || s.state == rdm::TaskState::Failed;
    }));
    ASSERT_EQ(task->Snapshot().state, rdm::TaskState::Completed);
    EXPECT_EQ(server.RequestCount("/v1.bin"), 1U);
    VerifyPatternFile(task->Snapshot().final_path, route.body_size);
    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}

TEST(SegmentedIntegrationTest, RefreshAddressDoesNotMixChangedObjects) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = 4096;
    route.honor_if_range = false;
    route.required_headers = {{"user-agent", "Browser/1"}};
    route.forbidden_headers = {"X-Private", "Authorization"};
    ASSERT_TRUE(server.Start());
    rdm::DownloadConfig cfg;
    cfg.url = "https://original.invalid/old";
    cfg.user_agent = "Browser/1";
    cfg.extra_headers = {{"X-Private", "old"}};
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_refresh_changed";
    cfg.preferred_filename = "download";
    cfg.resume_part_path = cfg.output_dir / "download.part";
    cfg.max_connections = 4;
    for (const std::string etag : {"\"old\"", "", "\"ignored\"", "\"missing\"", "\"same-url\""}) {
        if (etag == "\"same-url\"") {
            cfg.url = server.UrlFor("/fresh");
            cfg.extra_headers.clear();
            route.required_headers["cookie"] = "session=new";
        }
        route.etag = etag == "\"missing\"" ? "" : "\"new\"";
        route.honor_if_range = etag == "\"ignored\"";
        server.SetRoute("/fresh", route);
        std::filesystem::remove_all(cfg.output_dir);
        std::filesystem::create_directories(cfg.output_dir);
        const std::string original(route.body_size, 'x');
        std::ofstream(cfg.resume_part_path, std::ios::binary) << original;
        rdm::ResumeState rs;
        rs.original_url = cfg.url;
        rs.final_url = cfg.url;
        rs.has_total_size = true;
        rs.total_size = route.body_size;
        rs.etag = etag;
        rs.durable.Insert(0, 4);
        rs.durable.Insert(64, 128);
        ASSERT_TRUE(rdm::SaveResumeFileAtomic(cfg.output_dir / "download.part.ctl", rs));
        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        task->RefreshAddress(server.UrlFor("/fresh"), {}, "session=new", {});
        for (int attempt = 0; attempt < 2; ++attempt) {
            task->Resume();
            ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) {
                return s.state == rdm::TaskState::Completed || s.state == rdm::TaskState::Failed;
            }));
            const auto failed = task->Snapshot();
            ASSERT_EQ(failed.state, rdm::TaskState::Failed);
            ASSERT_TRUE(failed.last_error);
            EXPECT_EQ(failed.last_error->code, rdm::ErrorCode::ResourceChanged);
            task->Pause();
            const auto saved = rdm::LoadResumeFile(cfg.output_dir / "download.part.ctl");
            ASSERT_TRUE(saved);
            EXPECT_EQ(saved->original_url, cfg.url);
            EXPECT_EQ(saved->etag, etag);
            EXPECT_EQ(saved->durable.TotalBytes(), 68U);
            std::ifstream file(cfg.resume_part_path, std::ios::binary);
            ASSERT_TRUE(file);
            EXPECT_EQ(std::string(std::istreambuf_iterator<char>(file), {}), original);
        }
    }
    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}

TEST(SegmentedIntegrationTest, DiskFullResumeLeavesThePartAndCheckpointIntact) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(4ULL * 1024ULL * 1024ULL);
    rdm::DownloadConfig cfg;
    cfg.url = "https://original.invalid/file";
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_test_resume_disk_preflight";
    cfg.resume_part_path = cfg.output_dir / "file.part";
    std::filesystem::remove_all(cfg.output_dir);
    std::filesystem::create_directories(cfg.output_dir);
    std::ofstream(cfg.resume_part_path, std::ios::binary) << "part";

    rdm::ResumeState rs;
    rs.original_url = cfg.url;
    rs.final_url = cfg.url;
    rs.has_total_size = true;
    rs.total_size = std::numeric_limits<std::uint64_t>::max();
    rs.etag = "\"original\"";
    rs.durable.Insert(0, 4);
    const auto ctl = cfg.output_dir / "file.part.ctl";
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(ctl, rs));

    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    std::promise<rdm::Result<std::filesystem::path>> done;
    task->Start([&](rdm::Result<std::filesystem::path> res) { done.set_value(std::move(res)); });
    const auto result = done.get_future().get();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, rdm::ErrorCode::DiskFull) << result.error().ToString();
    EXPECT_EQ(std::filesystem::file_size(cfg.resume_part_path), 4U);
    const auto saved = rdm::LoadResumeFile(ctl);
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved->durable.TotalBytes(), 4U);
    EXPECT_EQ(saved->total_size, rs.total_size);

    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}

TEST(SegmentedIntegrationTest, RejectsMissingOrTruncatedDurablePartBeforePreallocation) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::DownloadConfig cfg;
    cfg.url = "https://original.invalid/old";
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_short_part";
    cfg.resume_part_path = cfg.output_dir / "file.part";
    std::filesystem::remove_all(cfg.output_dir);
    std::filesystem::create_directories(cfg.output_dir);
    rdm::ResumeState rs;
    rs.original_url = cfg.url;
    rs.final_url = cfg.url;
    rs.has_total_size = true;
    rs.total_size = 128;
    rs.etag = "\"original\"";
    rs.durable.Insert(0, 128);
    const auto ctl = cfg.output_dir / "file.part.ctl";
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(ctl, rs));
    for (const bool truncated : {false, true}) {
        if (truncated) {
            std::ofstream(cfg.resume_part_path, std::ios::binary) << "junk";
        }
        auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
        task->Resume();
        ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) {
            return s.state == rdm::TaskState::Completed || s.state == rdm::TaskState::Failed;
        }));
        ASSERT_EQ(task->Snapshot().state, rdm::TaskState::Failed);
        EXPECT_TRUE(std::filesystem::exists(ctl));
        EXPECT_FALSE(std::filesystem::exists(cfg.output_dir / "file"));
        EXPECT_EQ(std::filesystem::exists(cfg.resume_part_path), truncated);
        if (truncated) {
            EXPECT_EQ(std::filesystem::file_size(cfg.resume_part_path), 4U);
        }
    }
    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}

TEST(SegmentedIntegrationTest, CrossOriginMirrorDoesNotReceivePrivateHeaders) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::testing::TestServer primary;
    rdm::testing::TestServer mirror;
    rdm::testing::RouteConfig route;
    route.body_size = 4096;
    route.forbidden_headers = {"X-Private", "Cookie", "Authorization"};
    mirror.SetRoute("/file", route);
    ASSERT_TRUE(primary.Start());
    ASSERT_TRUE(mirror.Start());
    rdm::DownloadConfig cfg;
    cfg.url = primary.UrlFor("/missing");
    cfg.mirrors = {mirror.UrlFor("/file")};
    cfg.cookies = "session=primary";
    cfg.extra_headers = {{"X-Private", "primary"}};
    cfg.retry_policy.base_delay = 10ms;
    cfg.null_sink = true;
    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    task->Start();
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) {
        return s.state == rdm::TaskState::Completed || s.state == rdm::TaskState::Failed;
    }));
    EXPECT_EQ(task->Snapshot().state, rdm::TaskState::Completed);
    EXPECT_EQ(mirror.RequestCount("/file"), 1U);
    ctx->Stop();
}

TEST(SegmentedIntegrationTest, RateLimitRecoversAndResumeResetsConnectionLimit) {
    auto ctx = rdm::IoContext::Create(2).value();
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL);
    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = 16ULL * 1024ULL * 1024ULL;
    route.throttle_bps = 512ULL * 1024ULL;
    route.fail_status = 429;
    route.fail_count = 1;
    route.retry_after_sec = 1;
    route.etag = "\"rate\"";
    server.SetRoute("/limited", route);
    ASSERT_TRUE(server.Start());
    rdm::DownloadConfig cfg;
    cfg.url = server.UrlFor("/limited");
    cfg.output_dir = std::filesystem::temp_directory_path() / "rdm_rate_recovery";
    std::filesystem::remove_all(cfg.output_dir);
    std::filesystem::create_directories(cfg.output_dir);
    cfg.max_connections = 4;
    cfg.rate_limit_recovery_interval = 100ms;
    cfg.retry_policy.base_delay = 10ms;
    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    const auto start = std::chrono::steady_clock::now();
    task->Start();
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) { return s.max_connections == 2; }));
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) { return s.active_connections == 2; }));
    EXPECT_GE(std::chrono::steady_clock::now() - start, 950ms);
    ASSERT_TRUE(WaitForSnapshot(task, [](const auto& s) {
        return s.max_connections == 3 && s.active_connections == 3;
    }));
    task->Pause();
    task->Resume();
    EXPECT_EQ(task->Snapshot().max_connections, 4U);
    task->Cancel(true);
    ctx->Stop();
    std::filesystem::remove_all(cfg.output_dir);
}
} // namespace
