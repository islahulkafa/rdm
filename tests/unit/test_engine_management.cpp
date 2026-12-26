#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include "engine/batch_parser.hpp"
#include "engine/engine.hpp"
#include "engine/library_store.hpp"
#include "engine/queue.hpp"
#include "engine/scheduler.hpp"
#include "engine/settings.hpp"
#include "support/fake_clock.hpp"

TEST(SettingsAndLibraryTest, RoundTripsAtomicAndKeepsBackupOnCorruption) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_store";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto settings_path = dir / "settings.json";
    rdm::AppSettings s = rdm::AppSettings::Defaults(dir);
    s.max_concurrent_downloads = 5;
    s.global_speed_limit_bps = 2'500'000;
    s.proxy.mode = rdm::ProxyMode::Socks5;
    s.proxy.host = "127.0.0.1";
    s.proxy.port = 1080;
    ASSERT_TRUE(rdm::SaveSettingsAtomic(settings_path, s).has_value());

    auto loaded_s = rdm::LoadSettings(settings_path, dir);
    ASSERT_TRUE(loaded_s.has_value()) << loaded_s.error().ToString();
    EXPECT_EQ(loaded_s->max_concurrent_downloads, 5U);
    EXPECT_EQ(loaded_s->global_speed_limit_bps, 2'500'000U);
    EXPECT_EQ(loaded_s->proxy.mode, rdm::ProxyMode::Socks5);
    EXPECT_EQ(loaded_s->proxy.port, 1080U);
    EXPECT_EQ(loaded_s->CategorizeFilename("movie.mkv"), "Video");
    EXPECT_EQ(loaded_s->CategorizeFilename("archive.tar.gz"), "Compressed");

    const auto lib_path = dir / "downloads.json";
    rdm::DownloadRecord rec;
    rec.id = 7;
    rec.url = "https://example.com/a.zip";
    rec.filename = "a.zip";
    rec.category = "Compressed";
    rec.state = rdm::TaskState::Paused;
    rec.total_size = 4096;
    rec.downloaded_bytes = 1024;
    ASSERT_TRUE(rdm::SaveLibraryAtomic(lib_path, std::vector<rdm::DownloadRecord>{rec}).has_value());

    auto loaded_lib = rdm::LoadLibrary(lib_path);
    ASSERT_TRUE(loaded_lib.has_value());
    ASSERT_EQ(loaded_lib->size(), 1U);
    EXPECT_EQ((*loaded_lib)[0].id, 7U);
    EXPECT_EQ((*loaded_lib)[0].filename, "a.zip");

    // Corrupt file -> keeps .bak and returns parse error.
    {
        std::ofstream f(lib_path, std::ios::trunc);
        f << "{not valid json";
    }
    auto corrupt_res = rdm::LoadLibrary(lib_path);
    EXPECT_FALSE(corrupt_res.has_value());
    std::filesystem::path bak = lib_path;
    bak += L".bak";
    EXPECT_TRUE(std::filesystem::exists(bak));

    std::filesystem::remove_all(dir);
}

TEST(QueueAndSchedulerTest, RespectsConcurrencyPriorityAndFakeClockWindows) {
    rdm::DownloadQueue q(2);
    q.Enqueue(1, rdm::DownloadPriority::Low);
    q.Enqueue(2, rdm::DownloadPriority::High);
    q.Enqueue(3, rdm::DownloadPriority::Normal);

    auto batch = q.SelectToStart(/*currently_active=*/0);
    ASSERT_EQ(batch.size(), 2U);
    EXPECT_EQ(batch[0], 2U);
    EXPECT_EQ(batch[1], 3U);

    rdm::testing::FakeClock clock;
    // Set wall clock to 2026-12-15 08:00:00 UTC (Tuesday)
    const auto base = std::chrono::sys_days{std::chrono::year{2026} / 12 / 15};
    clock.SetWall(base + std::chrono::hours(8));

    rdm::SchedulerSettings sched_cfg;
    sched_cfg.enabled = true;
    sched_cfg.start_minute = 8 * 60;
    sched_cfg.stop_minute = 10 * 60;
    sched_cfg.days_mask = 0x7F; // every day
    sched_cfg.post_action = rdm::PostQueueAction::Sleep;

    rdm::QueueScheduler sched(clock);
    sched.Configure(sched_cfg);
    auto d1 = sched.Evaluate(/*active=*/0, /*queued=*/2);
    EXPECT_TRUE(d1.start_queue);

    // Move to 10:05 -> stop window
    clock.SetWall(base + std::chrono::hours(10) + std::chrono::minutes(5));
    auto d2 = sched.Evaluate(/*active=*/1, /*queued=*/0);
    EXPECT_TRUE(d2.stop_queue);
}

