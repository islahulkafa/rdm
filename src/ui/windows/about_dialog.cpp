#include "ui/windows/about_dialog.hpp"

#include "base/version.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/widgets.hpp"

#include <array>
#include <string>
#include <windows.h>

namespace rdm {

bool AboutDialog::Open(HWND owner, bool dark_title_bar) {
    if (IsOpen()) {
        host_.Window().ShowAndRestore();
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
        if (btn == MouseButton::Left && !down && close_btn_.contains(x, y)) {
            Close();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (down && (vk == VK_ESCAPE || vk == VK_RETURN)) {
            Close();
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

    return host_.Create(L"About Rapid Download Manager", 460, 340, std::move(cb), std::move(rcb),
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
    const auto [primary, cancel] = ComputeDialogFooterButtons(width, height, 92.0F, 92.0F);
    (void)cancel;
    close_btn_ = ToSkRect(primary);
}

void AboutDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    DrawRdmLogo(canvas, SkRect::MakeXYWH(20.0F, 18.0F, 48.0F, 48.0F), palette_);
    DrawTextBox(canvas, "Rapid Download Manager", fonts_.title, palette_.text_primary,
                SkRect::MakeXYWH(80.0F, 20.0F, width - 96.0F, 24.0F), TextAlign::Left, true);
    const std::string ver = std::string("Version ") + std::string(CoreVersion());
    DrawTextBox(canvas, ver, fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(80.0F, 46.0F, width - 96.0F, 18.0F), TextAlign::Left, true);

    DrawTextBox(canvas,
                "High-performance Windows HTTP/HTTPS segmented download manager built with C++23, "
                "IOCP, Schannel TLS, and Skia D3D12.",
                fonts_.caption, palette_.text_muted,
                SkRect::MakeXYWH(20.0F, 80.0F, width - 40.0F, 34.0F), TextAlign::Left, true);

    const SkRect kb_box = SkRect::MakeXYWH(20.0F, 122.0F, width - 40.0F, 152.0F);
    DrawGroupBox(canvas, kb_box, "Keyboard Shortcuts", fonts_.ui_bold, palette_);

    struct Shortcut {
        const char* key;
        const char* desc;
    };
    static constexpr std::array<Shortcut, 4> kShortcuts{{
        {"Ctrl+N", "Add new URL download"},
        {"Ctrl+F", "Focus search filter"},
        {"Space", "Pause or resume selected download"},
        {"Delete", "Remove selected download(s)"},
    }};

    float y = kb_box.top() + 24.0F;
    for (const auto& s : kShortcuts) {
        const float kw = DrawKeycap(canvas, kb_box.left() + 14.0F, y, s.key, fonts_.mono, palette_);
        DrawTextBox(canvas, s.desc, fonts_.ui, palette_.text_secondary,
                    SkRect::MakeLTRB(kb_box.left() + 24.0F + kw, y, kb_box.right() - 12.0F,
                                     y + 20.0F),
                    TextAlign::Left, true);
        y += 28.0F;
    }

    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    DrawToolbarButton(canvas, close_btn_, "Close", fonts_.ui, palette_,
                      close_btn_.contains(mouse_x_, mouse_y_), false, true, true);
}

} // namespace rdm
