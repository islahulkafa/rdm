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
#include <string>

#include "os/paths.hpp"
#include "support/test_server.hpp"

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
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exit_code);
}

} // namespace

TEST(CliIntegrationTest, DownloadsFileAndReturnsExpectedExitCodes) {
    const auto cli_exe = rdm::CurrentExeDirectory().parent_path() / "src" / "rdm_cli.exe";
    const auto out_dir = std::filesystem::temp_directory_path() / "rdm_test_cli";
    std::filesystem::remove_all(out_dir);
    std::filesystem::create_directories(out_dir);

    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = 512ULL * 1024ULL;
    server.SetRoute("/cli.bin", route);
    ASSERT_TRUE(server.Start());

    const std::wstring ok_args =
        std::format(L"get http://127.0.0.1:{}/cli.bin --out \"{}\" --connections 4", server.Port(),
                    out_dir.wstring());
    EXPECT_EQ(RunProcess(cli_exe, ok_args), 0);
    EXPECT_TRUE(std::filesystem::exists(out_dir / "cli.bin"));

    const std::wstring null_args =
        std::format(L"get http://127.0.0.1:{}/cli.bin --connections 4 --sink null", server.Port());
    EXPECT_EQ(RunProcess(cli_exe, null_args), 0);

    const std::wstring fail_args =
        std::format(L"get http://127.0.0.1:{}/missing.bin --out \"{}\"", server.Port(),
                    out_dir.wstring());
    EXPECT_NE(RunProcess(cli_exe, fail_args), 0);

    std::filesystem::remove_all(out_dir);
}