TEST(QueuePriorityTest, SetsPriorityAndMovesQueuedItemToFront) {
    rdm::DownloadQueue q(1);
    q.Enqueue(1, rdm::DownloadPriority::Normal);
    q.Enqueue(2, rdm::DownloadPriority::Normal);
    q.Enqueue(3, rdm::DownloadPriority::Low);

    EXPECT_TRUE(q.SetPriority(3, rdm::DownloadPriority::High));
    EXPECT_TRUE(q.MoveToFront(2));
    auto first = q.SelectToStart(0);
    ASSERT_EQ(first.size(), 1U);
    EXPECT_EQ(first[0], 3U);

    auto second = q.SelectToStart(0);
    ASSERT_EQ(second.size(), 1U);
    EXPECT_EQ(second[0], 2U);

    auto third = q.SelectToStart(0);
    ASSERT_EQ(third.size(), 1U);
    EXPECT_EQ(third[0], 1U);
    EXPECT_FALSE(q.SetPriority(999, rdm::DownloadPriority::High));
    EXPECT_FALSE(q.MoveToFront(999));
}

TEST(BatchParserTest, ExpandsWildcardsParsesEf2AndExportsRoundTrip) {
    const auto padded = rdm::ExpandWildcardUrl("https://example.com/part[01-03].bin");
    ASSERT_EQ(padded.size(), 3U);
    EXPECT_EQ(padded[0], "https://example.com/part01.bin");
    EXPECT_EQ(padded[2], "https://example.com/part03.bin");

    const auto alpha = rdm::ExpandWildcardUrl("https://example.com/vol-[a-c]/[1-2].zip");
    ASSERT_EQ(alpha.size(), 6U);
    EXPECT_EQ(alpha[0], "https://example.com/vol-a/1.zip");
    EXPECT_EQ(alpha[5], "https://example.com/vol-c/2.zip");

    const auto capped = rdm::ExpandWildcardUrl("https://example.com/f[0001-1500].bin", 10);
    EXPECT_EQ(capped.size(), 10U);

    const std::string ef2 =
        "<\n"
        "https://example.com/a.zip\n"
        "referer: https://example.com/page\n"
        "cookie: sid=abc\n"
        "filename: custom.zip\n"
        ">\n"
        "# comment line\n"
        "https://example.com/b[1-2].iso\n"
        "not-a-url\n";
    const auto parsed = rdm::ParseBatchText(ef2);
    ASSERT_EQ(parsed.entries.size(), 3U);
    EXPECT_EQ(parsed.invalid_lines, 1U);
    EXPECT_EQ(parsed.entries[0].url, "https://example.com/a.zip");
    EXPECT_EQ(parsed.entries[0].referer, "https://example.com/page");
    EXPECT_EQ(parsed.entries[0].cookies, "sid=abc");
    EXPECT_EQ(parsed.entries[0].filename, "custom.zip");
    EXPECT_EQ(parsed.entries[1].url, "https://example.com/b1.iso");
    EXPECT_EQ(parsed.entries[2].url, "https://example.com/b2.iso");

    std::vector<rdm::DownloadRecord> recs(2);
    recs[0].url = "https://example.com/a.zip";
    recs[0].referer = "https://example.com/page";
    recs[0].cookies = "sid=abc";
    recs[0].filename = "custom.zip";
    recs[1].url = "https://example.com/b.iso";

    const auto txt_out = rdm::ExportUrlsTxt(recs);
    EXPECT_EQ(txt_out, "https://example.com/a.zip\r\nhttps://example.com/b.iso\r\n");

    const auto ef2_out = rdm::ExportUrlsEf2(recs);
    const auto reparsed = rdm::ParseBatchText(ef2_out);
    ASSERT_EQ(reparsed.entries.size(), 2U);
    EXPECT_EQ(reparsed.entries[0].referer, "https://example.com/page");
    EXPECT_EQ(reparsed.entries[0].cookies, "sid=abc");
    EXPECT_EQ(reparsed.entries[0].filename, "custom.zip");
}

