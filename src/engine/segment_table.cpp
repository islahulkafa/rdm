#include "engine/segment_table.hpp"

#include <algorithm>

namespace rdm {

SegmentTable::SegmentTable(std::uint64_t total_size, std::uint64_t min_split_bytes,
                           std::uint64_t align_bytes)
    : total_size_(total_size),
      min_split_bytes_(std::max<std::uint64_t>(min_split_bytes, 1)),
      align_bytes_(std::max<std::uint64_t>(align_bytes, 1)) {}

SegmentTable::SegmentTable(std::uint64_t total_size, RangeSet durable,
                           std::uint64_t min_split_bytes, std::uint64_t align_bytes)
    : total_size_(total_size),
      min_split_bytes_(std::max<std::uint64_t>(min_split_bytes, 1)),
      align_bytes_(std::max<std::uint64_t>(align_bytes, 1)),
      downloaded_(durable),
      durable_(std::move(durable)) {}

std::vector<ByteRange> SegmentTable::UnassignedGaps() const {
    RangeSet occupied = downloaded_;
    for (const auto& seg : active_) {
        occupied.Insert(seg.cursor, seg.end);
    }
    return occupied.Gaps(total_size_);
}

std::optional<Segment> SegmentTable::Acquire() {
    const auto gaps = UnassignedGaps();
    if (gaps.empty()) {
        return std::nullopt;
    }
    const ByteRange gap = gaps.front();
    Segment seg{.id = next_id_++, .begin = gap.begin, .cursor = gap.begin, .end = gap.end};
    active_.push_back(seg);
    return seg;
}

std::optional<Segment> SegmentTable::Split() {
    Segment* best = nullptr;
    std::uint64_t best_rem = 0;
    for (auto& seg : active_) {
        const std::uint64_t rem = seg.Remaining();
        if (rem >= 2ULL * min_split_bytes_ && rem > best_rem) {
            best = &seg;
            best_rem = rem;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }

    const std::uint64_t raw_mid = best->cursor + (best_rem / 2ULL);
    std::uint64_t mid = (raw_mid / align_bytes_) * align_bytes_;
    if (mid <= best->cursor || (mid - best->cursor) < min_split_bytes_) {
        const std::uint64_t min_mid = best->cursor + min_split_bytes_;
        mid = ((min_mid + align_bytes_ - 1ULL) / align_bytes_) * align_bytes_;
    }
    if (mid <= best->cursor || mid >= best->end || (best->end - mid) < min_split_bytes_ ||
        (mid - best->cursor) < min_split_bytes_) {
        return std::nullopt;
    }

    const std::uint64_t old_end = best->end;
    best->end = mid;
    Segment spawned{.id = next_id_++, .begin = mid, .cursor = mid, .end = old_end};
    active_.push_back(spawned);
    return spawned;
}

std::optional<Segment> SegmentTable::AcquireOrSplit() {
    if (auto seg = Acquire()) {
        return seg;
    }
    return Split();
}

AdvanceResult SegmentTable::Advance(SegmentId id, std::uint64_t bytes) {
    for (auto& seg : active_) {
        if (seg.id == id) {
            const std::uint64_t rem = seg.Remaining();
            const std::uint64_t take = std::min(bytes, rem);
            if (take > 0) {
                downloaded_.Insert(seg.cursor, seg.cursor + take);
                seg.cursor += take;
            }
            return AdvanceResult{.accepted_bytes = take, .finished = seg.cursor >= seg.end};
        }
    }
    return AdvanceResult{};
}

void SegmentTable::Release(SegmentId id) {
    std::erase_if(active_, [id](const Segment& s) { return s.id == id; });
}

void SegmentTable::MarkDurable(std::uint64_t begin, std::uint64_t end) {
    durable_.Insert(begin, end);
}

std::optional<Segment> SegmentTable::Find(SegmentId id) const noexcept {
    for (const auto& seg : active_) {
        if (seg.id == id) {
            return seg;
        }
    }
    return std::nullopt;
}

bool SegmentTable::IsDownloaded() const noexcept {
    return downloaded_.TotalBytes() >= total_size_;
}

bool SegmentTable::IsDurableComplete() const noexcept {
    return durable_.TotalBytes() >= total_size_;
}

bool SegmentTable::CheckInvariants() const noexcept {
    std::uint64_t accounted = downloaded_.TotalBytes();
    RangeSet check = downloaded_;
    for (const auto& seg : active_) {
        if (seg.cursor < seg.begin || seg.cursor > seg.end || seg.end > total_size_) {
            return false;
        }
        const std::uint64_t before = check.TotalBytes();
        check.Insert(seg.cursor, seg.end);
        const std::uint64_t added = check.TotalBytes() - before;
        if (added != seg.Remaining()) {
            return false;
        }
        accounted += added;
    }
    const auto gaps = check.Gaps(total_size_);
    for (const auto& g : gaps) {
        accounted += g.Length();
    }
    return accounted == total_size_;
}

} // namespace rdm
