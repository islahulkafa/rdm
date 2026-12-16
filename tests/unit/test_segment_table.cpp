#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

#include "engine/segment_table.hpp"

TEST(SegmentTableTest, AcquiresAndSplitsLargestRemainingAt64KibAlignment) {
    constexpr std::uint64_t kTotal = 16ULL * 1024ULL * 1024ULL;
    rdm::SegmentTable table(kTotal);

    auto s1 = table.Acquire();
    ASSERT_TRUE(s1.has_value());
    EXPECT_EQ(s1->begin, 0U);
    EXPECT_EQ(s1->end, kTotal);

    auto s2 = table.AcquireOrSplit();
    ASSERT_TRUE(s2.has_value());
    EXPECT_EQ(s2->begin % rdm::SegmentTable::kSplitAlignment, 0U);
    EXPECT_EQ(s2->begin, 8ULL * 1024ULL * 1024ULL);
    EXPECT_EQ(s2->end, kTotal);

    const auto updated_s1 = table.Find(s1->id);
    ASSERT_TRUE(updated_s1.has_value());
    EXPECT_EQ(updated_s1->end, s2->begin);
    EXPECT_TRUE(table.CheckInvariants());
}

TEST(SegmentTableTest, RefusesSplitBelowMinimumThreshold) {
    constexpr std::uint64_t kTotal = 1536ULL * 1024ULL; // 1.5 MiB < 2 * 1 MiB
    rdm::SegmentTable table(kTotal);
    ASSERT_TRUE(table.Acquire().has_value());
    EXPECT_FALSE(table.Split().has_value());
    EXPECT_TRUE(table.CheckInvariants());
}

TEST(SegmentTableTest, PreservesTilingInvariantAcrossRandomizedEvents) {
    constexpr std::uint64_t kTotal = 32ULL * 1024ULL * 1024ULL;
    rdm::SegmentTable table(kTotal);
    std::mt19937 rng(12345);

    std::vector<rdm::SegmentId> active;
    if (auto first = table.Acquire()) {
        active.push_back(first->id);
    }

    for (int step = 0; step < 500 && !table.IsDownloaded(); ++step) {
        const std::uint32_t op = rng() % 10;
        if (op < 3 && active.size() < 8) {
            if (auto seg = table.AcquireOrSplit()) {
                active.push_back(seg->id);
            }
        } else if (op < 8 && !active.empty()) {
            const std::size_t idx = rng() % active.size();
            const rdm::SegmentId id = active[idx];
            const std::uint64_t chunk = (1ULL + (rng() % 512ULL)) * 1024ULL;
            auto adv = table.Advance(id, chunk);
            if (adv.finished) {
                table.Release(id);
                active.erase(active.begin() + static_cast<std::ptrdiff_t>(idx));
            }
        } else if (!active.empty()) {
            const std::size_t idx = rng() % active.size();
            table.Release(active[idx]);
            active.erase(active.begin() + static_cast<std::ptrdiff_t>(idx));
        }
        ASSERT_TRUE(table.CheckInvariants()) << "Invariant violated at step " << step;
    }

    // Drain remaining gaps with a single sequential pass.
    for (const auto id : active) {
        table.Release(id);
    }
    while (!table.IsDownloaded()) {
        auto seg = table.Acquire();
        ASSERT_TRUE(seg.has_value());
        while (!table.Advance(seg->id, 1024ULL * 1024ULL).finished) {
        }
        table.Release(seg->id);
    }
    EXPECT_TRUE(table.IsDownloaded());
    EXPECT_EQ(table.Downloaded().TotalBytes(), kTotal);
    EXPECT_TRUE(table.CheckInvariants());
}
