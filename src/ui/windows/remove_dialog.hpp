#pragma once

#include "engine/queue.hpp"
#include "ui/layout/theme.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <functional>
#include <string>
#include <vector>

namespace rdm {

class RemoveDialog {
public:
    using ConfirmCallback = std::function<void(std::vector<DownloadId> ids, bool delete_files)>;

    RemoveDialog(GpuContext& gpu, const UiFonts& fonts, const ThemePalette& palette) noexcept
        : host_(gpu), fonts_(fonts), palette_(palette) {}

    bool Open(HWND owner, bool dark_title_bar, std::vector<DownloadId> ids,
              std::string summary_label, ConfirmCallback on_confirm);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Layout(float width, float height) noexcept;

    SkiaWindowHost host_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    std::vector<DownloadId> ids_;
    std::string summary_label_;
    ConfirmCallback on_confirm_;
    bool delete_files_{false};
    SkRect check_rect_{SkRect::MakeEmpty()};
    SkRect remove_btn_{SkRect::MakeEmpty()};
    SkRect cancel_btn_{SkRect::MakeEmpty()};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
