#pragma once

#include <cstddef>

#include "base/clock.hpp"
#include "engine/settings.hpp"

namespace rdm {

struct SchedulerDecision {
    bool start_queue{false};
    bool stop_queue{false};
    PostQueueAction post_action{PostQueueAction::None};
};

class QueueScheduler {
public:
    explicit QueueScheduler(const Clock& clock = DefaultClock()) noexcept : clock_(&clock) {}

    void Configure(SchedulerSettings settings) noexcept;
    [[nodiscard]] SchedulerDecision Evaluate(std::size_t active_count, std::size_t queued_count);

private:
    [[nodiscard]] bool IsInsideWindow(Clock::SystemPoint wall) const noexcept;

    const Clock* clock_;
    SchedulerSettings settings_;
    bool was_in_window_{false};
    bool had_work_in_window_{false};
    bool post_action_fired_{false};
};

} // namespace rdm
