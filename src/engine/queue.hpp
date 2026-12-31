#pragma once

#include <cstdint>
#include <vector>

namespace rdm {

using DownloadId = std::uint64_t;

enum class DownloadPriority : std::uint8_t { Low = 0, Normal = 1, High = 2 };

class DownloadQueue {
public:
    explicit DownloadQueue(std::uint32_t max_concurrent = 3) noexcept
        : max_concurrent_(max_concurrent == 0 ? 1 : max_concurrent) {}

    void SetMaxConcurrent(std::uint32_t max_concurrent) noexcept {
        max_concurrent_ = max_concurrent == 0 ? 1 : max_concurrent;
    }
    [[nodiscard]] std::uint32_t MaxConcurrent() const noexcept { return max_concurrent_; }

    void Enqueue(DownloadId id, DownloadPriority priority = DownloadPriority::Normal);
    void Remove(DownloadId id);
    bool SetPriority(DownloadId id, DownloadPriority priority) noexcept;
    bool MoveToFront(DownloadId id) noexcept;
    bool MoveUp(DownloadId id) noexcept;
    bool MoveDown(DownloadId id) noexcept;
    bool MoveToBottom(DownloadId id) noexcept;
    [[nodiscard]] std::vector<DownloadId> OrderedIds() const;
    [[nodiscard]] std::vector<DownloadId> SelectToStart(std::uint32_t currently_active);
    [[nodiscard]] std::size_t PendingCount() const noexcept { return entries_.size(); }

private:
    struct Entry {
        DownloadId id{0};
        DownloadPriority priority{DownloadPriority::Normal};
        std::int64_t seq{0};
    };

    static bool DispatchBefore(const Entry& a, const Entry& b) noexcept;
    void SortEntries() noexcept;

    std::uint32_t max_concurrent_{3};
    std::int64_t next_seq_{1};
    std::vector<Entry> entries_;
};

} // namespace rdm
