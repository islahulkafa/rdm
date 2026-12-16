#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "engine/download_task.hpp"
#include "engine/queue.hpp"

namespace rdm {

struct DownloadItemSnapshot {
    DownloadId id{0};
    std::string url;
    std::string filename;
    std::string category;
    std::filesystem::path save_dir;
    std::filesystem::path part_path;
    std::filesystem::path final_path;
    TaskState state{TaskState::Queued};
    DownloadPriority priority{DownloadPriority::Normal};
    std::optional<std::uint64_t> total_size;
    std::uint64_t downloaded_bytes{0};
    std::uint64_t speed_bps{0};
    std::optional<std::uint64_t> eta_seconds;
    bool resumable{false};
    std::uint32_t active_connections{0};
    std::uint32_t max_connections{0};
    std::uint64_t speed_limit_bps{0};
    std::int64_t added_at_epoch_sec{0};
    std::int64_t completed_at_epoch_sec{0};
    std::int64_t last_try_epoch_sec{0};
    std::string error_message;
    std::vector<SegmentProgress> segments; // Populated only for subscribed IDs.
};

struct EngineSnapshot {
    std::uint64_t seq{0};
    std::vector<DownloadItemSnapshot> items;
    std::uint64_t total_speed_bps{0};
    std::uint32_t active_count{0};
    std::uint32_t queued_count{0};
    std::uint64_t free_disk_bytes{0};
    bool queue_running{false};
};

} // namespace rdm
