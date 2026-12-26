#pragma once

#include "ui/layout/theme.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <filesystem>
#include <functional>
#include <optional>

namespace rdm {

struct AboutDialogInfo {
    bool portable{false};
    std::filesystem::path state_dir;
    std::function<void()> on_open_crashes;
};

class AboutDialog {
public:
    AboutDialog(GpuContext& gpu, const UiFonts& fonts, const ThemePalette& palette) noexcept
        : host_(gpu), fonts_(fonts), palette_(palette) {}

    bool Open(HWND owner, bool dark_title_bar, AboutDialogInfo info = {});
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    enum class Control { OpenFolder, OpenCrashes, CopyInfo, Close };

    void Layout(float width, float height) noexcept;
    void Activate(Control control);
    void MouseDown(float x, float y);
    void MouseUp(float x, float y);
    void Key(std::uint32_t key, bool shift);
    [[nodiscard]] SkRect ControlRect(Control control) const noexcept;
    [[nodiscard]] std::optional<Control> HitTest(float x, float y) const noexcept;

    SkiaWindowHost host_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    AboutDialogInfo info_;
    bool copied_{false};
    bool keyboard_focus_{false};
    Control focus_{Control::Close};
    std::optional<Control> pressed_;
    SkRect folder_btn_{SkRect::MakeEmpty()};
    SkRect crashes_btn_{SkRect::MakeEmpty()};
    SkRect copy_btn_{SkRect::MakeEmpty()};
    SkRect close_btn_{SkRect::MakeEmpty()};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
