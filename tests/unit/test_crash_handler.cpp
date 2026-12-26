#include <Windows.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "os/crash_handler.hpp"

namespace rdm {
namespace {

constexpr DWORD kSyntheticException = 0xE0420001U;
constexpr std::string_view kCrashLogSentinel = "redacted child-process log sentinel\r\n";
constexpr std::wstring_view kProbeMarker = L"run-synthetic-crash-probe";

struct TestHandleCloser {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using TestHandle = std::unique_ptr<void, TestHandleCloser>;

class CrashHandlerTest : public testing::Test {
protected:
    void SetUp() override {
        std::array<wchar_t, MAX_PATH> temp_file{};
        ASSERT_NE(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"rdm", 0,
                                   temp_file.data()),
                  0U);
        state_dir_ = temp_file.data();
        ASSERT_TRUE(std::filesystem::remove(state_dir_));
        crashes_dir_ = state_dir_ / L"crashes";
        ASSERT_TRUE(std::filesystem::create_directories(crashes_dir_));
    }

    void TearDown() override {
        if (!state_dir_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(state_dir_, ignored);
        }
    }

    static void WriteFile(const std::filesystem::path& path, std::string_view contents = "test") {
        std::ofstream file(path, std::ios::binary);
        file << contents;
        ASSERT_TRUE(file.good());
    }

    void WritePair(std::string_view stem) const {
        auto path = crashes_dir_ / stem;
        path.replace_extension(L".dmp");
        WriteFile(path);
        path.replace_extension(L".log");
        WriteFile(path);
    }

    std::filesystem::path state_dir_;
    std::filesystem::path crashes_dir_;
};

TEST_F(CrashHandlerTest, PrunesOldestCompletePairAndLeavesUnrelatedFiles) {
    WritePair("rdm-20250102-010203-pid2");
    WritePair("rdm-20250101-010203-pid1");
    WritePair("rdm-20250103-010203-pid3");
    WriteFile(crashes_dir_ / L"rdm-not-a-crash.dmp");
    WriteFile(crashes_dir_ / L"rdm-not-a-crash.log");
    WriteFile(crashes_dir_ / L"rdm-20250104-010203-pid4.log");

    PruneCrashDirectory(crashes_dir_, 2);

    EXPECT_FALSE(std::filesystem::exists(crashes_dir_ / L"rdm-20250101-010203-pid1.dmp"));
    EXPECT_FALSE(std::filesystem::exists(crashes_dir_ / L"rdm-20250101-010203-pid1.log"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250102-010203-pid2.dmp"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250102-010203-pid2.log"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250103-010203-pid3.dmp"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250103-010203-pid3.log"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-not-a-crash.dmp"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-not-a-crash.log"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250104-010203-pid4.log"));
}

TEST_F(CrashHandlerTest, ConsumesNoticeOnlyOnce) {
    WritePair("rdm-20250101-010203-pid1");
    const auto marker = crashes_dir_ / L"last_crash.marker";
    WriteFile(marker, "rdm-20250101-010203-pid1.dmp\r\nrdm-20250101-010203-pid1.log\r\n");

    const auto notice = ConsumeNewCrashNotice(state_dir_);

    ASSERT_TRUE(notice.has_value());
    EXPECT_EQ(notice->dump_path, crashes_dir_ / L"rdm-20250101-010203-pid1.dmp");
    EXPECT_EQ(notice->log_path, crashes_dir_ / L"rdm-20250101-010203-pid1.log");
    EXPECT_FALSE(std::filesystem::exists(marker));
    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());
}

TEST_F(CrashHandlerTest, RejectsMalformedMarker) {
    WritePair("rdm-20250101-010203-pid1");
    const auto marker = crashes_dir_ / L"last_crash.marker";
    WriteFile(marker, "rdm-20250101-010203-pid1.dmp\nrdm-20250101-010203-pid1.log\nextra\n");

    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());
    EXPECT_FALSE(std::filesystem::exists(marker));
}

TEST_F(CrashHandlerTest, RejectsMarkerPathsOutsideCrashDirectory) {
    const auto dump_path = state_dir_ / L"rdm-20250101-010203-pid1.dmp";
    const auto log_path = state_dir_ / L"rdm-20250101-010203-pid1.log";
    WriteFile(dump_path);
    WriteFile(log_path);
    WriteFile(crashes_dir_ / L"last_crash.marker",
              "../rdm-20250101-010203-pid1.dmp\n../rdm-20250101-010203-pid1.log\n");

    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());
    EXPECT_TRUE(std::filesystem::exists(dump_path));
    EXPECT_TRUE(std::filesystem::exists(log_path));
}

TEST_F(CrashHandlerTest, RejectsMarkerThatDoesNotDescribeAnExistingPair) {
    WritePair("rdm-20250101-010203-pid1");
    WritePair("rdm-20250101-010203-pid2");
    const auto marker = crashes_dir_ / L"last_crash.marker";
    WriteFile(marker, "rdm-20250101-010203-pid1.dmp\nrdm-20250101-010203-pid2.log\n");
    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());

