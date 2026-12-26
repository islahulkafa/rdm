#pragma once

#include "engine/queue.hpp"
#include "ui/layout/remove_summary.hpp"
#include "ui/layout/theme.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rdm {

class RemoveDialog {
public:
    using ConfirmCallback = std::function<void(std::vector<DownloadId> ids, bool delete_files)>;

    RemoveDialog(GpuContext& gpu, const UiFonts& fonts, const ThemePalette& palette) noexcept
        : host_(gpu), fonts_(fonts), palette_(palette) {}

    bool Open(HWND owner, bool dark_title_bar, RemoveRequestInfo info, ConfirmCallback on_confirm);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    [[nodiscard]] int ComputeHeight(float width) const;
    void Layout(float width, float height);
    void Confirm();
    void Activate(RemoveControl control);
    void MouseDown(float x, float y);
    void MouseUp(float x, float y);
    void Key(std::uint32_t key, bool shift);
    [[nodiscard]] SkRect ControlRect(RemoveControl control) const noexcept;
    [[nodiscard]] std::optional<RemoveControl> HitTest(float x, float y) const noexcept;

    SkiaWindowHost host_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    RemoveRequestInfo info_;
    ConfirmCallback on_confirm_;
    bool delete_files_{false};
    bool keyboard_focus_{false};
    RemoveControl focus_{RemoveControl::Remove};
    std::optional<RemoveControl> pressed_;
    SkRect check_rect_{SkRect::MakeEmpty()};
    SkRect remove_btn_{SkRect::MakeEmpty()};
    SkRect cancel_btn_{SkRect::MakeEmpty()};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
