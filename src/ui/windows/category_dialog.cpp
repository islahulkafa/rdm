#include "ui/windows/category_dialog.hpp"

#include "base/utf.hpp"
#include "ui/layout/settings_form.hpp"
#include "ui/widgets/widgets.hpp"

#include <utility>

namespace rdm {

bool CategoryDialog::Open(HWND owner, bool dark_title_bar, const std::optional<CategoryRule>& rule,
                          bool name_locked, SubmitCallback on_submit) {
    if (host_.Window().Hwnd() != nullptr) {
        host_.Window().ShowAndRestore();
        return true;
    }
    name_locked_ = name_locked;
    name_ = TextInputState(rule ? rule->name : "", "");
    original_extensions_ = rule ? rule->extensions : std::vector<std::string>{};
    extensions_ = TextInputState(SettingsForm::FormatExtensionsList(original_extensions_),
                                 "zip, rar, 7z (comma-separated)");
    folder_ = TextInputState(rule ? WideToUtf8(rule->save_dir.native()).value_or("") : "",
                             "Use the default folder");
    on_submit_ = std::move(on_submit);
    pressed_.reset();
    mouse_x_ = -1.0F;
    mouse_y_ = -1.0F;
    error_.clear();
    keyboard_focus_ = true;
    Focus(name_locked_ ? Field::Extensions : Field::Name, true);

    Win32Callbacks callbacks;
    callbacks.on_mouse_move = [this](float x, float y) { MouseMove(x, y); };
    callbacks.on_mouse_leave = [this] { MouseMove(-1.0F, -1.0F); };
    callbacks.on_capture_lost = [this] {
        pressed_.reset();
        if (auto* const input = Input(focus_)) {
            input->mouse_selecting = false;
        }
        host_.RequestRedraw();
    };
    callbacks.on_mouse_button = [this](MouseButton button, bool down, float x, float y, bool,
                                       bool shift) {
        if (button == MouseButton::Left) {
            MouseButtonChanged(down, x, y, shift);
            host_.RequestRedraw();
        }
    };
    callbacks.on_key = [this](std::uint32_t key, bool down, bool ctrl, bool shift, bool) {
        if (down) {
            Key(key, ctrl, shift);
            host_.RequestRedraw();
        }
    };
    callbacks.on_char = [this](std::uint32_t cp) {
        if (auto* const input = Input(focus_); input != nullptr && cp >= 0x20U && cp != 0x7FU) {
            input->InsertChar(cp);
            cursor_visible_ = true;
            error_.clear();
            host_.RequestRedraw();
        }
    };
    callbacks.on_cursor_tick = [this] {
        if (Input(focus_) != nullptr) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    const bool restore_owner = owner != nullptr && IsWindowEnabled(owner) != FALSE;
    const auto enable_owner = [owner, restore_owner] {
        if (restore_owner && IsWindow(owner) != FALSE && IsWindowEnabled(owner) == FALSE) {
            EnableWindow(owner, TRUE);
            SetActiveWindow(owner);
        }
    };
    callbacks.on_destroyed = enable_owner;
    if (restore_owner) {
        EnableWindow(owner, FALSE);
    }

    HostRenderCallbacks render;
    render.on_render = [this](SkCanvas* canvas, float w, float h) {
        RenderOffscreen(canvas, w, h);
    };
    Win32WindowOptions options;
    options.is_main_window = false;
    options.resizable = false;
    options.minimize_box = false;
    options.maximize_box = false;
    options.dark_title_bar = dark_title_bar;
    options.owner = owner;
    host_.SetClearColor(palette_.bg_surface);
    if (!host_.Create(rule ? L"Edit Category" : L"Add Category", 460, 268, std::move(callbacks),
                      std::move(render), options)) {
        enable_owner();
        return false;
    }
    host_.Window().ResetCursorTimer(530);
    return true;
}

void CategoryDialog::Close() noexcept { host_.Destroy(); }

void CategoryDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

SkRect CategoryDialog::Bounds(Field field) const {
    constexpr float margin = DialogMetrics::kMargin;
    const float full = width_ - (2.0F * margin);
    switch (field) {
    case Field::Name:
        return SkRect::MakeXYWH(margin, 36, full, 28);
    case Field::Extensions:
        return SkRect::MakeXYWH(margin, 92, full, 28);
    case Field::Folder:
        return SkRect::MakeXYWH(margin, 148, full - 92, 28);
    case Field::Browse:
        return SkRect::MakeXYWH(width_ - margin - 84, 148, 84, 28);
    case Field::Accept:
    case Field::Cancel: {
        const auto [accept, cancel] = ComputeDialogFooterButtons(width_, height_, 80, 80);
        return ToSkRect(field == Field::Accept ? accept : cancel);
    }
    }
    return SkRect::MakeEmpty();
}

std::string_view CategoryDialog::Label(Field field) const {
    switch (field) {
    case Field::Name:
        return name_locked_ ? "Name (built-in)" : "Name";
    case Field::Extensions:
        return "File extensions";
    case Field::Folder:
        return "Save folder";
    case Field::Browse:
        return "Browse...";
    case Field::Accept:
        return "OK";
    case Field::Cancel:
        return "Cancel";
    }
    return {};
}

TextInputState* CategoryDialog::Input(Field field) {
    switch (field) {
    case Field::Name:
        return &name_;
    case Field::Extensions:
        return &extensions_;
    case Field::Folder:
        return &folder_;
    default:
        return nullptr;
    }
}

bool CategoryDialog::Enabled(Field field) const { return field != Field::Name || !name_locked_; }

void CategoryDialog::Focus(Field field, bool select_all) {
    if (auto* const previous = Input(focus_); previous != nullptr && field != focus_) {
        previous->Blur();
    }
    focus_ = field;
    if (auto* const input = Input(field)) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void CategoryDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        Close();
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        const std::size_t step = shift ? kOrder.size() - 1 : 1;
        auto index = (static_cast<std::size_t>(focus_) + step) % kOrder.size();
        while (!Enabled(kOrder.at(index))) {
            index = (index + step) % kOrder.size();
        }
        Focus(kOrder.at(index), true);
        return;
    }
    auto* const input = Input(focus_);
    if (key == VK_RETURN || (key == VK_SPACE && input == nullptr)) {
        Activate(input != nullptr ? Field::Accept : focus_);
        return;
    }
    if (input != nullptr) {
        auto* const hwnd = host_.Window().Hwnd();
        const TextInputKeyCallbacks clipboard{
            .get_clipboard = [hwnd] { return Win32Window::GetClipboardText(hwnd); },
            .set_clipboard =
                [hwnd](std::string_view text) { Win32Window::SetClipboardText(hwnd, text); },
        };
        bool modified = false;
        if (HandleTextInputKey(*input, key, ctrl, shift, clipboard, &modified)) {
            cursor_visible_ = true;
            if (modified) {
                error_.clear();
            }
        }
    }
}

void CategoryDialog::MouseButtonChanged(bool down, float x, float y, bool shift) {
    mouse_x_ = x;
    mouse_y_ = y;
    if (!down) {
        if (auto* const input = Input(focus_)) {
            input->mouse_selecting = false;
        }
        if (const auto pressed = std::exchange(pressed_, {});
            pressed && Bounds(*pressed).contains(x, y)) {
            Activate(*pressed);
        }
        return;
    }
    keyboard_focus_ = false;
    for (const auto field : kOrder) {
        const auto rect = Bounds(field);
        if (!Enabled(field) || !rect.contains(x, y)) {
            continue;
        }
        Focus(field, false);
        if (auto* const input = Input(field)) {
            HandleTextInputMouseDown(*input, rect, fonts_.ui, x, y, false, true, shift);
        } else {
            pressed_ = field;
        }
        break;
    }
}

void CategoryDialog::MouseMove(float x, float y) {
    mouse_x_ = x;
    mouse_y_ = y;
    if (auto* const input = Input(focus_); input != nullptr && input->mouse_selecting) {
        HandleTextInputMouseMove(*input, Bounds(focus_), fonts_.ui, x, false, true);
    }
    const bool over_input = (Enabled(Field::Name) && Bounds(Field::Name).contains(x, y)) ||
                            Bounds(Field::Extensions).contains(x, y) ||
                            Bounds(Field::Folder).contains(x, y);
    host_.Window().SetCursorShape(over_input ? CursorShape::IBeam : CursorShape::Arrow);
    host_.RequestRedraw();
}

void CategoryDialog::Activate(Field field) {
    switch (field) {
    case Field::Browse:
        if (const auto path = Win32Window::BrowseFolderDialog(host_.Window().Hwnd())) {
            folder_.SetText(WideToUtf8(path->native()).value_or(""));
            error_.clear();
        }
        break;
    case Field::Accept:
        Submit();
        break;
    case Field::Cancel:
        Close();
        break;
    default:
        break;
    }
}

void CategoryDialog::Submit() {
    std::filesystem::path path;
    if (folder_.text.find_first_not_of(" \t") != std::string::npos) {
        const auto wide = Utf8ToWide(folder_.text);
        if (!wide || std::ranges::any_of(*wide, [](wchar_t ch) { return ch < L' '; })) {
            error_ = "Enter a valid save folder or leave it blank.";
            return;
        }
        path = *wide;
    }
    auto extensions = extensions_.text == SettingsForm::FormatExtensionsList(original_extensions_)
                          ? original_extensions_
                          : SettingsForm::ParseExtensionsList(extensions_.text);
    if (on_submit_) {
        error_ = on_submit_(CategoryRule{
            .name = name_.text,
            .save_dir = std::move(path),
            .extensions = std::move(extensions),
        });
    }
    if (error_.empty()) {
        Close();
    }
}

void CategoryDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    width_ = width;
    height_ = height;
    DrawClassicDialogFooter(canvas, width, height, palette_, "", nullptr);
    for (const auto field : kOrder) {
        const auto rect = Bounds(field);
        if (auto* const input = Input(field)) {
            DrawTextBox(canvas, Label(field), fonts_.ui, palette_.text_primary,
                        SkRect::MakeXYWH(rect.x(), rect.y() - 22, rect.width(), 20));
            DrawSearchInput(canvas, rect, *input, fonts_.ui, palette_, cursor_visible_, false,
                            Enabled(field));
        } else {
            const bool hover = rect.contains(mouse_x_, mouse_y_);
            const bool pressed = pressed_ == field && hover;
            DrawToolbarButton(canvas, rect, Label(field), fonts_.ui, palette_, hover && !pressed,
                              pressed, true, field == Field::Accept);
            if (keyboard_focus_ && focus_ == field) {
                DrawFocusRing(canvas, rect, palette_);
            }
        }
    }
    constexpr float margin = DialogMetrics::kMargin;
    const float message_top = 184.0F;
    (void)DrawWrappedTextBox(canvas, error_, fonts_.ui, palette_.status_error,
                             SkRect::MakeLTRB(margin, message_top, width - margin,
                                              height - DialogMetrics::kFooterH - 2.0F));
}

} // namespace rdm
