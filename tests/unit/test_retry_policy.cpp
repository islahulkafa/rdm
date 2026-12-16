#include <gtest/gtest.h>

#include "engine/retry_policy.hpp"

TEST(RetryPolicyTest, ExponentialBackoffCapsAt60SecondsAndHonorsRetryAfter) {
    rdm::RetryPolicy policy;
    const auto d0 = policy.NextDelay(0, std::nullopt, 0);
    const auto d1 = policy.NextDelay(1, std::nullopt, 0);
    const auto d10 = policy.NextDelay(10, std::nullopt, 0);

    EXPECT_GE(d0.count(), 800);
    EXPECT_LE(d0.count(), 1200);
    EXPECT_GE(d1.count(), 1600);
    EXPECT_LE(d1.count(), 2400);
    EXPECT_GE(d10.count(), 48000);
    EXPECT_LE(d10.count(), 72000);

    const auto honored = policy.NextDelay(0, 120U, 0);
    EXPECT_EQ(honored.count(), 120000);
}

TEST(RetryPolicyTest, IdentifiesRetryableStatuses) {
    EXPECT_TRUE(rdm::RetryPolicy::IsRetryableHttpStatus(429));
    EXPECT_TRUE(rdm::RetryPolicy::IsRetryableHttpStatus(503));
    EXPECT_FALSE(rdm::RetryPolicy::IsRetryableHttpStatus(404));
    EXPECT_FALSE(rdm::RetryPolicy::IsRetryableHttpStatus(403));
}
