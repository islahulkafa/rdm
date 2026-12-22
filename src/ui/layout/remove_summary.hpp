#pragma once

#include "engine/queue.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace rdm {

struct RemoveRequestInfo {
    std::vector<DownloadId> ids;
    std::vector<std::string> filenames;
    std::size_t active_count{0};
};

[[nodiscard]] inline std::string BuildRemoveHeadline(const RemoveRequestInfo& info) {
    if (info.ids.size() == 1U) {
        if (!info.filenames.empty() && !info.filenames.front().empty()) {
            return "Remove \"" + info.filenames.front() + "\" from the list?";
        }
        return "Remove selected download from the list?";
    }
    return "Remove " + std::to_string(info.ids.size()) + " downloads from the list?";
}

[[nodiscard]] inline std::string BuildRemoveDetail(const RemoveRequestInfo& info) {
    std::string detail;
    if (info.active_count == 1U) {
        detail = info.ids.size() == 1U ? "This active download will be stopped."
                                       : "1 active download will be stopped.";
    } else if (info.active_count > 1U) {
        detail = std::to_string(info.active_count) + " active downloads will be stopped.";
    }
    if (info.ids.size() > 1U && !info.filenames.empty()) {
        if (!detail.empty()) {
            detail += " ";
        }
        detail += "Files: ";
        const std::size_t shown = std::min<std::size_t>(2U, info.filenames.size());
        for (std::size_t i = 0; i < shown; ++i) {
            if (i > 0U) {
                detail += ", ";
            }
            detail += info.filenames.at(i);
        }
        if (info.filenames.size() > shown) {
            detail += ", and " + std::to_string(info.filenames.size() - shown) + " more.";
        }
    }
    return detail;
}

enum class RemoveControl {
    DeleteFiles,
    Remove,
    Cancel,
};

[[nodiscard]] constexpr RemoveControl StepRemoveControl(RemoveControl current, int delta) noexcept {
    constexpr std::array<RemoveControl, 3> kOrder{
        RemoveControl::DeleteFiles,
        RemoveControl::Remove,
        RemoveControl::Cancel,
    };
    std::size_t idx = 0;
    for (std::size_t i = 0; i < kOrder.size(); ++i) {
        if (kOrder.at(i) == current) {
            idx = i;
            break;
        }
    }
    idx = delta > 0 ? ((idx + 1U) % kOrder.size())
                    : ((idx + kOrder.size() - 1U) % kOrder.size());
    return kOrder.at(idx);
}

[[nodiscard]] constexpr RemoveControl NextRemoveControl(RemoveControl current) noexcept {
    return StepRemoveControl(current, 1);
}

[[nodiscard]] constexpr RemoveControl PrevRemoveControl(RemoveControl current) noexcept {
    return StepRemoveControl(current, -1);
}

} // namespace rdm
