#pragma once

#include "engine/snapshot.hpp"
#include "ui/layout/yoga_node.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace rdm {

[[nodiscard]] inline std::optional<double> ProgressFraction(const DownloadItemSnapshot& item) noexcept {
    const auto total = item.total_size.value_or(0);
    if (total == 0) {
        return std::nullopt;
    }
    return std::min(1.0, static_cast<double>(item.downloaded_bytes) / static_cast<double>(total));
}

[[nodiscard]] inline std::string ProgressTitle(const DownloadItemSnapshot& item) {
    const std::string name = item.filename.empty() ? "Download Progress" : item.filename;
    if (const auto fraction = ProgressFraction(item)) {
        return std::format("{:.1f}% - {}", *fraction * 100.0, name);
    }
    return name;
}

[[nodiscard]] inline bool ConfirmProgressCancel(const DownloadItemSnapshot& item) noexcept {
    return !item.resumable && item.downloaded_bytes != 0 && item.state != TaskState::Completed &&
           item.state != TaskState::Cancelled;
}

[[nodiscard]] inline std::string_view ProgressToggleLabel(TaskState state) noexcept {
    switch (state) {
    case TaskState::Failed:
        return "Retry";
    case TaskState::Paused:
        return "Resume";
    default:
        return "Pause";
    }
}

enum class ProgressControl { None, Details, OpenFolder, CopyUrl, Toggle, Cancel, Hide };

struct ProgressLayout {
    static constexpr int kWidth = 520;
    static constexpr int kCompact = 252;
    static constexpr int kExpanded = 436;
    bool expanded{false};
    bool confirming_cancel{false};

    [[nodiscard]] int Height() const noexcept { return expanded ? kExpanded : kCompact; }

    [[nodiscard]] static UiRect Bounds(ProgressControl control) noexcept {
        using enum ProgressControl;
        switch (control) {
        case Details:
            return {12, 216, 88, 28};
        case OpenFolder:
            return {112, 216, 28, 28};
        case CopyUrl:
            return {148, 216, 28, 28};
        case Toggle:
            return {252, 216, 80, 28};
        case Cancel:
            return {340, 216, 80, 28};
        case Hide:
            return {428, 216, 80, 28};
        case None:
            return {};
        }
        return {};
    }

    [[nodiscard]] bool Enabled(ProgressControl control, const DownloadItemSnapshot& item) const noexcept {
        using enum ProgressControl;
        const bool live = item.state != TaskState::Completed && item.state != TaskState::Cancelled;
        switch (control) {
        case Details:
        case Hide:
            return true;
        case OpenFolder:
            return !confirming_cancel && (!item.final_path.empty() || !item.save_dir.empty());
        case CopyUrl:
            return !confirming_cancel && !item.url.empty();
        case Cancel:
            return live;
        case Toggle:
            return live && (confirming_cancel || item.state != TaskState::Verifying);
        case None:
            return false;
        }
        return false;
    }

    [[nodiscard]] ProgressControl HitTest(float x, float y) const noexcept {
        for (const auto control : kOrder) {
            if (y < Height() && Bounds(control).Contains(x, y)) {
                return control;
            }
        }
        return ProgressControl::None;
    }

    [[nodiscard]] ProgressControl Next(ProgressControl current, const DownloadItemSnapshot& item,
                                       bool reverse) const noexcept {
        auto pos = std::ranges::find(kOrder, current);
        do {
            if (reverse) {
                pos = std::prev(pos == kOrder.begin() ? kOrder.end() : pos);
            } else if (pos == kOrder.end() || ++pos == kOrder.end()) {
                pos = kOrder.begin();
            }
        } while (!Enabled(*pos, item));
        return *pos;
    }

private:
    static constexpr std::array kOrder{ProgressControl::Details, ProgressControl::OpenFolder,
                                       ProgressControl::CopyUrl, ProgressControl::Toggle,
                                       ProgressControl::Cancel, ProgressControl::Hide};
};

} // namespace rdm
