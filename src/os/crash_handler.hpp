#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string_view>

namespace rdm {

struct CrashNotice {
    std::filesystem::path dump_path;
    std::filesystem::path log_path;
};

// Best-effort process-wide diagnostics. No data is uploaded.
void InstallCrashHandler(const std::filesystem::path& state_dir,
                         std::string_view app_version) noexcept;
// Only supply pre-redacted UTF-8 text; updates may be dropped during contention.
void UpdateCrashLogSnapshot(std::string_view redacted_recent_logs) noexcept;
void UninstallCrashHandler() noexcept;
void PruneCrashDirectory(const std::filesystem::path& crashes_dir,
                         std::size_t keep_latest = 5U) noexcept;
[[nodiscard]] std::optional<CrashNotice>
ConsumeNewCrashNotice(const std::filesystem::path& state_dir) noexcept;

} // namespace rdm
