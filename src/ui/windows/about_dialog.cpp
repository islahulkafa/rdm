#include "ui/windows/about_dialog.hpp"

#include "base/utf.hpp"
#include "base/version.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/platform/windows_integration.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <array>
#include <format>
#include <string>

namespace rdm {

bool AboutDialog::Open(HWND owner, bool dark_title_bar, AboutDialogInfo info) {
    info_ = std::move(info);
    copied_ = false;
    keyboard_focus_ = false;
    focus_ = Control::Close;
    pressed_.reset();
    Layout(480.0F, 396.0F);

    if (IsOpen()) {
        host_.SetClearColor(palette_.bg_surface);
        host_.Window().SetDarkTitleBar(dark_title_bar);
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

    return host_.Create(L"About Rapid Download Manager", 480, 396, std::move(cb), std::move(rcb),
                        opts);
}

void AboutDialog::Close() noexcept { host_.Destroy(); }

void AboutDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void AboutDialog::Layout(float width, float height) noexcept {
    const float btn_y = (height - DialogMetrics::kFooterH) +
                        ((DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F);
    folder_btn_ = SkRect::MakeXYWH(16.0F, btn_y, 100.0F, DialogMetrics::kButtonH);
    crashes_btn_ = SkRect::MakeXYWH(124.0F, btn_y, 104.0F, DialogMetrics::kButtonH);
    copy_btn_ = SkRect::MakeXYWH(236.0F, btn_y, 100.0F, DialogMetrics::kButtonH);
    close_btn_ =
        SkRect::MakeXYWH(width - 16.0F - 76.0F, btn_y, 76.0F, DialogMetrics::kButtonH);
}

SkRect AboutDialog::ControlRect(Control control) const noexcept {
    switch (control) {
    case Control::OpenFolder: return !info_.state_dir.empty() ? folder_btn_ : SkRect::MakeEmpty();
    case Control::OpenCrashes: return info_.on_open_crashes ? crashes_btn_ : SkRect::MakeEmpty();
    case Control::CopyInfo: return copy_btn_;
    case Control::Close: return close_btn_;
    }
    return SkRect::MakeEmpty();
}

std::optional<AboutDialog::Control> AboutDialog::HitTest(float x, float y) const noexcept {
    for (const auto c : {Control::OpenFolder, Control::OpenCrashes, Control::CopyInfo, Control::Close}) {
        if (ControlRect(c).contains(x, y)) {
            return c;
        }
    }
    return std::nullopt;
}

void AboutDialog::Activate(Control control) {
    switch (control) {
    case Control::OpenFolder:
        if (!info_.state_dir.empty()) {
            (void)ShellOpenFile(info_.state_dir);
        }
        break;
    case Control::OpenCrashes:
        if (info_.on_open_crashes) {
            info_.on_open_crashes();
        }
        break;
    case Control::CopyInfo: {
        const std::string dir_utf8 = WideToUtf8(info_.state_dir.wstring()).value_or("");
        const std::string sys = std::format(
            "Rapid Download Manager {}\r\nMode: {}\r\nData: {}\r\n", CoreVersion(),
            info_.portable ? "Portable" : "Installed", dir_utf8);
        Win32Window::SetClipboardText(host_.Window().Hwnd(), sys);
        copied_ = true;
        break;
    }
    case Control::Close: Close(); break;
    }
}

void AboutDialog::MouseDown(float x, float y) {
    pressed_.reset();
    if (const auto hit = HitTest(x, y)) {
        keyboard_focus_ = false;
        focus_ = *hit;
        pressed_ = *hit;
    }
}

void AboutDialog::MouseUp(float x, float y) {
    const auto released = pressed_;
    pressed_.reset();
    if (released.has_value() && ControlRect(*released).contains(x, y)) {
        Activate(*released);
    }
}

void AboutDialog::Key(std::uint32_t key, bool shift) {
    if (key == VK_ESCAPE) {
        Close();
        return;
    }
    if (key == VK_TAB || key == VK_LEFT || key == VK_RIGHT) {
        keyboard_focus_ = true;
        const bool back = shift || (key == VK_LEFT);
        constexpr std::array kOrder{
            Control::OpenFolder,
            Control::OpenCrashes,
            Control::CopyInfo,
            Control::Close,
        };
        std::size_t idx = 0;
        for (std::size_t i = 0; i < kOrder.size(); ++i) {
            if (kOrder.at(i) == focus_) {
                idx = i;
                break;
            }
        }
        for (std::size_t step = 0; step < kOrder.size(); ++step) {
            idx = back ? ((idx + kOrder.size() - 1U) % kOrder.size())
                       : ((idx + 1U) % kOrder.size());
            if (!ControlRect(kOrder.at(idx)).isEmpty()) {
                focus_ = kOrder.at(idx);
                return;
            }
        }
        return;
    }
    if (key == VK_SPACE || key == VK_RETURN) {
        Activate(focus_);
    }
}

void AboutDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    DrawRdmLogo(canvas, SkRect::MakeXYWH(16.0F, 16.0F, 36.0F, 36.0F), palette_);
    DrawTextBox(canvas, "Rapid Download Manager", fonts_.title, palette_.text_primary,
                SkRect::MakeXYWH(64.0F, 14.0F, width - 80.0F, 22.0F), TextAlign::Left, true);
    const std::string ver = std::format("Version {}, {} mode", CoreVersion(),
                                        info_.portable ? "Portable" : "Installed");
    DrawTextBox(canvas, ver, fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(64.0F, 38.0F, width - 80.0F, 18.0F), TextAlign::Left, true);

    (void)DrawWrappedTextBox(canvas,
                             "Windows HTTP/HTTPS segmented download manager built with C++23, "
                             "IOCP, Schannel TLS, and Skia D3D12.",
                             fonts_.caption, palette_.text_muted,
                             SkRect::MakeXYWH(16.0F, 68.0F, width - 32.0F, 34.0F),
                             TextAlign::Left, VerticalAlign::Top);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(16.0F, 108.5F, width - 16.0F, 108.5F, sep);

    DrawTextBox(canvas, "Keyboard shortcuts", fonts_.ui, palette_.text_primary,
                SkRect::MakeXYWH(16.0F, 120.0F, width - 32.0F, 20.0F), TextAlign::Left, true);

    struct Shortcut {
        const char* key;
        const char* desc;
    };
    static constexpr std::array<Shortcut, 8> kShortcuts{{
        {.key = "Ctrl+N", .desc = "Add new URL"},
        {.key = "Enter", .desc = "Open / progress"},
        {.key = "Ctrl+B", .desc = "Batch download"},
        {.key = "Alt+Enter", .desc = "Download properties"},
        {.key = "Ctrl+A", .desc = "Select all"},
        {.key = "Space", .desc = "Pause or resume"},
        {.key = "Ctrl+F", .desc = "Find / filter"},
        {.key = "Del", .desc = "Remove selected"},
    },};

    for (std::size_t i = 0; i < kShortcuts.size(); ++i) {
        const float col_x = (i % 2U == 0U) ? 16.0F : 252.0F;
        const std::size_t row = i / 2U;
        const float row_y = 148.0F + (static_cast<float>(row) * 32.0F);
        const auto& s = kShortcuts.at(i);
        (void)DrawKeycap(canvas, col_x, row_y, s.key, fonts_.mono, palette_);
        DrawTextBox(canvas, s.desc, fonts_.ui, palette_.text_secondary,
                    SkRect::MakeXYWH(col_x + 84.0F, row_y, 136.0F, 22.0F), TextAlign::Left, true);
    }

    canvas->drawLine(16.0F, 288.5F, width - 16.0F, 288.5F, sep);
    DrawTextBox(canvas, "Data folder", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, 300.0F, 76.0F, 20.0F), TextAlign::Left, false);
    const std::string dir_utf8 = info_.state_dir.empty()
                                     ? "(Default)"
                                     : WideToUtf8(info_.state_dir.wstring()).value_or("");
    (void)DrawWrappedTextBox(canvas, dir_utf8, fonts_.mono, palette_.text_muted,
                             SkRect::MakeXYWH(96.0F, 300.0F, width - 112.0F, 36.0F),
                             TextAlign::Left, VerticalAlign::Top);

    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    const auto draw_btn = [&](Control id, SkRect rect, std::string_view label, bool enabled,
                              bool primary) {
        const bool hover = enabled && rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_.has_value() && *pressed_ == id && hover;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !down, down, enabled,
                          primary);
        if (enabled && keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_, 2.5F, 2.0F);
        }
    };
    draw_btn(Control::OpenFolder, folder_btn_, "Open Data", !info_.state_dir.empty(), false);
    draw_btn(Control::OpenCrashes, crashes_btn_, "Crash Logs",
             static_cast<bool>(info_.on_open_crashes), false);
    draw_btn(Control::CopyInfo, copy_btn_, copied_ ? "Copied" : "Copy Info", true, false);
    draw_btn(Control::Close, close_btn_, "Close", true, true);
}

} // namespace rdm
