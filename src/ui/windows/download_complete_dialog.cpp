#include "ui/windows/download_complete_dialog.hpp"

#include "ui/platform/windows_integration.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <array>

namespace rdm {

namespace {

[[nodiscard]] bool IsMutatingTextKey(std::uint32_t key, bool ctrl) noexcept {
    if (key == VK_BACK || key == VK_DELETE) {
        return true;
    }
    return ctrl && (key == 'X' || key == 'V' || key == 'Z' || key == 'Y');
}

} // namespace

void DownloadCompleteDialog::LoadInfo(CompletedDownloadInfo info) {
    info_ = std::move(info);
    folder_input_.SetText(CompleteFolderUtf8(info_.final_path));
    folder_input_.cursor = 0;
    folder_input_.anchor = 0;
    folder_input_.scroll_x = 0.0F;
    folder_input_.Blur();

    url_input_.SetText(info_.url);
    url_input_.cursor = 0;
    url_input_.anchor = 0;
    url_input_.scroll_x = 0.0F;
    url_input_.Blur();

    error_text_.clear();
    pressed_.reset();
    focus_ = info_.final_path.empty() ? CompleteControl::Close : CompleteControl::Open;
    cursor_visible_ = true;
}

bool DownloadCompleteDialog::Open(HWND owner, bool dark_title_bar, CompletedDownloadInfo info) {
    LoadInfo(std::move(info));
    Layout(500.0F, 216.0F);
    if (IsOpen()) {
        host_.SetClearColor(palette_.bg_surface);
        host_.Window().SetDarkTitleBar(dark_title_bar);
        host_.Window().ShowAndRestore();
        host_.RequestRedraw();
        return true;
    }

    host_.SetClearColor(palette_.bg_surface);

    Win32Callbacks cb;
    cb.on_cursor_tick = [this] {
        if (InputFor(focus_) != nullptr) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_leave = [this] {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this] {
        pressed_.reset();
        folder_input_.mouse_selecting = false;
        url_input_.mouse_selecting = false;
        host_.RequestRedraw();
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (auto* input = InputFor(focus_); input != nullptr && input->mouse_selecting) {
            HandleTextInputMouseMove(*input, ControlRect(focus_), fonts_.ui, x, false, true);
        }
        const bool over_input = folder_rect_.contains(x, y) || url_rect_.contains(x, y);
        host_.Window().SetCursorShape(over_input ? CursorShape::IBeam : CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        mouse_x_ = x;
        mouse_y_ = y;
        if (down) {
            MouseDown(x, y, shift);
        } else {
            MouseUp(x, y);
        }
        host_.RequestRedraw();
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (down) {
            Key(vk, ctrl, shift);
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

    const bool ok = host_.Create(L"Download Complete", 500, 216, std::move(cb), std::move(rcb), opts);
    if (ok) {
        host_.Window().ResetCursorTimer(530);
        if (owner == nullptr) {
            host_.Window().ShowAndRestore();
        }
    }
    return ok;
}

void DownloadCompleteDialog::Close() noexcept { host_.Destroy(); }

void DownloadCompleteDialog::UpdatePalette(const ThemePalette& palette,
                                           bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void DownloadCompleteDialog::Layout(float width, float height) noexcept {
    folder_rect_ = SkRect::MakeXYWH(72.0F, 88.0F, std::max(40.0F, width - 88.0F), 26.0F);
    url_rect_ = SkRect::MakeXYWH(72.0F, 124.0F, std::max(40.0F, width - 88.0F), 26.0F);

    const float btn_y = (height - DialogMetrics::kFooterH) +
                        ((DialogMetrics::kFooterH - DialogMetrics::kButtonH) * 0.5F);
    constexpr float kRightMargin = 16.0F;
    constexpr float kGap = 8.0F;
    close_btn_ = SkRect::MakeXYWH(width - kRightMargin - 72.0F, btn_y, 72.0F,
                                  DialogMetrics::kButtonH);
    folder_btn_ = SkRect::MakeXYWH(close_btn_.left() - kGap - 92.0F, btn_y, 92.0F,
                                   DialogMetrics::kButtonH);
    open_with_btn_ = SkRect::MakeXYWH(folder_btn_.left() - kGap - 82.0F, btn_y, 82.0F,
                                      DialogMetrics::kButtonH);
    open_btn_ = SkRect::MakeXYWH(open_with_btn_.left() - kGap - 70.0F, btn_y, 70.0F,
                                 DialogMetrics::kButtonH);
}

SkRect DownloadCompleteDialog::ControlRect(CompleteControl control) const noexcept {
    switch (control) {
    case CompleteControl::FolderInput: return folder_rect_;
    case CompleteControl::UrlInput: return url_rect_;
    case CompleteControl::Open: return open_btn_;
    case CompleteControl::OpenWith: return open_with_btn_;
    case CompleteControl::OpenFolder: return folder_btn_;
    case CompleteControl::Close: return close_btn_;
    }
    return SkRect::MakeEmpty();
}

TextInputState* DownloadCompleteDialog::InputFor(CompleteControl control) noexcept {
    switch (control) {
    case CompleteControl::FolderInput: return &folder_input_;
    case CompleteControl::UrlInput: return &url_input_;
    default: return nullptr;
    }
}

std::optional<CompleteControl> DownloadCompleteDialog::HitTest(float x, float y) const noexcept {
    constexpr std::array<CompleteControl, 6> kAll{
        CompleteControl::FolderInput, CompleteControl::UrlInput,   CompleteControl::Open,
        CompleteControl::OpenWith,    CompleteControl::OpenFolder, CompleteControl::Close,
    };
    const bool has_path = !info_.final_path.empty();
    for (const auto control : kAll) {
        if (IsCompleteControlEnabled(control, has_path) && ControlRect(control).contains(x, y)) {
            return control;
        }
    }
    return std::nullopt;
}

void DownloadCompleteDialog::Focus(CompleteControl control, bool select_all) {
    if (auto* old = InputFor(focus_); old != nullptr && control != focus_) {
        old->Blur();
    }
    focus_ = control;
    if (auto* input = InputFor(control); input != nullptr) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void DownloadCompleteDialog::Activate(CompleteControl control) {
    switch (control) {
    case CompleteControl::Open:
        if (ShellOpenFile(info_.final_path)) {
            Close();
        } else {
            error_text_ = "File not found.";
        }
        break;
    case CompleteControl::OpenWith:
        if (ShellOpenWithDialog(host_.Window().Hwnd(), info_.final_path)) {
            Close();
        } else {
            error_text_ = "File not found.";
        }
        break;
    case CompleteControl::OpenFolder:
        if (ShellRevealInExplorer(info_.final_path)) {
            Close();
        } else {
            error_text_ = "Folder not found.";
        }
        break;
    case CompleteControl::Close: Close(); break;
    default: break;
    }
}

void DownloadCompleteDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_.reset();
    const auto hit = HitTest(x, y);
    if (!hit) {
        if (auto* old = InputFor(focus_); old != nullptr) {
            old->Blur();
        }
        focus_ = info_.final_path.empty() ? CompleteControl::Close : CompleteControl::Open;
        return;
    }
    Focus(*hit, false);
    if (auto* input = InputFor(*hit); input != nullptr) {
        HandleTextInputMouseDown(*input, ControlRect(*hit), fonts_.ui, x, y, false, true, shift);
        return;
    }
    pressed_ = *hit;
}

void DownloadCompleteDialog::MouseUp(float x, float y) {
    if (auto* input = InputFor(focus_); input != nullptr) {
        input->mouse_selecting = false;
    }
    const auto released = pressed_;
    pressed_.reset();
    if (released.has_value() && ControlRect(*released).contains(x, y) &&
        IsCompleteControlEnabled(*released, !info_.final_path.empty())) {
        Activate(*released);
    }
}

void DownloadCompleteDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        Close();
        return;
    }
    const bool has_path = !info_.final_path.empty();
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        const auto next = shift ? PrevCompleteControl(focus_, has_path)
                                : NextCompleteControl(focus_, has_path);
        Focus(next, InputFor(next) != nullptr);
        return;
    }
    if (key == VK_RETURN) {
        if (InputFor(focus_) != nullptr) {
            Activate(has_path ? CompleteControl::Open : CompleteControl::Close);
        } else {
            Activate(focus_);
        }
        return;
    }
    if (auto* input = InputFor(focus_); input != nullptr) {
        if (IsMutatingTextKey(key, ctrl)) {
            return;
        }
        auto* const hwnd = host_.Window().Hwnd();
        const TextInputKeyCallbacks clipboard{
            .get_clipboard = {},
            .set_clipboard =
                [hwnd](std::string_view value) { Win32Window::SetClipboardText(hwnd, value); },
        };
        if (HandleTextInputKey(*input, key, ctrl, shift, clipboard)) {
            cursor_visible_ = true;
        }
        return;
    }
    if (key == VK_SPACE) {
        Activate(focus_);
    } else if (key == VK_RIGHT || key == VK_LEFT) {
        const auto next = (key == VK_RIGHT) ? NextCompleteControl(focus_, has_path)
                                            : PrevCompleteControl(focus_, has_path);
        if (InputFor(next) == nullptr) {
            Focus(next, false);
        }
    }
}

void DownloadCompleteDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    const FileBadgeVisual badge = ResolveFileBadge(info_.filename, info_.url, palette_);
    DrawFileBadge(canvas, 36.0F, 16.0F, badge, fonts_.ui, palette_, true);

    const float text_x = 72.0F;
    const float text_w = std::max(40.0F, width - text_x - 16.0F);
    const float fn_h = DrawWrappedTextBox(canvas, info_.filename, fonts_.ui, palette_.text_primary,
                                          SkRect::MakeXYWH(text_x, 14.0F, text_w, 36.0F),
                                          TextAlign::Left, VerticalAlign::Top);

    const std::string summary =
        FormatCompleteSummary(info_.filename, info_.url, info_.total_size,
                              info_.added_at_epoch_sec, info_.completed_at_epoch_sec, palette_);
    const float sum_top = std::max(40.0F, 14.0F + fn_h + 2.0F);
    (void)DrawWrappedTextBox(canvas, summary, fonts_.ui, palette_.text_secondary,
                             SkRect::MakeXYWH(text_x, sum_top, text_w,
                                              std::max(0.0F, 70.0F - sum_top)),
                             TextAlign::Left, VerticalAlign::Top);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(16.0F, 72.5F, width - 16.0F, 72.5F, sep);

    DrawTextBox(canvas, "Folder", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, folder_rect_.top(), 52.0F, folder_rect_.height()),
                TextAlign::Left, false);
    DrawSearchInput(canvas, folder_rect_, folder_input_, fonts_.ui, palette_, cursor_visible_,
                    false, true);

    DrawTextBox(canvas, "URL", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, url_rect_.top(), 52.0F, url_rect_.height()),
                TextAlign::Left, false);
    DrawSearchInput(canvas, url_rect_, url_input_, fonts_.ui, palette_, cursor_visible_, false,
                    true);

    DrawClassicDialogFooter(canvas, width, height, palette_, error_text_, &fonts_.ui,
                            open_btn_.left() - 8.0F);

    const bool has_path = !info_.final_path.empty();
    const auto draw_btn = [&](CompleteControl id, SkRect rect, std::string_view label,
                              bool enabled, bool primary) {
        const bool hovered = enabled && rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_.has_value() && *pressed_ == id && hovered;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hovered && !down, down, enabled,
                          primary);
        if (enabled && keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_, 2.5F, 2.0F);
        }
    };
    draw_btn(CompleteControl::Open, open_btn_, "Open", has_path, true);
    draw_btn(CompleteControl::OpenWith, open_with_btn_, "Open With", has_path, false);
    draw_btn(CompleteControl::OpenFolder, folder_btn_, "Open Folder", has_path, false);
    draw_btn(CompleteControl::Close, close_btn_, "Close", true, false);
}

} // namespace rdm
