#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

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
