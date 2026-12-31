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

bool DownloadQueue::MoveUp(DownloadId id) noexcept {
    SortEntries();
    const auto it = std::ranges::find(entries_, id, &Entry::id);
    if (it == entries_.end() || it == entries_.begin() || (it - 1)->priority != it->priority) {
        return false;
    }
    std::swap(it->seq, (it - 1)->seq);
    return true;
}

bool DownloadQueue::MoveDown(DownloadId id) noexcept {
    SortEntries();
    const auto it = std::ranges::find(entries_, id, &Entry::id);
    if (it == entries_.end() || it + 1 == entries_.end() || (it + 1)->priority != it->priority) {
        return false;
    }
    std::swap(it->seq, (it + 1)->seq);
    return true;
}

bool DownloadQueue::MoveToBottom(DownloadId id) noexcept {
    SortEntries();
    const auto it = std::ranges::find(entries_, id, &Entry::id);
    if (it == entries_.end() || it + 1 == entries_.end() || (it + 1)->priority != it->priority) {
        return false;
    }
    it->seq = next_seq_++;
    return true;
}

bool DownloadQueue::DispatchBefore(const Entry& a, const Entry& b) noexcept {
    if (a.priority != b.priority) {
        return a.priority > b.priority;
    }
    return a.seq < b.seq;
}

void DownloadQueue::SortEntries() noexcept {
    std::ranges::sort(entries_, DispatchBefore);
}

std::vector<DownloadId> DownloadQueue::OrderedIds() const {
    auto ordered = entries_;
    std::ranges::sort(ordered, DispatchBefore);
    std::vector<DownloadId> ids;
    ids.reserve(ordered.size());
    for (const auto& entry : ordered) {
        ids.push_back(entry.id);
    }
    return ids;
}

std::vector<DownloadId> DownloadQueue::SelectToStart(std::uint32_t currently_active) {
    std::vector<DownloadId> out;
    if (currently_active >= max_concurrent_ || entries_.empty()) {
        return out;
    }
    SortEntries();
    const std::size_t slots = std::min<std::size_t>(max_concurrent_ - currently_active, entries_.size());
    out.reserve(slots);
    for (std::size_t i = 0; i < slots; ++i) {
        out.push_back(entries_.at(i).id);
    }
    entries_.erase(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(slots));
    return out;
}

} // namespace rdm
