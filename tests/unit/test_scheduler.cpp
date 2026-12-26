#include <gtest/gtest.h>

#include <chrono>

#include "engine/scheduler.hpp"
#include "support/fake_clock.hpp"

namespace {

using namespace std::chrono;
using namespace std::chrono_literals;

constexpr sys_days kMonday = 2026y / January / 5;

void ExpectIdle(const rdm::SchedulerDecision& decision) {
    EXPECT_FALSE(decision.start_queue);
    EXPECT_FALSE(decision.stop_queue);
    EXPECT_EQ(decision.post_action, rdm::PostQueueAction::None);
}

TEST(SchedulerTest, DisabledSchedulerEmitsNoActions) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 8h);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.start_minute = 8 * 60;
    settings.stop_minute = 17 * 60;
    settings.post_action = rdm::PostQueueAction::Sleep;
    scheduler.Configure(settings);

    ExpectIdle(scheduler.Evaluate(1, 0));
    ExpectIdle(scheduler.Evaluate(0, 0));
    clock.Advance(9h);
    ExpectIdle(scheduler.Evaluate(0, 0));
}

TEST(SchedulerTest, StartsAtOpeningAndStopsAtClosingExactlyOnce) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 7h + 59min);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.enabled = true;
    settings.start_minute = 8 * 60;
    settings.stop_minute = 17 * 60;
    scheduler.Configure(settings);

    ExpectIdle(scheduler.Evaluate(0, 1));
    clock.Advance(1min);
    const auto opening = scheduler.Evaluate(0, 1);
    EXPECT_TRUE(opening.start_queue);
    EXPECT_FALSE(opening.stop_queue);
    ExpectIdle(scheduler.Evaluate(1, 0));

    clock.Advance(8h + 59min);
    ExpectIdle(scheduler.Evaluate(1, 0));
    clock.Advance(1min);
    const auto closing = scheduler.Evaluate(1, 0);
    EXPECT_FALSE(closing.start_queue);
    EXPECT_TRUE(closing.stop_queue);
    ExpectIdle(scheduler.Evaluate(0, 0));
}

TEST(SchedulerTest, MidnightCrossingWindowStaysActiveAcrossDayBoundary) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 22h + 59min);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.enabled = true;
    settings.start_minute = 23 * 60;
    settings.stop_minute = 2 * 60;
    scheduler.Configure(settings);

    ExpectIdle(scheduler.Evaluate(0, 1));
    clock.Advance(1min);
    EXPECT_TRUE(scheduler.Evaluate(0, 1).start_queue);
    clock.Advance(1h);
    ExpectIdle(scheduler.Evaluate(1, 0));
    clock.Advance(1h + 59min);
    ExpectIdle(scheduler.Evaluate(1, 0));
    clock.Advance(1min);
    EXPECT_TRUE(scheduler.Evaluate(1, 0).stop_queue);
}

TEST(SchedulerTest, AppliesWeekdayMaskAtTheSameTimeOfDay) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 10h);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.enabled = true;
    settings.start_minute = 8 * 60;
    settings.stop_minute = 17 * 60;
    settings.days_mask = 1U << 2U; // Tuesday only.
    scheduler.Configure(settings);

    ExpectIdle(scheduler.Evaluate(0, 1));
    clock.Advance(24h);
    EXPECT_TRUE(scheduler.Evaluate(0, 1).start_queue);
    clock.Advance(24h);
    EXPECT_TRUE(scheduler.Evaluate(1, 0).stop_queue);
    ExpectIdle(scheduler.Evaluate(0, 1));
}

TEST(SchedulerTest, EmitsOnePostActionPerWindowWhenWorkDrains) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 8h);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.enabled = true;
    settings.start_minute = 8 * 60;
    settings.stop_minute = 17 * 60;
    settings.post_action = rdm::PostQueueAction::Sleep;
    scheduler.Configure(settings);

    const auto opening = scheduler.Evaluate(0, 0);
    EXPECT_TRUE(opening.start_queue);
    EXPECT_EQ(opening.post_action, rdm::PostQueueAction::None);
    ExpectIdle(scheduler.Evaluate(0, 1));
    ExpectIdle(scheduler.Evaluate(1, 0));
    EXPECT_EQ(scheduler.Evaluate(0, 0).post_action, rdm::PostQueueAction::Sleep);
    ExpectIdle(scheduler.Evaluate(0, 0));
    ExpectIdle(scheduler.Evaluate(1, 0));
    ExpectIdle(scheduler.Evaluate(0, 0));

    clock.Advance(9h);
    EXPECT_TRUE(scheduler.Evaluate(0, 0).stop_queue);
    clock.Advance(15h);
    const auto next_opening = scheduler.Evaluate(1, 0);
    EXPECT_TRUE(next_opening.start_queue);
    EXPECT_EQ(next_opening.post_action, rdm::PostQueueAction::None);
    EXPECT_EQ(scheduler.Evaluate(0, 0).post_action, rdm::PostQueueAction::Sleep);
    ExpectIdle(scheduler.Evaluate(0, 0));
}

TEST(SchedulerTest, IdleNextWindowDoesNotRepeatPreviousPostAction) {
    rdm::testing::FakeClock clock;
    clock.SetWall(kMonday + 8h);
    rdm::QueueScheduler scheduler(clock);
    rdm::SchedulerSettings settings;
    settings.enabled = true;
    settings.start_minute = 8 * 60;
    settings.stop_minute = 17 * 60;
    settings.post_action = rdm::PostQueueAction::Sleep;
    scheduler.Configure(settings);

    EXPECT_TRUE(scheduler.Evaluate(1, 0).start_queue);
    ASSERT_EQ(scheduler.Evaluate(0, 0).post_action, rdm::PostQueueAction::Sleep);
    clock.Advance(9h);
    EXPECT_TRUE(scheduler.Evaluate(0, 0).stop_queue);

    clock.Advance(15h);
    const auto next_opening = scheduler.Evaluate(0, 0);
    EXPECT_TRUE(next_opening.start_queue);
    EXPECT_EQ(next_opening.post_action, rdm::PostQueueAction::None);
    ExpectIdle(scheduler.Evaluate(0, 0));
}

} // namespace
