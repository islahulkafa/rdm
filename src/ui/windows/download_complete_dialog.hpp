#pragma once

#include "ui/layout/complete_summary.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace rdm {

struct CompletedDownloadInfo {
    std::string filename;
    std::string url;
    std::filesystem::path final_path;
    std::uint64_t total_size{0};
    std::int64_t added_at_epoch_sec{0};
    std::int64_t completed_at_epoch_sec{0};
};

class DownloadCompleteDialog {
public:
    DownloadCompleteDialog(GpuContext& gpu, const UiFonts& fonts,
                           const ThemePalette& palette) noexcept
        : host_(gpu), fonts_(fonts), palette_(palette) {}

    bool Open(HWND owner, bool dark_title_bar, CompletedDownloadInfo info);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void LoadInfo(CompletedDownloadInfo info);
    void Layout(float width, float height) noexcept;
    void Focus(CompleteControl control, bool select_all = false);
    void Activate(CompleteControl control);
    void MouseDown(float x, float y, bool shift);
    void MouseUp(float x, float y);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    [[nodiscard]] SkRect ControlRect(CompleteControl control) const noexcept;
    [[nodiscard]] TextInputState* InputFor(CompleteControl control) noexcept;
    [[nodiscard]] std::optional<CompleteControl> HitTest(float x, float y) const noexcept;

    SkiaWindowHost host_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    CompletedDownloadInfo info_;
    TextInputState folder_input_;
    TextInputState url_input_;
    std::string error_text_;

    CompleteControl focus_{CompleteControl::Open};
    std::optional<CompleteControl> pressed_;
    bool cursor_visible_{true};
    bool keyboard_focus_{false};

    SkRect folder_rect_{SkRect::MakeEmpty()};
    SkRect url_rect_{SkRect::MakeEmpty()};
    SkRect open_btn_{SkRect::MakeEmpty()};
    SkRect open_with_btn_{SkRect::MakeEmpty()};
    SkRect folder_btn_{SkRect::MakeEmpty()};
    SkRect close_btn_{SkRect::MakeEmpty()};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