TEST(EngineManagementTest, UpdatesPropertiesPriorityAndRollsBackFailedSettingsSave) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_props";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    rdm::EngineOptions opts;
    opts.load_persisted_state = false;
    opts.default_download_dir = dir / "dl";
    auto eng_res = rdm::Engine::Create(dir, std::move(opts));
    ASSERT_TRUE(eng_res.has_value()) << eng_res.error().ToString();
    auto& engine = **eng_res;

    rdm::AddDownloadRequest req;
    req.url = "https://example.com/expired.zip";
    req.filename = "expired.zip";
    req.start_immediately = false;
    const auto id_res = engine.AddDownload(std::move(req));
    ASSERT_TRUE(id_res.has_value());
    const rdm::DownloadId id = *id_res;

    rdm::DownloadPropertiesPatch patch;
    patch.url = "https://example.com/fresh.zip";
    patch.referer = "https://example.com/ref";
    patch.cookies = "k=v";
    patch.checksum = "sha256:0000";
    patch.category = "Compressed";
    patch.priority = rdm::DownloadPriority::High;
    patch.speed_limit_bps = 131072;
    patch.max_connections = 12;
    ASSERT_TRUE(engine.UpdateDownloadProperties(id, patch).has_value());

    const auto rec = engine.GetDownloadRecord(id);
    ASSERT_TRUE(rec.has_value());
    EXPECT_EQ(rec->url, "https://example.com/fresh.zip");
    EXPECT_EQ(rec->referer, "https://example.com/ref");
    EXPECT_EQ(rec->cookies, "k=v");
    EXPECT_EQ(rec->checksum, "sha256:0000");
    EXPECT_EQ(rec->category, "Compressed");
    EXPECT_EQ(rec->priority, rdm::DownloadPriority::High);
    EXPECT_EQ(rec->speed_limit_bps, 131072U);
    EXPECT_EQ(rec->max_connections, 12U);

    EXPECT_TRUE(engine.SetDownloadPriority(id, rdm::DownloadPriority::Low).has_value());
    EXPECT_TRUE(engine.MoveQueuedToFront(id).has_value());
    EXPECT_EQ(engine.GetDownloadRecord(id)->priority, rdm::DownloadPriority::Low);

    const auto orig_limit = engine.Settings().global_speed_limit_bps;
    std::filesystem::remove(dir / "settings.json");
    std::filesystem::create_directory(dir / "settings.json");
    auto bad_settings = engine.Settings();
    bad_settings.global_speed_limit_bps = 999999;
    EXPECT_FALSE(engine.UpdateSettings(std::move(bad_settings)).has_value());
    EXPECT_EQ(engine.Settings().global_speed_limit_bps, orig_limit);

    engine.Stop();
    std::filesystem::remove_all(dir);
}

TEST(DiskWriterTest, NotifyOnDrainNeverRecursesWhenBackpressured) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_diskwriter_drain";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    auto ctx_res = rdm::IoContext::Create(2);
    ASSERT_TRUE(ctx_res.has_value());
    auto& ctx = **ctx_res;

    // Buffer pool is larger than DiskWriter's backpressure cap (the exact real-world ratio:
    // 64 MiB pool vs 32 MiB max_outstanding_bytes).
    rdm::BufferPool pool(64U * 1024U, 1024U * 1024U);
    auto dw_res = rdm::DiskWriter::Create(
        ctx, pool, dir / "payload.part", false, [](std::uint64_t, std::uint64_t) {},
        [](rdm::Error) {}, 256U * 1024U);
    ASSERT_TRUE(dw_res.has_value());
    auto dw = *dw_res;
    ASSERT_TRUE(dw->Preallocate(1024U * 1024U).has_value());

    std::vector<std::byte> oversized(512U * 1024U);
    EXPECT_FALSE(dw->Submit(0, oversized));

    int sync_depth = 0;
    int max_sync_depth = 0;
    std::mutex done_mu;
    std::condition_variable done_cv;
    bool callback_ran = false;
    {
        sync_depth = 1;
        dw->NotifyOnDrain([&]() {
            {
                std::scoped_lock lk(done_mu);
                callback_ran = true;
                max_sync_depth = std::max(max_sync_depth, sync_depth);
            }
            done_cv.notify_all();
        });
        sync_depth = 0;
    }

    EXPECT_EQ(max_sync_depth, 0)
        << "NotifyOnDrain invoked callback synchronously (causes stack overflow with FlushWorkerStaging)";
    {
        std::unique_lock lk(done_mu);
        EXPECT_TRUE(done_cv.wait_for(lk, std::chrono::seconds(2), [&] { return callback_ran; }));
    }

    dw->Close();
    ctx.Stop();
    std::filesystem::remove_all(dir);
}
