#pragma once

#include "ui/layout/theme.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

namespace rdm {

class AboutDialog {
public:
    AboutDialog(GpuContext& gpu, const UiFonts& fonts, const ThemePalette& palette) noexcept
        : host_(gpu), fonts_(fonts), palette_(palette) {}

    bool Open(HWND owner, bool dark_title_bar);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Layout(float width, float height) noexcept;

    SkiaWindowHost host_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkRect close_btn_{SkRect::MakeEmpty()};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
