#include "ui/windows/remove_dialog.hpp"

#include "include/core/SkFontMetrics.h"

#include "ui/layout/widget_state.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <array>

namespace rdm {

bool RemoveDialog::Open(HWND owner, bool dark_title_bar, RemoveRequestInfo info,
                        ConfirmCallback on_confirm) {
    if (info.ids.empty()) {
        return false;
    }
    info_ = std::move(info);
    on_confirm_ = std::move(on_confirm);
    delete_files_ = false;
    keyboard_focus_ = false;
    focus_ = RemoveControl::Remove;
    pressed_.reset();
    const int dialog_h = ComputeHeight(440.0F);
    Layout(440.0F, static_cast<float>(dialog_h));

    if (IsOpen()) {
        host_.SetClearColor(palette_.bg_surface);
        host_.Window().SetDarkTitleBar(dark_title_bar);
        host_.Window().ResizeClient(440, dialog_h);
        host_.Window().ShowAndRestore();
        host_.RequestRedraw();
        return true;
    }

    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
    cb.on_mouse_leave = [this]() {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this]() {
        pressed_.reset();
        host_.RequestRedraw();
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        mouse_x_ = x;
        mouse_y_ = y;
        if (down) {
            MouseDown(x, y);
        } else {
            MouseUp(x, y);
        }
        host_.RequestRedraw();
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool shift, bool) {
        if (down) {
            Key(vk, shift);
            host_.RequestRedraw();
        }
    };

    HostRenderCallbacks rcb;
    rcb.on_render = [this](SkCanvas* canvas, float w, float h) { RenderOffscreen(canvas, w, h); };

    Win32WindowOptions opts;
    opts.is_main_window = false;
    opts.resizable = false;
    opts.minimize_box = false;
    opts.maximize_box = false;
    opts.dark_title_bar = dark_title_bar;
    opts.owner = owner;

    return host_.Create(L"Confirm Remove", 440, dialog_h, std::move(cb), std::move(rcb), opts);
}

void RemoveDialog::Close() noexcept { host_.Destroy(); }

void RemoveDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

int RemoveDialog::ComputeHeight(float width) const {
    const float text_w = std::max(40.0F, width - 68.0F);
    SkFontMetrics metrics{};
    fonts_.ui.getMetrics(&metrics);
    const float line_h = std::ceil(metrics.fDescent - metrics.fAscent + metrics.fLeading) + 2.0F;
    float content_bottom =
        18.0F +
        (static_cast<float>(WrapText(BuildRemoveHeadline(info_), fonts_.ui, text_w).size()) *
         line_h);
    const std::string detail = BuildRemoveDetail(info_);
    if (!detail.empty()) {
        content_bottom +=
            6.0F + (static_cast<float>(WrapText(detail, fonts_.ui, text_w).size()) * line_h);
    }
    const float total = std::ceil(content_bottom + 14.0F + 24.0F + 18.0F + DialogMetrics::kFooterH);
    return static_cast<int>(std::clamp(total, 136.0F, 360.0F));
}

void RemoveDialog::Layout(float width, float height) {
    const float text_w = std::max(40.0F, width - 68.0F);
    SkFontMetrics metrics{};
    fonts_.ui.getMetrics(&metrics);
    const float line_h = std::ceil(metrics.fDescent - metrics.fAscent + metrics.fLeading) + 2.0F;
    const float max_y = height - DialogMetrics::kFooterH - 34.0F;
    float content_bottom = 18.0F + (static_cast<float>(WrapText(BuildRemoveHeadline(info_), fonts_.ui, text_w).size()) * line_h);
    const std::string detail = BuildRemoveDetail(info_);
    if (!detail.empty()) {
        content_bottom += 6.0F + (static_cast<float>(WrapText(detail, fonts_.ui, text_w).size()) * line_h);
    }
    const float check_y = std::clamp(std::ceil(content_bottom + 14.0F), 56.0F, max_y);
    check_rect_ = SkRect::MakeXYWH(52.0F, check_y, std::max(120.0F, width - 68.0F), 24.0F);
    const auto [primary, cancel] = ComputeDialogFooterButtons(width, height, 88.0F, 84.0F);
    remove_btn_ = ToSkRect(primary);
    cancel_btn_ = ToSkRect(cancel);
}

SkRect RemoveDialog::ControlRect(RemoveControl control) const noexcept {
    switch (control) {
    case RemoveControl::DeleteFiles: return check_rect_;
    case RemoveControl::Remove: return remove_btn_;
    case RemoveControl::Cancel: return cancel_btn_;
    }
    return SkRect::MakeEmpty();
}

std::optional<RemoveControl> RemoveDialog::HitTest(float x, float y) const noexcept {
    constexpr std::array<RemoveControl, 3> kOrder{
        RemoveControl::DeleteFiles,
        RemoveControl::Remove,
        RemoveControl::Cancel,
    };
    for (const auto c : kOrder) {
        if (ControlRect(c).contains(x, y)) {
            return c;
        }
    }
    return std::nullopt;
}

void RemoveDialog::Confirm() {
    auto cb = std::move(on_confirm_);
    auto ids = std::move(info_.ids);
    const bool del = delete_files_;
    Close();
    if (cb) {
        cb(std::move(ids), del);
    }
}

void RemoveDialog::Activate(RemoveControl control) {
    switch (control) {
    case RemoveControl::DeleteFiles: delete_files_ = !delete_files_; break;
    case RemoveControl::Remove: Confirm(); break;
    case RemoveControl::Cancel: Close(); break;
    }
}

void RemoveDialog::MouseDown(float x, float y) {
    pressed_.reset();
    if (const auto hit = HitTest(x, y)) {
        keyboard_focus_ = false;
        focus_ = *hit;
        pressed_ = *hit;
    }
}

void RemoveDialog::MouseUp(float x, float y) {
    const auto released = pressed_;
    pressed_.reset();
    if (released.has_value() && ControlRect(*released).contains(x, y)) {
        Activate(*released);
    }
}

void RemoveDialog::Key(std::uint32_t key, bool shift) {
    if (key == VK_ESCAPE) {
        Close();
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        focus_ = shift ? PrevRemoveControl(focus_) : NextRemoveControl(focus_);
        return;
    }
    if (key == VK_LEFT || key == VK_RIGHT) {
        keyboard_focus_ = true;
        focus_ = (key == VK_RIGHT) ? NextRemoveControl(focus_) : PrevRemoveControl(focus_);
        return;
    }
    if (key == VK_SPACE) {
        Activate(focus_);
        return;
    }
    if (key == VK_RETURN) {
        if (focus_ == RemoveControl::Cancel) {
            Close();
        } else {
            Confirm();
        }
    }
}

void RemoveDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    DrawIcon(canvas, IconId::AlertTriangle, SkRect::MakeXYWH(16.0F, 20.0F, 24.0F, 24.0F),
             palette_.status_warning, 1.8F);
    const float text_w = std::max(40.0F, width - 68.0F);
    const float detail_limit = std::max(24.0F, check_rect_.top() - 26.0F);
    const float headline_h = DrawWrappedTextBox(
        canvas, BuildRemoveHeadline(info_), fonts_.ui, palette_.text_primary,
        SkRect::MakeXYWH(52.0F, 18.0F, text_w, detail_limit), TextAlign::Left, VerticalAlign::Top);

