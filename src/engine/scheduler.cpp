#include "engine/scheduler.hpp"

#include <chrono>

namespace rdm {

void QueueScheduler::Configure(SchedulerSettings settings) noexcept {
    settings_ = std::move(settings);
    was_in_window_ = false;
    had_work_in_window_ = false;
    post_action_fired_ = false;
}

bool QueueScheduler::IsInsideWindow(Clock::SystemPoint wall) const noexcept {
    if (!settings_.enabled) {
        return false;
    }
    const auto days = std::chrono::floor<std::chrono::days>(wall);
    const std::chrono::weekday wd(days);
    const std::uint8_t bit = static_cast<std::uint8_t>(1U << wd.c_encoding());
    if ((settings_.days_mask & bit) == 0U) {
        return false;
    }

    const auto tod = std::chrono::floor<std::chrono::minutes>(wall - days).count();
    const std::uint16_t start = settings_.start_minute;
    const std::uint16_t stop = settings_.stop_minute;
    if (start == stop) {
        return true;
    }
    if (start < stop) {
        return tod >= start && tod < stop;
    }
    return tod >= start || tod < stop;
}

SchedulerDecision QueueScheduler::Evaluate(std::size_t active_count, std::size_t queued_count) {
    SchedulerDecision decision;
    if (!settings_.enabled) {
        return decision;
    }
    const bool in_window = IsInsideWindow(clock_->WallNow());
    if (in_window && !was_in_window_) {
        decision.start_queue = true;
        had_work_in_window_ = false;
        post_action_fired_ = false;
    }
    if (!in_window && was_in_window_) {
        decision.stop_queue = true;
    }
    if (in_window && (active_count > 0 || queued_count > 0)) {
        had_work_in_window_ = true;
    }
    if (in_window && had_work_in_window_ && active_count == 0 && queued_count == 0 &&
        !post_action_fired_ && settings_.post_action != PostQueueAction::None) {
        decision.post_action = settings_.post_action;
        post_action_fired_ = true;
    }
    was_in_window_ = in_window;
    return decision;
}

} // namespace rdm
