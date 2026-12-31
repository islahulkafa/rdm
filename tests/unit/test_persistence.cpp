#include "base/json.hpp"
#include "engine/engine.hpp"
#include "engine/library_store.hpp"
#include "engine/settings.hpp"
#include "os/dpapi.hpp"
#include "support/test_server.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace rdm {
namespace {

class SecretPersistenceTest : public ::testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir_ =
            std::filesystem::temp_directory_path() / ("rdm-persistence-" + std::to_string(stamp));
        ASSERT_TRUE(std::filesystem::create_directory(dir_));
    }

    void TearDown() override {
        std::error_code error;
        std::filesystem::remove_all(dir_, error);
    }

    static std::string Read(const std::filesystem::path& path) {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    }

    std::filesystem::path dir_;
};

TEST_F(SecretPersistenceTest, MigratesLegacyProxyPasswordOnSave) {
    const auto path = dir_ / "settings.json";
    std::ofstream(path)
        << R"({"proxy":{"mode":2,"host":"localhost","port":9080,"password":"fixture-password"}})";
    const auto legacy = LoadSettings(path, dir_);
    ASSERT_TRUE(legacy);
    EXPECT_EQ(legacy->proxy.password, "fixture-password");
    ASSERT_TRUE(SaveSettingsAtomic(path, *legacy));
    const auto stored = Read(path);
    EXPECT_TRUE(stored.contains("dpapi:v1:"));
    EXPECT_FALSE(stored.contains("fixture-password"));
    const auto restored = LoadSettings(path, dir_);
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->proxy.password, "fixture-password");
    EXPECT_EQ(restored->proxy.host, "localhost");
    EXPECT_EQ(restored->proxy.port, 9080);
}

TEST_F(SecretPersistenceTest, RoundTripsNonsecretSettingsAlongsideProtectedPassword) {
    const auto path = dir_ / "settings.json";
    auto settings = AppSettings::Defaults(dir_);
    settings.proxy.mode = ProxyMode::Socks5;
    settings.proxy.username = "fixture-account";
    settings.proxy.password = "fixture-password";
    settings.scheduler = {.enabled = true,
                          .start_minute = 1380,
                          .stop_minute = 120,
                          .days_mask = 0x24,
                          .post_action = PostQueueAction::Sleep,
                          .post_command = {}};
    settings.categories = {{"Custom", dir_ / "Custom", {"abc"}}};
    settings.clipboard_monitor = true;
    ASSERT_TRUE(SaveSettingsAtomic(path, settings));
    const auto loaded = LoadSettings(path, dir_);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->proxy.mode, ProxyMode::Socks5);
    EXPECT_EQ(loaded->proxy.username, "fixture-account");
    EXPECT_TRUE(loaded->proxy.password == "fixture-password");
    EXPECT_TRUE(loaded->scheduler.enabled);
    EXPECT_EQ(loaded->scheduler.start_minute, 1380U);
    EXPECT_EQ(loaded->scheduler.stop_minute, 120U);
    EXPECT_EQ(loaded->scheduler.days_mask, 0x24U);
    EXPECT_EQ(loaded->scheduler.post_action, PostQueueAction::Sleep);
    EXPECT_TRUE(loaded->clipboard_monitor);
    EXPECT_EQ(loaded->CategorizeFilename("file.abc"), "Custom");
    ASSERT_EQ(loaded->categories.size(), 2U);
    EXPECT_EQ(loaded->categories.front().name, "General");
    EXPECT_EQ(loaded->categories.back().name, "Custom");
    EXPECT_EQ(loaded->SaveDirForCategory("General"), dir_ / "General");
    EXPECT_EQ(loaded->SaveDirForCategory("Custom"), dir_ / "Custom");
}

