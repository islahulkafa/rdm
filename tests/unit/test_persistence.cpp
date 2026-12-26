#include "engine/engine.hpp"
#include "engine/library_store.hpp"
#include "engine/settings.hpp"
#include "os/dpapi.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace rdm {
namespace {

class SecretPersistenceTest : public testing::Test {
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
    EXPECT_EQ(loaded->SaveDirForCategory("Custom"), dir_ / "Custom");
}

TEST_F(SecretPersistenceTest, MigratesLegacyDownloadCookiesOnSave) {
    const auto path = dir_ / "downloads.json";
    std::ofstream(path)
        << R"({"items":[{"id":7,"url":"https://example.test/file","cookies":"sid=fixture-cookie"}]})";
    const auto legacy = LoadLibrary(path);
    ASSERT_TRUE(legacy);
    ASSERT_EQ(legacy->size(), 1U);
    EXPECT_EQ(legacy->front().cookies, "sid=fixture-cookie");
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
