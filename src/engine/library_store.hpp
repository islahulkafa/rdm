#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "base/result.hpp"
#include "engine/download_task.hpp"
#include "engine/queue.hpp"

namespace rdm {

struct DownloadRecord {
    std::uint64_t id{0};
    std::string url;
    std::vector<std::string> mirrors;
    std::string filename;
    std::string category{"General"};
    std::filesystem::path save_dir;
    std::filesystem::path part_path;
    std::filesystem::path final_path;
    TaskState state{TaskState::Queued};
    DownloadPriority priority{DownloadPriority::Normal};
    std::optional<std::uint64_t> total_size;
    std::uint64_t downloaded_bytes{0};
    std::uint32_t max_connections{8};
    std::uint64_t speed_limit_bps{0};
    std::string checksum;
    std::string referer;
    std::string cookies;
    std::string user_agent;
    std::int64_t added_at_epoch_sec{0};
    std::int64_t completed_at_epoch_sec{0};
    std::int64_t last_try_epoch_sec{0};
    std::string error_message;
};

struct LoadedLibrary {
    std::vector<DownloadRecord> records;
    std::vector<DownloadId> queue_order;
};

[[nodiscard]] Result<void> SaveLibraryAtomic(const std::filesystem::path& path,
                                             const std::vector<DownloadRecord>& records,
                                             std::span<const DownloadId> queue_order = {});
[[nodiscard]] Result<std::vector<DownloadRecord>> LoadLibrary(const std::filesystem::path& path);
[[nodiscard]] Result<LoadedLibrary> LoadLibraryWithQueue(const std::filesystem::path& path);

} // namespace rdm