    const std::string detail = BuildRemoveDetail(info_);
    if (!detail.empty()) {
        const float detail_top = 18.0F + headline_h + 6.0F;
        const float detail_h = std::max(0.0F, check_rect_.top() - 8.0F - detail_top);
        const ColorRgba col =
            info_.active_count > 0U ? palette_.status_warning : palette_.text_secondary;
        (void)DrawWrappedTextBox(canvas, detail, fonts_.ui, col,
                                 SkRect::MakeXYWH(52.0F, detail_top, text_w, detail_h),
                                 TextAlign::Left, VerticalAlign::Top);
    }

    DrawCheckbox(canvas, check_rect_, delete_files_, "Also delete file(s) from disk", fonts_.ui,
                 palette_);
    if (keyboard_focus_ && focus_ == RemoveControl::DeleteFiles) {
        DrawFocusRing(canvas, check_rect_, palette_, 1.0F, 2.0F);
    }

    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    const auto draw_btn = [&](RemoveControl id, SkRect rect, std::string_view label,
                              bool destructive) {
        const bool hover = rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_.has_value() && *pressed_ == id && hover;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !down, down, true,
                          false, destructive);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_, 2.5F, 2.0F);
        }
    };
    draw_btn(RemoveControl::Remove, remove_btn_, "Remove", true);
    draw_btn(RemoveControl::Cancel, cancel_btn_, "Cancel", false);
}

} // namespace rdm
