#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "base/result.hpp"
#include "os/system_proxy.hpp"

namespace rdm {

enum class ThemeMode : std::uint8_t { System = 0, Dark = 1, Light = 2 };

enum class PostQueueAction : std::uint8_t {
    None = 0,
    Sleep = 1,
    Hibernate = 2,
    Shutdown = 3,
    RunCommand = 4
};

[[nodiscard]] bool CategoryNamesEqual(std::string_view left, std::string_view right);

struct CategoryRule {
    std::string name;
    std::filesystem::path save_dir;
    std::vector<std::string> extensions;
};

struct SchedulerSettings {
    bool enabled{false};
    std::uint16_t start_minute{0};
    std::uint16_t stop_minute{0};
    std::uint8_t days_mask{0x7F}; // bit 0=Sun..6=Sat
    PostQueueAction post_action{PostQueueAction::None};
    std::string post_command;
};

struct AppSettings {
    std::uint32_t version{1};
    std::filesystem::path default_save_dir;
    std::uint32_t max_concurrent_downloads{3};
    std::uint32_t default_connections_per_download{8};
    std::uint64_t global_speed_limit_bps{0};
    ProxyConfig proxy;
    ThemeMode theme_mode{ThemeMode::System};
    bool clipboard_monitor{false};
    bool start_with_windows{false};
    bool close_to_tray{false};
    bool show_progress_windows{true};
    bool check_revocation{false};
    SchedulerSettings scheduler;
    std::vector<CategoryRule> categories;

    [[nodiscard]] static AppSettings Defaults(const std::filesystem::path& base_download_dir);
    [[nodiscard]] std::string CategorizeFilename(std::string_view filename) const;
    [[nodiscard]] std::filesystem::path SaveDirForCategory(std::string_view category) const;
};

[[nodiscard]] Result<void> SaveSettingsAtomic(const std::filesystem::path& path,
                                              const AppSettings& settings);
[[nodiscard]] Result<AppSettings> LoadSettings(const std::filesystem::path& path,
                                               const std::filesystem::path& default_download_dir);

} // namespace rdm
