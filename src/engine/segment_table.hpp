#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "engine/range_set.hpp"

namespace rdm {

using SegmentId = std::uint64_t;

struct Segment {
    SegmentId id{0};
    std::uint64_t begin{0};
    std::uint64_t cursor{0};
    std::uint64_t end{0};

    [[nodiscard]] constexpr std::uint64_t Remaining() const noexcept {
        return end > cursor ? (end - cursor) : 0;
    }
};

struct AdvanceResult {
    std::uint64_t accepted_bytes{0};
    bool finished{false};
};

class SegmentTable {
public:
    static constexpr std::uint64_t kSplitAlignment = 64ULL * 1024ULL;
    static constexpr std::uint64_t kDefaultMinSplit = 1024ULL * 1024ULL;

    explicit SegmentTable(std::uint64_t total_size,
                          std::uint64_t min_split_bytes = kDefaultMinSplit,
                          std::uint64_t align_bytes = kSplitAlignment);

    SegmentTable(std::uint64_t total_size, RangeSet durable,
                 std::uint64_t min_split_bytes = kDefaultMinSplit,
                 std::uint64_t align_bytes = kSplitAlignment);

    [[nodiscard]] std::optional<Segment> Acquire();
    [[nodiscard]] std::optional<Segment> Split();
    [[nodiscard]] std::optional<Segment> AcquireOrSplit();

    AdvanceResult Advance(SegmentId id, std::uint64_t bytes);
    void Release(SegmentId id);
    void MarkDurable(std::uint64_t begin, std::uint64_t end);

    [[nodiscard]] std::optional<Segment> Find(SegmentId id) const noexcept;
    [[nodiscard]] std::span<const Segment> ActiveSegments() const noexcept { return active_; }
    [[nodiscard]] const RangeSet& Downloaded() const noexcept { return downloaded_; }
    [[nodiscard]] const RangeSet& Durable() const noexcept { return durable_; }
    [[nodiscard]] std::uint64_t TotalSize() const noexcept { return total_size_; }
    [[nodiscard]] bool IsDownloaded() const noexcept;
    [[nodiscard]] bool IsDurableComplete() const noexcept;
    [[nodiscard]] bool CheckInvariants() const noexcept;

private:
    [[nodiscard]] std::vector<ByteRange> UnassignedGaps() const;

    std::uint64_t total_size_{0};
    std::uint64_t min_split_bytes_{kDefaultMinSplit};
    std::uint64_t align_bytes_{kSplitAlignment};
    SegmentId next_id_{1};
    RangeSet downloaded_;
    RangeSet durable_;
    std::vector<Segment> active_;
};

} // namespace rdm
