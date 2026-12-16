#include "engine/queue.hpp"

#include <algorithm>

namespace rdm {

void DownloadQueue::Enqueue(DownloadId id, DownloadPriority priority) {
    Remove(id);
    entries_.push_back(Entry{.id = id, .priority = priority, .seq = next_seq_++});
}

void DownloadQueue::Remove(DownloadId id) {
    std::erase_if(entries_, [id](const Entry& e) { return e.id == id; });
}

std::vector<DownloadId> DownloadQueue::SelectToStart(std::uint32_t currently_active) {
    std::vector<DownloadId> out;
    if (currently_active >= max_concurrent_ || entries_.empty()) {
        return out;
    }
    std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
        if (a.priority != b.priority) {
            return static_cast<std::uint8_t>(a.priority) > static_cast<std::uint8_t>(b.priority);
        }
        return a.seq < b.seq;
    });
    const std::size_t slots = std::min<std::size_t>(max_concurrent_ - currently_active, entries_.size());
    out.reserve(slots);
    for (std::size_t i = 0; i < slots; ++i) {
        out.push_back(entries_[i].id);
    }
    entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(slots));
    return out;
}

} // namespace rdm
