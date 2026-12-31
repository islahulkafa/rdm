#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <string_view>

#include "engine/batch_parser.hpp"
#include "engine/engine.hpp"
#include "engine/library_store.hpp"
#include "engine/queue.hpp"
#include "engine/resume_file.hpp"
#include "engine/scheduler.hpp"
#include "engine/settings.hpp"
#include "support/fake_clock.hpp"
#include "support/test_server.hpp"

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

TEST(QueuePriorityTest, MovesWithinPriorityWithoutJumpingAcrossGroups) {
    rdm::DownloadQueue q(8);
    q.Enqueue(1, rdm::DownloadPriority::Normal);
    q.Enqueue(2, rdm::DownloadPriority::High);
    q.Enqueue(3, rdm::DownloadPriority::Normal);
    q.Enqueue(4, rdm::DownloadPriority::Normal);
    q.Enqueue(5, rdm::DownloadPriority::Low);

    EXPECT_FALSE(q.MoveUp(1));
    EXPECT_FALSE(q.MoveDown(4));
    EXPECT_FALSE(q.MoveDown(2));
    EXPECT_FALSE(q.MoveToBottom(4));
    EXPECT_FALSE(q.MoveUp(999));
    EXPECT_FALSE(q.MoveDown(999));
    EXPECT_FALSE(q.MoveToBottom(999));
    EXPECT_TRUE(q.MoveUp(4));
    EXPECT_TRUE(q.MoveDown(1));
    EXPECT_TRUE(q.MoveToFront(3));
    EXPECT_TRUE(q.MoveToBottom(3));
    q.Enqueue(6, rdm::DownloadPriority::Normal);
    EXPECT_EQ(q.SelectToStart(0), (std::vector<rdm::DownloadId>{2, 4, 1, 3, 6, 5}));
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

TEST(EngineManagementTest, StartsFirstQueuedItemAfterReordering) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_queue_reorder";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto settings_path = dir / "settings.json";
    auto settings = rdm::AppSettings::Defaults(dir / "dl");
    settings.max_concurrent_downloads = 1;
    ASSERT_TRUE(rdm::SaveSettingsAtomic(settings_path, settings));

    rdm::testing::TestServer server;
    ASSERT_TRUE(server.Start());
    rdm::testing::RouteConfig route;
    route.body_size = 1024;
    route.latency_ms = 1000;
    server.SetRoute("/payload", route);
    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    rdm::AddDownloadRequest req;
    req.url = server.UrlFor("/payload");
    req.start_immediately = false;
    ASSERT_TRUE(engine.AddDownload(req));
    ASSERT_TRUE(engine.AddDownload(req));
    ASSERT_TRUE(engine.AddDownload(req));
    ASSERT_TRUE(engine.MoveQueuedUp(3));
    ASSERT_TRUE(engine.MoveQueuedDown(1));
    ASSERT_TRUE(engine.MoveQueuedToBottom(1));
    engine.StartQueue();
    EXPECT_EQ(engine.GetDownloadRecord(1)->state, rdm::TaskState::Queued);
    EXPECT_EQ(engine.GetDownloadRecord(2)->state, rdm::TaskState::Queued);
    EXPECT_NE(engine.GetDownloadRecord(3)->state, rdm::TaskState::Queued);
    EXPECT_FALSE(engine.MoveQueuedUp(3));
    EXPECT_FALSE(engine.MoveQueuedDown(3));
    EXPECT_FALSE(engine.MoveQueuedToBottom(3));
    EXPECT_FALSE(engine.MoveQueuedToBottom(999));
    engine.Stop();
    std::filesystem::remove_all(dir);
}

class QueuedLaunchRaceTest : public ::testing::TestWithParam<std::string_view> {};