TEST_F(SecretPersistenceTest, QueueReorderingSurvivesRestartAndControlsDispatch) {
    auto settings = AppSettings::Defaults(dir_);
    settings.max_concurrent_downloads = 1;
    ASSERT_TRUE(SaveSettingsAtomic(dir_ / "settings.json", settings));

    testing::TestServer server;
    ASSERT_TRUE(server.Start());
    testing::RouteConfig route;
    route.body_size = 1024;
    route.latency_ms = 1000;
    server.SetRoute("/payload", route);
    const EngineOptions opts{.default_download_dir = dir_};
    auto engine = Engine::Create(dir_, opts);
    ASSERT_TRUE(engine);
    AddDownloadRequest request;
    request.url = server.UrlFor("/payload");
    request.start_immediately = false;
    const auto first = (*engine)->AddDownload(request);
    const auto second = (*engine)->AddDownload(request);
    const auto third = (*engine)->AddDownload(request);
    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    ASSERT_TRUE(third);
    ASSERT_TRUE((*engine)->MoveQueuedUp(*third));
    ASSERT_TRUE((*engine)->MoveQueuedToFront(*second));
    ASSERT_TRUE((*engine)->MoveQueuedToBottom(*first));
    (*engine)->Stop();

    auto reopened = Engine::Create(dir_, opts);
    ASSERT_TRUE(reopened);
    (*reopened)->StartQueue();
    ASSERT_TRUE((*reopened)->GetDownloadRecord(*first));
    ASSERT_TRUE((*reopened)->GetDownloadRecord(*second));
    ASSERT_TRUE((*reopened)->GetDownloadRecord(*third));
    EXPECT_EQ((*reopened)->GetDownloadRecord(*first)->state, TaskState::Queued);
    EXPECT_NE((*reopened)->GetDownloadRecord(*second)->state, TaskState::Queued);
    EXPECT_EQ((*reopened)->GetDownloadRecord(*third)->state, TaskState::Queued);
}

TEST_F(SecretPersistenceTest, LegacyLibraryRestoresQueueInIdOrder) {
    testing::TestServer server;
    ASSERT_TRUE(server.Start());
    testing::RouteConfig route;
    route.body_size = 1024;
    route.latency_ms = 1000;
    server.SetRoute("/payload", route);
    const auto url = server.UrlFor("/payload");
    std::ofstream(dir_ / "downloads.json") << R"({"version":1,"items":[{"id":9,"url":")" << url
                                           << R"("},{"id":3,"url":")" << url
                                           << R"("},{"id":0,"url":")" << url << R"("}]})";
    auto settings = AppSettings::Defaults(dir_);
    settings.max_concurrent_downloads = 1;
    ASSERT_TRUE(SaveSettingsAtomic(dir_ / "settings.json", settings));
    auto engine = Engine::Create(dir_, {.default_download_dir = dir_});
    ASSERT_TRUE(engine);
    (*engine)->StartQueue();
    ASSERT_TRUE((*engine)->GetDownloadRecord(3));
    ASSERT_TRUE((*engine)->GetDownloadRecord(9));
    EXPECT_NE((*engine)->GetDownloadRecord(3)->state, TaskState::Queued);
    EXPECT_EQ((*engine)->GetDownloadRecord(9)->state, TaskState::Queued);
}

TEST_F(SecretPersistenceTest, LibraryRoundTripsQueueOrderAlongsideRecords) {
    const auto path = dir_ / "downloads.json";
    DownloadRecord first;
    first.id = 1;
    first.cookies = "sid=fixture-cookie";
    DownloadRecord second;
    second.id = 2;
    const std::array<DownloadId, 3> order{2, 0, 1};
    ASSERT_TRUE(SaveLibraryAtomic(path, {first, second}, order));
    const auto saved = JsonValue::Parse(Read(path));
    ASSERT_TRUE(saved);
    const auto* version = saved->Find("version");
    ASSERT_NE(version, nullptr);
    EXPECT_EQ(version->AsInt(), 1);
    const auto* saved_order = saved->Find("queue_order");
    ASSERT_NE(saved_order, nullptr);
    ASSERT_TRUE(saved_order->IsArray());
    EXPECT_EQ(saved_order->AsArray().size(), 2U);
    const auto loaded = LoadLibraryWithQueue(path);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->records.size(), 2U);
    EXPECT_EQ(loaded->records.front().id, 1U);
    EXPECT_EQ(loaded->records.front().cookies, "sid=fixture-cookie");
    EXPECT_EQ(loaded->queue_order, (std::vector<DownloadId>{2, 1}));
}

