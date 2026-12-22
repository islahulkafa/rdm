#include "ui/windows/remove_dialog.hpp"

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
    focus_ = RemoveControl::Remove;
    pressed_.reset();
    Layout(440.0F, 208.0F);

    if (IsOpen()) {
        host_.SetClearColor(palette_.bg_surface);
        host_.Window().SetDarkTitleBar(dark_title_bar);
        host_.Window().ShowAndRestore();
        host_.RequestRedraw();
        return true;
    }

    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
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

    return host_.Create(L"Confirm Remove", 440, 208, std::move(cb), std::move(rcb), opts);
}

void RemoveDialog::Close() noexcept { host_.Destroy(); }

void RemoveDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void RemoveDialog::Layout(float width, float height) noexcept {
    check_rect_ = SkRect::MakeXYWH(52.0F, 112.0F, std::max(120.0F, width - 68.0F), 24.0F);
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
        focus_ = shift ? PrevRemoveControl(focus_) : NextRemoveControl(focus_);
        return;
    }
    if (key == VK_LEFT || key == VK_RIGHT) {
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
    DrawTextBox(canvas, BuildRemoveHeadline(info_), fonts_.ui, palette_.text_primary,
                SkRect::MakeXYWH(52.0F, 18.0F, width - 68.0F, 24.0F), TextAlign::Left, true);

    const std::string detail = BuildRemoveDetail(info_);
    if (!detail.empty()) {
        const ColorRgba col =
            info_.active_count > 0U ? palette_.status_warning : palette_.text_secondary;
        DrawTextBox(canvas, detail, fonts_.ui, col,
                    SkRect::MakeXYWH(52.0F, 48.0F, width - 68.0F, 40.0F), TextAlign::Left, true);
    }

    DrawCheckbox(canvas, check_rect_, delete_files_, "Also delete file(s) from disk", fonts_.ui,
                 palette_);

    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    const auto draw_btn = [&](RemoveControl id, SkRect rect, std::string_view label,
                              bool destructive) {
        const bool hover = rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_.has_value() && *pressed_ == id && hover;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !down, down, true,
                          false, destructive);
    };
    draw_btn(RemoveControl::Remove, remove_btn_, "Remove", true);
    draw_btn(RemoveControl::Cancel, cancel_btn_, "Cancel", false);
}

} // namespace rdm
