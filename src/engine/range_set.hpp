#pragma once

#include <compare>
#include <cstdint>
#include <span>
#include <vector>

namespace rdm {

struct ByteRange {
    std::uint64_t begin{0};
    std::uint64_t end{0};

    [[nodiscard]] constexpr std::uint64_t Length() const noexcept {
        return end > begin ? (end - begin) : 0;
    }

    auto operator<=>(const ByteRange&) const = default;
};

class RangeSet {
public:
    void Clear() noexcept;
    void Insert(std::uint64_t begin, std::uint64_t end);
    void Insert(ByteRange range) { Insert(range.begin, range.end); }

    [[nodiscard]] bool Contains(std::uint64_t begin, std::uint64_t end) const noexcept;
    [[nodiscard]] std::uint64_t TotalBytes() const noexcept;
    [[nodiscard]] std::vector<ByteRange> Gaps(std::uint64_t total_size) const;
    [[nodiscard]] std::span<const ByteRange> Ranges() const noexcept { return ranges_; }
    [[nodiscard]] bool Empty() const noexcept { return ranges_.empty(); }

private:
    std::vector<ByteRange> ranges_;
};

} // namespace rdm
