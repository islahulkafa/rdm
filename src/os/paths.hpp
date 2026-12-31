#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

#include "base/result.hpp"

namespace rdm {

struct DiskSpaceInfo {
    std::uint64_t available_bytes{0};
    std::uint64_t total_bytes{0};
};

[[nodiscard]] std::optional<DiskSpaceInfo> QueryDiskSpace(
    const std::filesystem::path& path) noexcept;
[[nodiscard]] std::uint64_t AllocatedBytesOnDisk(const std::filesystem::path& path) noexcept;
[[nodiscard]] Result<void> ValidateDiskSpace(std::uint64_t required_bytes,
                                            std::uint64_t existing_allocated_bytes,
                                            std::uint64_t available_bytes);
[[nodiscard]] Result<void> CheckAvailableDiskSpace(const std::filesystem::path& path,
                                                  std::uint64_t required_bytes,
                                                  std::uint64_t existing_allocated_bytes = 0);

[[nodiscard]] std::filesystem::path CurrentExeDirectory();
[[nodiscard]] bool IsPortableMode();
[[nodiscard]] std::filesystem::path ResolveStateDirectory();
[[nodiscard]] std::filesystem::path DefaultDownloadDirectory();

} // namespace rdm
