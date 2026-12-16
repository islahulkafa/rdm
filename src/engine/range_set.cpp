#include "engine/range_set.hpp"

#include <algorithm>

namespace rdm {

void RangeSet::Clear() noexcept {
    ranges_.clear();
}

void RangeSet::Insert(std::uint64_t begin, std::uint64_t end) {
    if (begin >= end) {
        return;
    }
    auto it = std::lower_bound(ranges_.begin(), ranges_.end(), begin,
                               [](const ByteRange& r, std::uint64_t val) { return r.end < val; });
    std::uint64_t merged_begin = begin;
    std::uint64_t merged_end = end;
    auto erase_begin = it;
    while (it != ranges_.end() && it->begin <= merged_end) {
        merged_begin = std::min(merged_begin, it->begin);
        merged_end = std::max(merged_end, it->end);
        ++it;
    }
    if (erase_begin == it) {
        ranges_.insert(erase_begin, ByteRange{merged_begin, merged_end});
    } else {
        *erase_begin = ByteRange{merged_begin, merged_end};
        ranges_.erase(erase_begin + 1, it);
    }
}

bool RangeSet::Contains(std::uint64_t begin, std::uint64_t end) const noexcept {
    if (begin >= end) {
        return true;
    }
    auto it = std::upper_bound(ranges_.begin(), ranges_.end(), begin,
                               [](std::uint64_t val, const ByteRange& r) { return val < r.begin; });
    if (it == ranges_.begin()) {
        return false;
    }
    --it;
    return it->begin <= begin && it->end >= end;
}

std::uint64_t RangeSet::TotalBytes() const noexcept {
    std::uint64_t total = 0;
    for (const auto& r : ranges_) {
        total += r.Length();
    }
    return total;
}

std::vector<ByteRange> RangeSet::Gaps(std::uint64_t total_size) const {
    std::vector<ByteRange> gaps;
    std::uint64_t pos = 0;
    for (const auto& r : ranges_) {
        if (r.begin >= total_size) {
            break;
        }
        if (r.begin > pos) {
            gaps.push_back(ByteRange{pos, r.begin});
        }
        pos = std::max(pos, std::min(r.end, total_size));
    }
    if (pos < total_size) {
        gaps.push_back(ByteRange{pos, total_size});
    }
    return gaps;
}

} // namespace rdm
