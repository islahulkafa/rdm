#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

namespace rdm {

struct DiskSpaceInfo {
    std::uint64_t available_bytes{0};
    std::uint64_t total_bytes{0};
};

[[nodiscard]] std::optional<DiskSpaceInfo> QueryDiskSpace(
    const std::filesystem::path& path) noexcept;

[[nodiscard]] std::filesystem::path CurrentExeDirectory();
[[nodiscard]] bool IsPortableMode();
[[nodiscard]] std::filesystem::path ResolveStateDirectory();
[[nodiscard]] std::filesystem::path DefaultDownloadDirectory();

} // namespace rdm