TEST_P(QueuedLaunchRaceTest, InvalidatesAnotherSelectedItemBeforeItsLaunch) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_launch_race";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    auto settings = rdm::AppSettings::Defaults(dir);
    settings.max_concurrent_downloads = 2;
    ASSERT_TRUE(rdm::SaveSettingsAtomic(dir / "settings.json", settings));
    rdm::testing::TestServer server;
    ASSERT_TRUE(server.Start());

    rdm::DownloadRecord first;
    first.id = 1;
    first.state = rdm::TaskState::Queued;
    first.url = server.UrlFor("/first");
    first.part_path = dir / "missing.part";
    first.save_dir = dir;
    rdm::ResumeState saved;
    saved.original_url = first.url;
    saved.has_total_size = true;
    saved.total_size = 16;
    saved.durable.Insert(0, 4);
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(dir / "missing.part.ctl", saved));
    auto second = first;
    second.id = 2;
    second.url = server.UrlFor("/second");
    saved.original_url = second.url;
    second.part_path = dir / "second-missing.part";
    second.downloaded_bytes = 4;
    second.total_size = 16;
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(dir / "second-missing.part.ctl", saved));
    ASSERT_TRUE(rdm::SaveLibraryAtomic(dir / "downloads.json", {first, second}));

    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    const auto action = GetParam();
    engine.SetCompletionCallback([&engine, action](auto id, auto result) {
        if (id != 1) {
            ADD_FAILURE() << "Invalidated launch reported completion";
            return;
        }
        ASSERT_FALSE(result);
        // The missing resume file fails synchronously, before the launch loop starts item 2.
        if (action == "StopQueue") {
            engine.StopQueue();
        } else if (action == "Pause") {
            EXPECT_TRUE(engine.Pause(2));
        } else if (action == "Cancel") {
            EXPECT_TRUE(engine.Cancel(2));
        } else {
            EXPECT_TRUE(engine.Remove(2));
        }
    });
    engine.StartQueue();
    const auto record = engine.GetDownloadRecord(2);
    if (action == "Remove") {
        EXPECT_FALSE(record);
    } else {
        ASSERT_TRUE(record);
        EXPECT_EQ(record->state, action == "Cancel" ? rdm::TaskState::Cancelled
                                                     : rdm::TaskState::Paused);
        EXPECT_EQ(record->part_path, second.part_path);
        EXPECT_EQ(record->downloaded_bytes, 4U);
        EXPECT_EQ(record->total_size, 16U);
    }
    engine.Stop();
    EXPECT_EQ(server.RequestCount("/second"), 0U);
    std::filesystem::remove_all(dir);
}

INSTANTIATE_TEST_SUITE_P(EngineManagement, QueuedLaunchRaceTest,
                         ::testing::Values("StopQueue", "Pause", "Cancel", "Remove"));

TEST(EngineManagementTest, LaunchClaimCannotRestartPausedOrCancelledTask) {
    auto ctx = rdm::IoContext::Create(1);
    ASSERT_TRUE(ctx);
    rdm::AsyncDnsResolver dns(**ctx);
    rdm::BufferPool pool;
    auto task = rdm::DownloadTask::Create(**ctx, dns, pool, {});

    const auto queued_claim = task->PrepareLaunch();
    task->Pause();
    EXPECT_FALSE(task->Start(nullptr, queued_claim));
    EXPECT_EQ(task->Snapshot().state, rdm::TaskState::Paused);

    const auto paused_claim = task->PrepareLaunch();
    task->Pause();
    EXPECT_FALSE(task->Start(nullptr, paused_claim));
    EXPECT_EQ(task->Snapshot().state, rdm::TaskState::Paused);

    const auto cancelled_claim = task->PrepareLaunch();
    task->Cancel();
    EXPECT_FALSE(task->Start(nullptr, cancelled_claim));
    EXPECT_EQ(task->Snapshot().state, rdm::TaskState::Cancelled);
}

TEST(EngineManagementTest, RemovingActiveItemDoesNotPublishStaleCompletion) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_stale_completion";
    std::filesystem::remove_all(dir);
    rdm::testing::TestServer server;
    ASSERT_TRUE(server.Start());
    rdm::testing::RouteConfig route;
    route.latency_ms = 500;
    server.SetRoute("/payload", route);

    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    rdm::AddDownloadRequest request;
    request.url = server.UrlFor("/payload");
    const auto id = engine.AddDownload(request);
    ASSERT_TRUE(id);
    engine.SetCompletionCallback([](auto, auto) { ADD_FAILURE() << "Removed item completed"; });
    EXPECT_TRUE(engine.Remove(*id));
    EXPECT_FALSE(engine.GetDownloadRecord(*id));
    engine.Stop();
    std::filesystem::remove_all(dir);
}

