#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <format>

#include "os/paths.hpp"

namespace {

int RunProcess(const std::filesystem::path& exe, const std::wstring& args) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = std::format(L"\"{}\" {}", exe.wstring(), args);
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return -1;
    }
    const DWORD wait = WaitForSingleObject(pi.hProcess, 30000);
    DWORD exit_code = 99;
    if (wait == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exit_code);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exit_code);
}

} // namespace

TEST(UiSelfTest, RendersAllWindowsAndDialogsOffscreen) {
    const auto rdm_exe = rdm::CurrentExeDirectory().parent_path() / "src" / "rdm.exe";
    ASSERT_TRUE(std::filesystem::exists(rdm_exe)) << rdm_exe.string();
    EXPECT_EQ(RunProcess(rdm_exe, L"--selftest"), 0);
}
