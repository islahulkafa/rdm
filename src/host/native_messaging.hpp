#pragma once

#include <filesystem>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>

#include "base/result.hpp"
#include "os/pipe.hpp"

namespace rdm {

inline constexpr std::string_view kNativeHostName = "com.rdm.host";
inline constexpr std::string_view kDefaultChromeExtensionId =
    "kfbclcnmladcidhjhdbjiminmdkofkpp";
inline constexpr std::string_view kDefaultFirefoxAddonId =
    "rdm@rapid-download-manager.local";

[[nodiscard]] Result<std::string> ReadNativeMessage(std::istream& in);
[[nodiscard]] Result<void> WriteNativeMessage(std::ostream& out, std::string_view json);
[[nodiscard]] Result<PipeCommand> ParseNativeHostRequest(std::string_view json);

bool ProcessNativeMessageOnce(std::istream& in, std::ostream& out,
                              const std::wstring& pipe_name);

[[nodiscard]] std::string BuildChromeNativeHostManifest(
    const std::filesystem::path& host_exe,
    std::string_view extension_id = kDefaultChromeExtensionId);
[[nodiscard]] std::string BuildFirefoxNativeHostManifest(
    const std::filesystem::path& host_exe,
    std::string_view addon_id = kDefaultFirefoxAddonId);

[[nodiscard]] Result<void> RegisterBrowserMessagingHosts(
    const std::filesystem::path& manifest_dir, const std::filesystem::path& host_exe,
    std::string_view chrome_extension_id = kDefaultChromeExtensionId,
    std::string_view firefox_addon_id = kDefaultFirefoxAddonId);

} // namespace rdm