TEST_F(SecretPersistenceTest, SkipsBadQueueEntriesAndAppendsUnlistedQueuedRecordsById) {
    const auto path = dir_ / "downloads.json";
    std::ofstream(path)
        << R"({"version":1,"queue_order":[6,6,0,-1,2.0,"4",true,null,{},999,5],)"
        << R"("items":[{"id":7},{"id":6},{"id":5,"state":3},{"id":4},{"id":2},{"id":0}]})";
    const auto edited = LoadLibraryWithQueue(path);
    ASSERT_TRUE(edited);
    EXPECT_EQ(edited->queue_order, (std::vector<DownloadId>{6, 999, 5}));

    auto engine = Engine::Create(dir_, {.default_download_dir = dir_});
    ASSERT_TRUE(engine);
    (*engine)->Stop();

    const auto normalized = LoadLibraryWithQueue(path);
    ASSERT_TRUE(normalized);
    EXPECT_EQ(normalized->queue_order, (std::vector<DownloadId>{6, 2, 4, 7}));
    const auto paused = (*engine)->GetDownloadRecord(5);
    ASSERT_TRUE(paused);
    EXPECT_EQ(paused->state, TaskState::Paused);
}

TEST_F(SecretPersistenceTest, RetainsBrowserUserAgentAcrossLibraryRewrite) {
    const auto path = dir_ / "downloads.json";
    std::ofstream(path) << R"({"items":[{"id":7,"user_agent":"Browser/1"}]})";
    const auto records = LoadLibrary(path);
    ASSERT_TRUE(records);
    ASSERT_TRUE(SaveLibraryAtomic(path, *records));
    EXPECT_TRUE(Read(path).contains("Browser/1"));
}

TEST_F(SecretPersistenceTest, MigratesLegacyDownloadCookiesOnSave) {
    const auto path = dir_ / "downloads.json";
    std::ofstream(path)
        << R"({"items":[{"id":7,"url":"https://example.test/file","cookies":"sid=fixture-cookie"}]})";
    const auto legacy = LoadLibrary(path);
    ASSERT_TRUE(legacy);
    ASSERT_EQ(legacy->size(), 1U);
    EXPECT_EQ(legacy->front().cookies, "sid=fixture-cookie");
    EXPECT_TRUE(legacy->front().user_agent.empty());
    ASSERT_TRUE(SaveLibraryAtomic(path, *legacy));
    const auto stored = Read(path);
    EXPECT_TRUE(stored.contains("dpapi:v1:"));
    EXPECT_FALSE(stored.contains("fixture-cookie"));
    const auto restored = LoadLibrary(path);
    ASSERT_TRUE(restored);
    ASSERT_EQ(restored->size(), 1U);
    EXPECT_EQ(restored->front().cookies, "sid=fixture-cookie");
    EXPECT_EQ(restored->front().id, 7U);
}

TEST_F(SecretPersistenceTest, DropsUnreadableSecretsWithoutLosingOtherFields) {
    const auto settings_path = dir_ / "settings.json";
    std::ofstream(settings_path)
        << R"({"proxy":{"host":"localhost","password":"dpapi:v1:invalid"}})";
    const auto settings = LoadSettings(settings_path, dir_);
    ASSERT_TRUE(settings);
    EXPECT_TRUE(settings->proxy.password.empty());
    EXPECT_EQ(settings->proxy.host, "localhost");

    const auto library_path = dir_ / "downloads.json";
    std::ofstream(library_path)
        << R"({"items":[{"id":7,"url":"https://example.test/file","cookies":"dpapi:v1:invalid"}]})";
    const auto library = LoadLibrary(library_path);
    ASSERT_TRUE(library);
    ASSERT_EQ(library->size(), 1U);
    EXPECT_TRUE(library->front().cookies.empty());
    EXPECT_EQ(library->front().id, 7U);
}

