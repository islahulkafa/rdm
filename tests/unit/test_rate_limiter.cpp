#include <gtest/gtest.h>

#include "engine/rate_limiter.hpp"
#include "engine/speed_meter.hpp"
#include "support/fake_clock.hpp"

TEST(RateLimiterTest, EnforcesChainedTokenBucketsDeterministically) {
    rdm::testing::FakeClock clock;
    rdm::RateLimiter global_lim(1000, clock);   // 1000 B/s
    rdm::RateLimiter task_lim(2000, clock, &global_lim);

    // Initial burst allows up to burst cap; drain it, then check pacing.
    const std::size_t initial = task_lim.Request(100000);
    EXPECT_GT(initial, 0U);
    EXPECT_EQ(task_lim.Request(1024), 0U);

    clock.Advance(std::chrono::milliseconds(500));
    const std::size_t after_half_sec = task_lim.Request(10000);
    // Global limiter refills 500 bytes in 500 ms, task refills 1000 -> capped at 500.
    EXPECT_EQ(after_half_sec, 500U);
}

TEST(SpeedMeterTest, SmoothsRateAndEstimatesEta) {
    rdm::testing::FakeClock clock;
    rdm::SpeedMeter meter(clock);

    for (int s = 0; s < 5; ++s) {
        meter.AddBytes(1'000'000);
        clock.Advance(std::chrono::seconds(1));
    }
    const auto bps = meter.BytesPerSecond();
    EXPECT_GT(bps, 800'000U);
    EXPECT_LT(bps, 1'200'000U);

    const auto eta = meter.EtaSeconds(10'000'000);
    ASSERT_TRUE(eta.has_value());
    EXPECT_GE(*eta, 8U);
    EXPECT_LE(*eta, 13U);
}