TEST(EngineManagementTest, RetriesOnlyFailedItemsAndPreservesStoppedQueue) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_retry_stopped";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    rdm::DownloadRecord failed;
    failed.id = 1;
    failed.state = rdm::TaskState::Failed;
    failed.url = "https://example.test/payload";
    failed.filename = "payload";
    failed.part_path = dir / "payload.part";
    failed.downloaded_bytes = 1024;
    failed.error_message = "Transfer interrupted";
    auto paused = failed;
    paused.id = 2;
    paused.state = rdm::TaskState::Paused;
    auto queued = failed;
    queued.id = 3;
    queued.state = rdm::TaskState::Queued;
    ASSERT_TRUE(rdm::SaveLibraryAtomic(dir / "downloads.json", {failed, paused, queued}));
    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    EXPECT_EQ(engine.RetryAllFailed(), 1U);
    EXPECT_FALSE(engine.Snapshot()->queue_running);
    EXPECT_EQ(engine.Snapshot()->queued_count, 2U);
    const auto retried = engine.GetDownloadRecord(1);
    ASSERT_TRUE(retried);
    EXPECT_EQ(retried->state, rdm::TaskState::Queued);
    EXPECT_EQ(retried->part_path, failed.part_path);
    EXPECT_EQ(retried->downloaded_bytes, failed.downloaded_bytes);
    EXPECT_TRUE(retried->error_message.empty());
    EXPECT_EQ(engine.GetDownloadRecord(2)->state, rdm::TaskState::Paused);
    EXPECT_EQ(engine.GetDownloadRecord(3)->state, rdm::TaskState::Queued);
    EXPECT_EQ(engine.RetryAllFailed(), 0U);
    engine.Stop();
    std::filesystem::remove_all(dir);
}

TEST(EngineManagementTest, RetryKeepsLiveSameAddressRefreshValidation) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_queue_retry_refresh";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    rdm::testing::TestServer server;
    ASSERT_TRUE(server.Start());
    rdm::DownloadRecord paused;
    paused.id = 1;
    paused.state = rdm::TaskState::Paused;
    paused.url = server.UrlFor("/payload");
    paused.part_path = dir / "payload.part";
    paused.save_dir = dir;
    rdm::ResumeState saved;
    saved.original_url = paused.url;
    saved.has_total_size = true;
    saved.total_size = 16;
    saved.durable.Insert(0, 4);
    ASSERT_TRUE(rdm::SaveResumeFileAtomic(dir / "payload.part.ctl", saved));
    ASSERT_TRUE(rdm::SaveLibraryAtomic(dir / "downloads.json", {paused}));
    std::promise<rdm::Result<std::filesystem::path>> done;
    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    // Start once with the partial file missing to retain a live failed DownloadTask.
    ASSERT_TRUE(engine.Resume(1));
    ASSERT_EQ(engine.GetDownloadRecord(1)->state, rdm::TaskState::Failed);
    std::ofstream(paused.part_path, std::ios::binary) << "data";
    ASSERT_TRUE(engine.RefreshDownloadAddress(1, paused.url, {}, "account=new", {}));
    ASSERT_EQ(engine.RetryAllFailed(), 1U);
    ASSERT_EQ(engine.Snapshot()->queued_count, 1U);
    EXPECT_TRUE(engine.Snapshot()->items.front().error_message.empty());

    engine.SetCompletionCallback([&done](auto, auto result) { done.set_value(std::move(result)); });
    auto completion = done.get_future();
    engine.StartQueue();
    ASSERT_EQ(completion.wait_for(std::chrono::seconds(3)), std::future_status::ready);
    const auto result = completion.get();
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, rdm::ErrorCode::ResourceChanged);
    EXPECT_EQ(server.RequestCount("/payload"), 0U);

    engine.StopQueue();
    ASSERT_EQ(engine.RetryAllFailed(), 1U);
    engine.Stop();
    const auto persisted = rdm::LoadLibrary(dir / "downloads.json");
    ASSERT_TRUE(persisted);
    ASSERT_EQ(persisted->size(), 1U);
    EXPECT_EQ(persisted->front().state, rdm::TaskState::Queued);
    std::filesystem::remove_all(dir);
}

