#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "engine/range_set.hpp"

TEST(RangeSetTest, MergesOverlappingAndAdjacentIntervals) {
    rdm::RangeSet set;
    set.Insert(10, 20);
    set.Insert(30, 40);
    set.Insert(20, 30);
    ASSERT_EQ(set.Ranges().size(), 1U);
    EXPECT_EQ(set.Ranges()[0].begin, 10U);
    EXPECT_EQ(set.Ranges()[0].end, 40U);
    EXPECT_EQ(set.TotalBytes(), 30U);
    EXPECT_TRUE(set.Contains(10, 40));
    EXPECT_TRUE(set.Contains(15, 25));
    EXPECT_FALSE(set.Contains(5, 15));
}

TEST(RangeSetTest, ComputesGapsWithinFileSize) {
    rdm::RangeSet set;
    set.Insert(100, 200);
    set.Insert(350, 500);
    auto gaps = set.Gaps(600);
    ASSERT_EQ(gaps.size(), 3U);
    EXPECT_EQ(gaps[0], (rdm::ByteRange{0, 100}));
    EXPECT_EQ(gaps[1], (rdm::ByteRange{200, 350}));
    EXPECT_EQ(gaps[2], (rdm::ByteRange{500, 600}));
}

TEST(RangeSetTest, MatchesVectorBoolModelUnderRandomInsertions) {
    constexpr std::size_t kSize = 512;
    std::vector<bool> model(kSize, false);
    rdm::RangeSet set;
    std::mt19937 rng(42);
    std::uniform_int_distribution<std::size_t> pos_dist(0, kSize);

    for (int step = 0; step < 300; ++step) {
        std::size_t a = pos_dist(rng);
        std::size_t b = pos_dist(rng);
        if (a > b) {
            std::swap(a, b);
        }
        set.Insert(a, b);
        for (std::size_t i = a; i < b; ++i) {
            model[i] = true;
        }
        std::uint64_t expected_total = 0;
        for (bool bit : model) {
            if (bit) {
                ++expected_total;
            }
        }
        EXPECT_EQ(set.TotalBytes(), expected_total);

        const auto ranges = set.Ranges();
        for (std::size_t i = 1; i < ranges.size(); ++i) {
            EXPECT_LT(ranges[i - 1].end, ranges[i].begin);
        }
    }
}
