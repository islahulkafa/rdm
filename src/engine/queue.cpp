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

bool DownloadQueue::SetPriority(DownloadId id, DownloadPriority priority) noexcept {
    for (auto& e : entries_) {
        if (e.id == id) {
            e.priority = priority;
            return true;
        }
    }
    return false;
}

bool DownloadQueue::MoveToFront(DownloadId id) noexcept {
    Entry* target = nullptr;
    std::int64_t min_seq = 0;
    bool has_min = false;
    for (auto& e : entries_) {
        if (!has_min || e.seq < min_seq) {
            min_seq = e.seq;
            has_min = true;
        }
        if (e.id == id) {
            target = &e;
        }
    }
    if (target == nullptr) {
        return false;
    }
    target->seq = min_seq - 1;
    return true;
}

std::vector<DownloadId> DownloadQueue::SelectToStart(std::uint32_t currently_active) {
    std::vector<DownloadId> out;
    if (currently_active >= max_concurrent_ || entries_.empty()) {
        return out;
    }
    std::ranges::stable_sort(entries_, [](const Entry& a, const Entry& b) {
        if (a.priority != b.priority) {
            return static_cast<std::uint8_t>(a.priority) > static_cast<std::uint8_t>(b.priority);
        }
        return a.seq < b.seq;
    });
    const std::size_t slots = std::min<std::size_t>(max_concurrent_ - currently_active, entries_.size());
    out.reserve(slots);
    for (std::size_t i = 0; i < slots; ++i) {
        out.push_back(entries_.at(i).id);
    }
    entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(slots));
    return out;
}

} // namespace rdm