TEST(EngineManagementTest, RetryingFailedItemsRespectsRunningQueueConcurrency) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_engine_retry_running";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    auto settings = rdm::AppSettings::Defaults(dir / "dl");
    settings.max_concurrent_downloads = 1;
    ASSERT_TRUE(rdm::SaveSettingsAtomic(dir / "settings.json", settings));
    rdm::testing::TestServer server;
    ASSERT_TRUE(server.Start());
    rdm::testing::RouteConfig route;
    route.body_size = 1024;
    route.latency_ms = 1000;
    server.SetRoute("/payload", route);
    rdm::DownloadRecord normal;
    normal.id = 1;
    normal.state = rdm::TaskState::Failed;
    normal.url = server.UrlFor("/payload");
    normal.save_dir = dir / "dl";
    auto high = normal;
    high.id = 2;
    high.priority = rdm::DownloadPriority::High;
    ASSERT_TRUE(rdm::SaveLibraryAtomic(dir / "downloads.json", {normal, high}));
    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    engine.StartQueue();
    EXPECT_EQ(engine.RetryAllFailed(), 2U);
    EXPECT_EQ(engine.GetDownloadRecord(1)->state, rdm::TaskState::Queued);
    EXPECT_NE(engine.GetDownloadRecord(2)->state, rdm::TaskState::Queued);
    EXPECT_EQ(engine.Snapshot()->queued_count, 1U);
    EXPECT_EQ(engine.Snapshot()->active_count, 1U);
    engine.Stop();
    std::filesystem::remove_all(dir);
}

TEST(EngineManagementTest, RefreshPreservesPartialStateAndRejectsInvalidTargets) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_refresh_address";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    rdm::DownloadRecord partial;
    partial.id = 1;
    partial.state = rdm::TaskState::Paused;
    partial.url = "https://example.test/expired";
    partial.filename = "original.bin";
    partial.part_path = dir / "original.bin.part";
    partial.downloaded_bytes = 1024;
    partial.checksum = "sha256:0000";
    partial.max_connections = 12;
    partial.error_message = "Expired";
    auto completed = partial;
    completed.id = 2;
    completed.state = rdm::TaskState::Completed;
    ASSERT_TRUE(rdm::SaveLibraryAtomic(dir / "downloads.json", {partial, completed}));
    auto created = rdm::Engine::Create(dir);
    ASSERT_TRUE(created);
    auto& engine = **created;
    const std::string url = "https://cdn.test/new";
    EXPECT_FALSE(engine.RefreshDownloadAddress(1, "file:///invalid", {}, {}, {}));
    EXPECT_FALSE(engine.RefreshDownloadAddress(1, url, {}, std::string(65537, 'x'), {}));
    EXPECT_FALSE(engine.RefreshDownloadAddress(1, url, {}, {}, "bad\nheader"));
    EXPECT_FALSE(engine.Pause(2));
    EXPECT_EQ(engine.GetDownloadRecord(2)->state, rdm::TaskState::Completed);
    EXPECT_FALSE(engine.RefreshDownloadAddress(2, url, {}, {}, {}));
    EXPECT_FALSE(engine.RefreshDownloadAddress(3, url, {}, {}, {}));
    ASSERT_EQ(engine.GetDownloadRecord(1)->url, partial.url);
    ASSERT_TRUE(engine.RefreshDownloadAddress(1, url, "https://example.test/", "k=v", "Browser/1"));
    const auto rec = engine.GetDownloadRecord(1);
    ASSERT_TRUE(rec);
    EXPECT_EQ(rec->url, url);
    EXPECT_EQ(rec->referer, "https://example.test/");
    EXPECT_EQ(rec->cookies, "k=v");
    EXPECT_EQ(rec->user_agent, "Browser/1");
    EXPECT_EQ(rec->filename, partial.filename);
    EXPECT_EQ(rec->part_path, partial.part_path);
    EXPECT_EQ(rec->downloaded_bytes, partial.downloaded_bytes);
    EXPECT_EQ(rec->checksum, partial.checksum);
    EXPECT_EQ(rec->max_connections, partial.max_connections);
    EXPECT_TRUE(rec->error_message.empty());
    ASSERT_TRUE(engine.RefreshDownloadAddress(1, url, {}, {}, {}));
    EXPECT_EQ(engine.GetDownloadRecord(1)->user_agent, "Browser/1");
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
