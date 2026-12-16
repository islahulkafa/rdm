#include "ui/windows/remove_dialog.hpp"

#include "ui/layout/widget_state.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

namespace rdm {

bool RemoveDialog::Open(HWND owner, bool dark_title_bar, std::vector<DownloadId> ids,
                        std::string summary_label, ConfirmCallback on_confirm) {
    ids_ = std::move(ids);
    summary_label_ = std::move(summary_label);
    on_confirm_ = std::move(on_confirm);
    delete_files_ = false;
    if (ids_.empty()) {
        return false;
    }

    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool) {
        if (btn != MouseButton::Left || down) {
            return;
        }
        if (check_rect_.contains(x, y)) {
            delete_files_ = !delete_files_;
            host_.RequestRedraw();
        } else if (remove_btn_.contains(x, y)) {
            auto c = std::move(on_confirm_);
            auto ids = std::move(ids_);
            const bool del = delete_files_;
            Close();
            if (c) {
                c(std::move(ids), del);
            }
        } else if (cancel_btn_.contains(x, y)) {
            Close();
        }
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool, bool, bool) {
        if (!down) {
            return;
        }
        if (vk == VK_ESCAPE) {
            Close();
        } else if (vk == VK_RETURN) {
            auto c = std::move(on_confirm_);
            auto ids = std::move(ids_);
            const bool del = delete_files_;
            Close();
            if (c) {
                c(std::move(ids), del);
            }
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

    return host_.Create(L"Confirm Remove", 420, 190, std::move(cb), std::move(rcb), opts);
}

void RemoveDialog::Close() noexcept { host_.Destroy(); }

void RemoveDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void RemoveDialog::Layout(float width, float height) noexcept {
    check_rect_ = SkRect::MakeXYWH(20.0F, 92.0F, width - 40.0F, 24.0F);
    const auto [primary, cancel] = ComputeDialogFooterButtons(width, height, 92.0F, 88.0F);
    remove_btn_ = ToSkRect(primary);
    cancel_btn_ = ToSkRect(cancel);
}

void RemoveDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    DrawIcon(canvas, IconId::AlertTriangle, SkRect::MakeXYWH(20.0F, 22.0F, 28.0F, 28.0F),
             palette_.status_warning, 1.8F);
    DrawTextBox(canvas, "Remove selected download(s) from the list?", fonts_.ui_bold,
                palette_.text_primary, SkRect::MakeXYWH(58.0F, 20.0F, width - 78.0F, 22.0F),
                TextAlign::Left, true);
    DrawTextBox(canvas, summary_label_, fonts_.caption, palette_.text_secondary,
                SkRect::MakeXYWH(58.0F, 46.0F, width - 78.0F, 20.0F), TextAlign::Left, true);

    DrawCheckbox(canvas, check_rect_, delete_files_, "Also delete file(s) from disk", fonts_.ui,
                 palette_);

    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts_.ui, palette_,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    DrawToolbarButton(canvas, remove_btn_, "Remove", fonts_.ui, palette_,
                      remove_btn_.contains(mouse_x_, mouse_y_), false, true, false, true);
}

} // namespace rdm