    WriteFile(marker, "rdm-20250101-010203-pid3.dmp\nrdm-20250101-010203-pid3.log\n");
    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());
}

TEST_F(CrashHandlerTest, RetainsMarkerWhenAReportFileIsInUse) {
    WritePair("rdm-20250101-010203-pid1");
    const auto marker = crashes_dir_ / L"last_crash.marker";
    WriteFile(marker, "rdm-20250101-010203-pid1.dmp\nrdm-20250101-010203-pid1.log\n");
    const auto log = crashes_dir_ / L"rdm-20250101-010203-pid1.log";
    const HANDLE held = CreateFileW(log.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(held, INVALID_HANDLE_VALUE);
    TestHandle busy_file(held);
    EXPECT_FALSE(ConsumeNewCrashNotice(state_dir_).has_value());
    EXPECT_TRUE(std::filesystem::exists(marker));
    busy_file.reset();
    EXPECT_TRUE(ConsumeNewCrashNotice(state_dir_).has_value());
}

TEST_F(CrashHandlerTest, PrunePreservesPendingReportDespiteClockChange) {
    WritePair("rdm-20250101-010203-pid1");
    WritePair("rdm-20250102-010203-pid2");
    WritePair("rdm-20250103-010203-pid3");
    WriteFile(crashes_dir_ / L"last_crash.marker",
              "rdm-20250101-010203-pid1.dmp\nrdm-20250101-010203-pid1.log\n");

    PruneCrashDirectory(crashes_dir_, 2);

    EXPECT_TRUE(ConsumeNewCrashNotice(state_dir_).has_value());
    EXPECT_FALSE(std::filesystem::exists(crashes_dir_ / L"rdm-20250102-010203-pid2.dmp"));
    EXPECT_TRUE(std::filesystem::exists(crashes_dir_ / L"rdm-20250103-010203-pid3.dmp"));
}

TEST_F(CrashHandlerTest, CapturesSyntheticChildProcessFault) {
    WriteFile(state_dir_ / kProbeMarker);
    std::wstring executable(32768, L'\0');
    const DWORD size =
        GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    ASSERT_GT(size, 0U);
    ASSERT_LT(size, executable.size());
    executable.resize(size);
    auto command = L"\"" + executable +
                   L"\" --gtest_also_run_disabled_tests "
                   L"--gtest_catch_exceptions=0 "
                   L"--gtest_filter=CrashHandlerChild.DISABLED_RaisesFault";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    ASSERT_NE(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                             CREATE_NO_WINDOW, nullptr, state_dir_.c_str(), &startup, &child),
              FALSE);
    const TestHandle process(child.hProcess);
    const TestHandle thread(child.hThread);
    const auto wait = WaitForSingleObject(process.get(), 15000);
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), 5000);
    }
    ASSERT_EQ(wait, WAIT_OBJECT_0);
    DWORD exit_code = 0;
    ASSERT_NE(GetExitCodeProcess(process.get(), &exit_code), FALSE);
    ASSERT_EQ(exit_code, kSyntheticException);

    const auto notice = ConsumeNewCrashNotice(state_dir_);
    ASSERT_TRUE(notice.has_value());
    std::ifstream dump(notice->dump_path, std::ios::binary);
    std::array<char, 4> signature{};
    ASSERT_TRUE(dump.read(signature.data(), static_cast<std::streamsize>(signature.size())));
    EXPECT_EQ(std::string_view(signature.data(), signature.size()), "MDMP");
    std::ifstream log(notice->log_path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
    EXPECT_NE(text.find("RDM crash-test/1"), std::string::npos);
    EXPECT_NE(text.find("Exception: 0xe0420001"), std::string::npos);
    EXPECT_NE(text.find(kCrashLogSentinel), std::string::npos);
}

TEST(CrashHandlerChild, DISABLED_RaisesFault) {
    const auto state_dir = std::filesystem::current_path();
    if (!std::filesystem::is_regular_file(state_dir / kProbeMarker)) {
        GTEST_SKIP() << "Only the synthetic crash parent may launch this test";
    }
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    InstallCrashHandler(state_dir, "crash-test/1");
    UpdateCrashLogSnapshot(kCrashLogSentinel);
    RaiseException(kSyntheticException, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    FAIL() << "Expected an unhandled synthetic fault";
}

} // namespace
} // namespace rdm
