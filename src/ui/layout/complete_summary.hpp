#pragma once

#include "base/utf.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"

#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace rdm {

struct FileBadgeVisual {
    ColorRgba badge_color{};
    std::string badge_text{"FILE"};
    std::string type_label{"Download File"};
};

[[nodiscard]] inline std::string LowerExtFromNameOrUrl(std::string_view filename,
                                                         std::string_view url) {
    std::string_view src = filename;
    if (src.empty() && !url.empty()) {
        std::string_view path = url;
        if (const std::size_t q = path.find_first_of("?#"); q != std::string_view::npos) {
            path = path.substr(0, q);
        }
        if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos) {
            src = path.substr(slash + 1U);
        }
    }
    const std::size_t dot = src.rfind('.');
    if (dot == std::string_view::npos || dot + 1U >= src.size()) {
        return {};
    }
    std::string ext(src.substr(dot + 1U));
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

[[nodiscard]] inline FileBadgeVisual ResolveFileBadge(std::string_view filename,
                                                      std::string_view url,
                                                      const ThemePalette& palette) {
    const std::string ext = LowerExtFromNameOrUrl(filename, url);
    std::string up = ext;
    for (char& ch : up) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    if (up.size() > 4U) {
        up.resize(4U);
    }
    if (ext == "zip" || ext == "rar" || ext == "7z" || ext == "tar" || ext == "gz" ||
        ext == "bz2" || ext == "xz" || ext == "zst" || ext == "iso") {
        return {palette.icon_orange, up, up + " Archive"};
    }
    if (ext == "mp3" || ext == "flac" || ext == "wav" || ext == "aac" || ext == "ogg" ||
        ext == "m4a" || ext == "opus") {
        return {palette.icon_blue, up, "Audio File"};
    }
    if (ext == "mp4" || ext == "mkv" || ext == "flv" || ext == "avi" || ext == "mov" ||
        ext == "webm" || ext == "wmv") {
        return {palette.icon_teal, up, "Video File"};
    }
    if (ext == "exe" || ext == "msi" || ext == "msix" || ext == "bat" || ext == "cmd" ||
        ext == "dll") {
        return {palette.icon_blue, up, "Application"};
    }
    if (ext == "pdf" || ext == "doc" || ext == "docx" || ext == "xls" || ext == "xlsx" ||
        ext == "ppt" || ext == "pptx" || ext == "txt" || ext == "md") {
        return {palette.icon_red, up, "Document"};
    }
    return {palette.accent_primary, up.empty() ? "FILE" : up, "Download File"};
}

[[nodiscard]] inline std::string FormatElapsedDuration(std::int64_t added_epoch_sec,
                                                       std::int64_t completed_epoch_sec) {
    if (added_epoch_sec <= 0 || completed_epoch_sec <= added_epoch_sec) {
        return {};
    }
    const std::int64_t sec = completed_epoch_sec - added_epoch_sec;
    if (sec < 60) {
        return std::to_string(sec) + "s";
    }
    if (sec < 3600) {
        const std::int64_t m = sec / 60;
        const std::int64_t s = sec % 60;
        return s > 0 ? (std::to_string(m) + "m " + std::to_string(s) + "s")
                     : (std::to_string(m) + "m");
    }
    const std::int64_t h = sec / 3600;
    const std::int64_t m = (sec % 3600) / 60;
    return m > 0 ? (std::to_string(h) + "h " + std::to_string(m) + "m")
                 : (std::to_string(h) + "h");
}

[[nodiscard]] inline std::string FormatCompleteSummary(
    std::string_view filename, std::string_view url, std::uint64_t total_size,
    std::int64_t added_epoch_sec, std::int64_t completed_epoch_sec, const ThemePalette& palette) {
    const auto badge = ResolveFileBadge(filename, url, palette);
    std::string text = badge.type_label + ", " + FormatBytes(total_size);
    if (const auto elapsed = FormatElapsedDuration(added_epoch_sec, completed_epoch_sec);
        !elapsed.empty()) {
        text += ", " + elapsed;
    }
    return text;
}

[[nodiscard]] inline std::string CompleteFolderUtf8(const std::filesystem::path& final_path) {
    if (final_path.empty()) {
        return {};
    }
    const auto dir = final_path.has_parent_path() ? final_path.parent_path() : final_path;
    return WideToUtf8(dir.wstring()).value_or("");
}

enum class CompleteControl {
    FolderInput,
    UrlInput,
    Open,
    OpenWith,
    OpenFolder,
    Close,
};

[[nodiscard]] constexpr bool IsCompleteControlEnabled(CompleteControl control,
                                                      bool has_path) noexcept {
    switch (control) {
    case CompleteControl::Open:
    case CompleteControl::OpenWith:
    case CompleteControl::OpenFolder: return has_path;
    case CompleteControl::FolderInput:
    case CompleteControl::UrlInput:
    case CompleteControl::Close: return true;
    }
    return false;
}

[[nodiscard]] constexpr CompleteControl StepCompleteControl(CompleteControl current, int delta,
                                                            bool has_path) noexcept {
    constexpr std::array<CompleteControl, 6> kOrder{
        CompleteControl::FolderInput, CompleteControl::UrlInput,   CompleteControl::Open,
        CompleteControl::OpenWith,    CompleteControl::OpenFolder, CompleteControl::Close,
    };
    std::size_t idx = 0;
    for (std::size_t i = 0; i < kOrder.size(); ++i) {
        if (kOrder.at(i) == current) {
            idx = i;
            break;
        }
    }
    for (std::size_t step = 0; step < kOrder.size(); ++step) {
        idx = delta > 0 ? (idx + 1U) % kOrder.size() : (idx + kOrder.size() - 1U) % kOrder.size();
        if (IsCompleteControlEnabled(kOrder.at(idx), has_path)) {
            return kOrder.at(idx);
        }
    }
    return CompleteControl::Close;
}

[[nodiscard]] constexpr CompleteControl NextCompleteControl(CompleteControl current,
                                                            bool has_path) noexcept {
    return StepCompleteControl(current, 1, has_path);
}

[[nodiscard]] constexpr CompleteControl PrevCompleteControl(CompleteControl current,
                                                            bool has_path) noexcept {
    return StepCompleteControl(current, -1, has_path);
}

} // namespace rdm
