#pragma once

#include "engine/settings.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace rdm {

enum class SchedField : std::uint8_t {
    None = 0,
    Enable,
    Start,
    Stop,
    Sun,
    Mon,
    Tue,
    Wed,
    Thu,
    Fri,
    Sat,
    Days,
    Action,
    Command,
    Browse,
    StartQueue,
    StopQueue,
    Save,
    Cancel,
    Apply,
};

struct SchedulerForm {
    SchedulerSettings saved;
    bool enabled{false};
    std::uint8_t days_mask{0x7F};
    TextInputState start;
    TextInputState stop;
    TextInputState command;
    std::size_t action_index{0};

    explicit SchedulerForm(const AppSettings& settings) : saved(settings.scheduler) {
        enabled = saved.enabled;
        days_mask = saved.days_mask;
        start = TextInputState(FormatMinute(saved.start_minute), "HH:MM");
        stop = TextInputState(FormatMinute(saved.stop_minute), "HH:MM");
        command = TextInputState(saved.post_command, "Optional executable or command with {file}");
        action_index = static_cast<std::size_t>(saved.post_action);
        if (action_index > static_cast<std::size_t>(PostQueueAction::RunCommand)) {
            action_index = 0;
        }
        for (auto* inp : {&start, &stop, &command}) {
            inp->cursor = 0;
            inp->anchor = 0;
            inp->Blur();
        }
    }

    [[nodiscard]] static std::string FormatMinute(std::uint16_t minute) {
        const std::uint16_t clamped = static_cast<std::uint16_t>(minute % 1440U);
        return std::format("{:02}:{:02}", clamped / 60U, clamped % 60U);
    }

    [[nodiscard]] static std::optional<std::uint16_t> ParseHhMm(std::string_view sv) noexcept {
        const auto colon = sv.find(':');
        if (colon == std::string_view::npos) {
            return std::nullopt;
        }
        int hh = -1;
        int mm = -1;
        const auto* a = sv.data();
        if (std::from_chars(a, a + colon, hh).ptr != a + colon) {
            return std::nullopt;
        }
        if (std::from_chars(a + colon + 1U, a + sv.size(), mm).ptr != a + sv.size()) {
            return std::nullopt;
        }
        if (hh < 0 || hh > 23 || mm < 0 || mm > 59) {
            return std::nullopt;
        }
        return static_cast<std::uint16_t>(hh * 60 + mm);
    }

    [[nodiscard]] bool IsRunCommand() const noexcept {
        return action_index == static_cast<std::size_t>(PostQueueAction::RunCommand);
    }

    void ToggleDay(std::size_t index) noexcept {
        if (index < 7U) {
            days_mask ^= static_cast<std::uint8_t>(1U << index);
        }
    }

    [[nodiscard]] std::string WindowSummary() const {
        if (!enabled) {
            return {};
        }
        const auto st = ParseHhMm(start.text);
        const auto sp = ParseHhMm(stop.text);
        if (!st || !sp) {
            return {};
        }
        if (*st == *sp) {
            return "All day";
        }
        if (*st > *sp) {
            return std::format("Overnight: {} to {}", FormatMinute(*st), FormatMinute(*sp));
        }
        return std::format("Daily: {} to {}", FormatMinute(*st), FormatMinute(*sp));
    }

    [[nodiscard]] SchedField Invalid() const noexcept {
        if (!enabled) {
            return SchedField::None;
        }
        if (!ParseHhMm(start.text).has_value()) {
            return SchedField::Start;
        }
        if (!ParseHhMm(stop.text).has_value()) {
            return SchedField::Stop;
        }
        if (days_mask == 0U) {
            return SchedField::Days;
        }
        if (IsRunCommand() && command.text.empty()) {
            return SchedField::Command;
        }
        return SchedField::None;
    }

    [[nodiscard]] bool Changed() const noexcept {
        if (enabled != saved.enabled) {
            return true;
        }
        if (!enabled) {
            return false;
        }
        if (days_mask != saved.days_mask ||
            action_index != static_cast<std::size_t>(saved.post_action)) {
            return true;
        }
        if (start.text != FormatMinute(saved.start_minute) ||
            stop.text != FormatMinute(saved.stop_minute)) {
            return true;
        }
        return IsRunCommand() && command.text != saved.post_command;
    }

    [[nodiscard]] std::optional<AppSettings> Build(AppSettings base) const {
        if (Invalid() != SchedField::None) {
            return std::nullopt;
        }
        base.scheduler.enabled = enabled;
        if (enabled) {
            base.scheduler.start_minute = *ParseHhMm(start.text);
            base.scheduler.stop_minute = *ParseHhMm(stop.text);
            base.scheduler.days_mask = days_mask;
            base.scheduler.post_action = static_cast<PostQueueAction>(
                std::min(action_index, static_cast<std::size_t>(PostQueueAction::RunCommand)));
            if (IsRunCommand()) {
                base.scheduler.post_command = command.text;
            }
        }
        return base;
    }
};

} // namespace rdm
