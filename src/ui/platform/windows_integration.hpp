#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace rdm {

enum class SystemPowerAction {
    Sleep,
    Hibernate,
    Shutdown,
};

[[nodiscard]] std::wstring CurrentExecutablePath();
[[nodiscard]] std::wstring CurrentExecutableDir();

[[nodiscard]] bool IsAutoStartEnabled(bool portable) noexcept;
[[nodiscard]] bool SetAutoStartEnabled(bool enabled, bool minimized, bool portable) noexcept;

[[nodiscard]] bool SystemPrefersDarkTheme() noexcept;
void SetSystemSleepInhibited(bool inhibit) noexcept;
[[nodiscard]] bool ExecuteSystemPowerAction(SystemPowerAction action) noexcept;

[[nodiscard]] bool ShellOpenFile(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool ShellOpenWithDialog(HWND owner, const std::filesystem::path& path) noexcept;
[[nodiscard]] bool ShellRevealInExplorer(const std::filesystem::path& path) noexcept;
[[nodiscard]] bool RunPostDownloadCommand(std::string_view executable,
                                          std::string_view args_template,
                                          const std::filesystem::path& file_path) noexcept;

} // namespace rdm