TEST_F(SecretPersistenceTest, FailedSecretProtectionPreservesExistingFile) {
    const auto path = dir_ / "settings.json";
    std::ofstream(path) << "{}";
    auto settings = AppSettings::Defaults(dir_);
    settings.proxy.password.assign(65537U, 'x');
    EXPECT_FALSE(SaveSettingsAtomic(path, settings));
    EXPECT_TRUE(Read(path) == "{}");
}

TEST_F(SecretPersistenceTest, RejectsOversizedCookiesBeforeTheyEnterLibrary) {
    auto engine = Engine::Create(dir_, {.default_download_dir = dir_, .load_persisted_state = false});
    ASSERT_TRUE(engine);
    AddDownloadRequest request;
    request.url = "https://example.test/file";
    request.start_immediately = false;
    request.cookies.assign(65537U, 'x');
    EXPECT_FALSE((*engine)->AddDownload(request));
    request.cookies.clear();
    const auto id = (*engine)->AddDownload(request);
    ASSERT_TRUE(id);
    DownloadPropertiesPatch patch;
    patch.url = request.url;
    patch.cookies.assign(65537U, 'x');
    EXPECT_FALSE((*engine)->UpdateDownloadProperties(*id, std::move(patch)));
    const auto saved_record = (*engine)->GetDownloadRecord(*id);
    ASSERT_TRUE(saved_record);
    EXPECT_TRUE(saved_record->cookies.empty());
}

TEST_F(SecretPersistenceTest, OversizedLegacyCookieDoesNotBlockOtherRecordsSaving) {
    const auto path = dir_ / "downloads.json";
    std::ofstream(path) << R"({"items":[{"id":7,"cookies":")" << std::string(65537U, 'x')
                        << R"("},{"id":8,"cookies":"sid=fixture-cookie"}]})";
    const auto records = LoadLibrary(path);
    ASSERT_TRUE(records);
    ASSERT_EQ(records->size(), 2U);
    EXPECT_TRUE(records->front().cookies.empty());
    EXPECT_EQ(records->back().cookies, "sid=fixture-cookie");
    EXPECT_TRUE(SaveLibraryAtomic(path, *records));
}

TEST_F(SecretPersistenceTest, CorruptJsonIsBackedUp) {
    const auto settings_path = dir_ / "settings.json";
    const auto library_path = dir_ / "downloads.json";
    std::ofstream(settings_path) << "{";
    std::ofstream(library_path) << "[";
    EXPECT_FALSE(LoadSettings(settings_path, dir_));
    EXPECT_FALSE(LoadLibrary(library_path));
    EXPECT_EQ(Read(dir_ / "settings.json.bak"), "{");
    EXPECT_EQ(Read(dir_ / "downloads.json.bak"), "[");
}

TEST(DpapiTest, PreservesMaximumLengthAndEmbeddedNulls) {
    std::string input(65536U, 'a');
    input.at(100U) = '\0';
    const auto encrypted = ProtectSecretString(input, "fixture-purpose");
    ASSERT_TRUE(encrypted);
    const auto decrypted = UnprotectSecretString(*encrypted, "fixture-purpose");
    ASSERT_TRUE(decrypted);
    EXPECT_TRUE(*decrypted == input);
}

TEST(DpapiTest, RejectsWrongPurposeAndNoncanonicalEnvelope) {
    const auto encrypted = ProtectSecretString("fixture", "fixture-purpose");
    ASSERT_TRUE(encrypted);
    EXPECT_FALSE(UnprotectSecretString(*encrypted, "another-purpose"));
    EXPECT_FALSE(UnprotectSecretString(*encrypted + "\r\n", "fixture-purpose"));
    EXPECT_FALSE(UnprotectSecretString("dpapi:v1:AAAA", "fixture-purpose"));
}

TEST(DpapiTest, LeavesEmptyAndLegacyValuesUnchanged) {
    const auto empty = ProtectSecretString("", "fixture-purpose");
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
    const auto legacy = UnprotectSecretString("legacy-fixture", "fixture-purpose");
    ASSERT_TRUE(legacy);
    EXPECT_EQ(*legacy, "legacy-fixture");
}

} // namespace
} // namespace rdm
