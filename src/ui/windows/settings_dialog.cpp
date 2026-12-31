#include "ui/windows/settings_dialog.hpp"

#include "base/utf.hpp"
#include "ui/platform/windows_integration.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <windows.h>

namespace rdm {
namespace {

using enum Setting;
constexpr std::array<std::string_view, 5> kTabs{
    "Appearance", "Downloads", "Folders", "Proxy", "Integration",
};
constexpr std::array<std::string_view, 3> kThemes{"System", "Dark", "Light"};
constexpr std::array<std::string_view, 4> kProxies{"None", "System", "HTTP CONNECT", "SOCKS5"};
constexpr float kRowHeight = 22;
constexpr auto kBar = SkRect::MakeWH(580, 36);

struct Field {
    constexpr Field(Setting control, int tab, SkRect bounds, std::string_view name)
        : id(control), page(tab), rect(bounds), label(name) {}

    Setting id;
    int page;
    SkRect rect;
    std::string_view label;
};

constexpr std::array<Field, static_cast<std::size_t>(None)> kFields{{
    {Tabs, -1, kBar, ""},
    {Theme, 0, SkRect::MakeXYWH(176, 60, 180, 28), "Theme"},
    {Progress, 0, SkRect::MakeXYWH(16, 128, 352, 24), "Show download progress and completion notifications"},
    {Tray, 0, SkRect::MakeXYWH(16, 160, 308, 24), "Minimize to the system tray on close"},
    {Concurrent, 1, SkRect::MakeXYWH(196, 56, 88, 28), "Simultaneous downloads"},
    {Connections, 1, SkRect::MakeXYWH(196, 96, 88, 28), "Connections per download"},
    {Limit, 1, SkRect::MakeXYWH(16, 156, 168, 28), "Limit download speed"},
    {Speed, 1, SkRect::MakeXYWH(196, 156, 124, 28), ""},
    {Revocation, 1, SkRect::MakeXYWH(16, 220, 320, 24), "Check for revoked TLS certificates"},
    {Folder, 2, SkRect::MakeXYWH(16, 64, 456, 26), ""},
    {Browse, 2, SkRect::MakeXYWH(480, 64, 84, 26), "Browse..."},
    {Categories, 2, SkRect::MakeXYWH(16, 124, 548, 132), ""},
    {AddCategory, 2, SkRect::MakeXYWH(16, 292, 76, 26), "Add..."},
    {EditCategory, 2, SkRect::MakeXYWH(100, 292, 76, 26), "Edit..."},
    {DeleteCategory, 2, SkRect::MakeXYWH(184, 292, 76, 26), "Delete"},
    {ChangeFolder, 2, SkRect::MakeXYWH(328, 292, 120, 26), "Change folder..."},
    {ResetFolder, 2, SkRect::MakeXYWH(456, 292, 108, 26), "Reset folder"},
    {Proxy, 3, SkRect::MakeXYWH(136, 56, 196, 28), "Proxy mode"},
    {Host, 3, SkRect::MakeXYWH(136, 112, 288, 28), "Host"},
    {Port, 3, SkRect::MakeXYWH(476, 112, 88, 28), ""},
    {Username, 3, SkRect::MakeXYWH(136, 152, 288, 28), "Username"},
    {Password, 3, SkRect::MakeXYWH(136, 192, 288, 28), "Password"},
    {Reveal, 3, SkRect::MakeXYWH(432, 192, 72, 28), "Show"},
    {Clipboard, 4, SkRect::MakeXYWH(16, 56, 372, 24), "Monitor the clipboard for HTTP and HTTPS links"},
    {Startup, 4, SkRect::MakeXYWH(16, 88, 320, 24), "Start minimized when I sign in to Windows"},
    {Register, 4, SkRect::MakeXYWH(16, 188, 172, 28), "Register browser host"},
    {Accept, -1, SkRect::MakeXYWH(308, 336, 80, 28), "OK"},
    {Cancel, -1, SkRect::MakeXYWH(396, 336, 80, 28), "Cancel"},
    {Apply, -1, SkRect::MakeXYWH(484, 336, 80, 28), "Apply"},
},};

const Field& Info(Setting field) { return kFields.at(static_cast<std::size_t>(field)); }

bool Visible(const Field& field, std::size_t page) {
    return field.page < 0 || std::cmp_equal(field.page, page);
}

bool Spinner(Setting field) { return field == Concurrent || field == Connections; }

SkRect InputRect(Setting field) {
    auto rect = Info(field).rect;
    if (Spinner(field)) {
        rect.fRight -= 24;
    }
    return rect;
}

UiRect Track() { return ScrollState::ScrollbarTrackRect(FromSkRect(Info(Categories).rect)); }

TextInputState Mask(const TextInputState& input) {
    TextInputState masked;
    masked.focused = input.focused;
    masked.mouse_selecting = input.mouse_selecting;
    masked.scroll_x = input.scroll_x;
    for (std::size_t i = 0; i < input.text.size(); ++i) {
        if ((static_cast<unsigned char>(input.text.at(i)) & 0xC0U) != 0x80U) {
            masked.text += '*';
            masked.cursor += static_cast<std::size_t>(i < input.cursor);
            masked.anchor += static_cast<std::size_t>(i < input.anchor);
        }
    }
    return masked;
}

std::size_t PasswordOffset(std::string_view text, std::size_t count) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text.at(i)) & 0xC0U) != 0x80U) {
            if (count == 0) {
                return i;
            }
            --count;
        }
    }
    return text.size();
}

} // namespace

bool SettingsDialog::Open(HWND owner, bool dark_title_bar, bool portable, SavedCallback on_saved,
                          RegisterBrowserCallback on_register_browser) {
    if (IsOpen()) {
        host_.Window().ShowAndRestore();
        return true;
    }
    portable_ = portable;
    dark_title_bar_ = dark_title_bar;
    on_saved_ = std::move(on_saved);
    on_register_browser_ = std::move(on_register_browser);

    auto settings = engine_.Settings();
    settings.start_with_windows = settings.start_with_windows || IsAutoStartEnabled(portable_);
    form_ = SettingsForm(settings);
    scroll_ = {};
    SelectCategory(0);
    dropdown_ = {};
    focus_ = Tabs;
    pressed_ = None;
    integration_status_.clear();
    tab_ind_x_.initialized = false;
    tab_ind_w_.initialized = false;
    SelectPage(0);
    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
    cb.on_cursor_tick = [this] {
        if (Input(focus_) != nullptr) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (scroll_.scrollbar_dragging) {
            scroll_.UpdateScrollbarDrag(Track(), y);
        } else if (auto* input = Input(focus_); input && input->mouse_selecting) {
            PointerText(x, y, false, false);
        }
        bool over_input = false;
        if (!dropdown_.open) {
            for (const auto& entry : kFields) {
                if (Visible(entry, active_tab_) && Enabled(entry.id) &&
                    Input(entry.id) != nullptr && InputRect(entry.id).contains(x, y)) {
                    over_input = true;
                    break;
                }
            }
        }
        host_.Window().SetCursorShape(over_input ? CursorShape::IBeam : CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_leave = [this] {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this] {
        pressed_ = None;
        scroll_.EndScrollbarDrag();
        if (auto* input = Input(focus_)) {
            input->mouse_selecting = false;
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_wheel = [this](float delta, float x, float y, bool) {
        if (active_tab_ == 2 && Info(Categories).rect.contains(x, y)) {
            scroll_.ScrollBy(-delta * kRowHeight * 3);
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (down) {
            MouseDown(x, y, shift);
        } else {
            MouseUp(x, y);
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_double_click = [this](MouseButton button, float x, float y) {
        if (button == MouseButton::Left && active_tab_ == 2) {
            if (const auto index = CategoryAt(x, y)) {
                ReleaseCapture();
                OpenCategory(index);
            }
        }
    };
    cb.on_key = [this](std::uint32_t key, bool down, bool ctrl, bool shift, bool) {
        if (down) {
            Key(key, ctrl, shift);
            host_.RequestRedraw();
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        if (auto* input = Input(focus_); input && cp >= 0x20U && cp != 0x7FU) {
            input->InsertChar(cp);
            cursor_visible_ = true;
            invalid_ = None;
            error_text_.clear();
            host_.RequestRedraw();
        }
    };

    HostRenderCallbacks rcb;
    rcb.on_render = [this](SkCanvas* canvas, float w, float h) { RenderOffscreen(canvas, w, h); };
    rcb.on_tick_16ms = [this] {
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last_anim_tick_).count();
        last_anim_tick_ = now;
        const bool anim = Win32Window::SystemAnimationsEnabled();
        const bool x_active = tab_ind_x_.Step(dt, anim);
        const bool w_active = tab_ind_w_.Step(dt, anim);
        if (!x_active && !w_active) {
            host_.SetAnimationActive(false);
        }
    };

    Win32WindowOptions opts;
    opts.is_main_window = false;
    opts.resizable = false;
    opts.minimize_box = false;
    opts.maximize_box = false;
    opts.dark_title_bar = dark_title_bar;
    opts.owner = owner;

    const bool ok = host_.Create(L"Options", 580, 372, std::move(cb), std::move(rcb), opts);
    if (ok) {
        host_.Window().ResetCursorTimer(530);
    }
    return ok;
}

void SettingsDialog::Close() noexcept {
    category_dialog_.Close();
    host_.Destroy();
}

void SettingsDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    dark_title_bar_ = dark_title_bar;
    category_dialog_.UpdatePalette(palette, dark_title_bar);
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

TextInputState* SettingsDialog::Input(Setting field) {
    switch (field) {
    case Concurrent: return &form_.concurrent;
    case Connections: return &form_.connections;
    case Speed: return &form_.speed;
    case Folder: return &form_.folder;
    case Host: return &form_.host;
    case Port: return &form_.port;
    case Username: return &form_.username;
    case Password: return &form_.password;
    default: return nullptr;
    }
}

bool SettingsDialog::Enabled(Setting field) const {
    switch (field) {
    case Apply: return form_.Changed();
    case Speed: return form_.limited;
    case Host:
    case Port:
    case Username:
    case Password:
    case Reveal: return form_.Manual();
    case Categories:
    case EditCategory:
    case ChangeFolder: return selected_cat_ < form_.categories.size();
    case DeleteCategory: return form_.CanRenameCategory(selected_cat_);
    case ResetFolder:
        return selected_cat_ < form_.categories.size() && !form_.categories.at(selected_cat_).save_dir.empty();
    case Register: return static_cast<bool>(on_register_browser_);
    default: return true;
    }
}

void SettingsDialog::Focus(Setting field, bool select_all) {
    if (auto* old = Input(focus_); old != nullptr && field != focus_) {
        old->Blur();
    }
    focus_ = field;
    if (auto* input = Input(field)) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void SettingsDialog::SelectPage(std::size_t page) {
    dropdown_.Close();
    reveal_ = false;
    invalid_ = None;
    error_text_.clear();
    active_tab_ = page;
    const auto span = TabBarActiveIndicator(kBar, kTabs, page, fonts_.ui);
    if (!tab_ind_x_.initialized || !Win32Window::SystemAnimationsEnabled()) {
        tab_ind_x_.Snap(span.x);
        tab_ind_w_.Snap(span.width);
        host_.SetAnimationActive(false);
    } else {
        tab_ind_x_.SetTarget(span.x);
        tab_ind_w_.SetTarget(span.width);
        if (tab_ind_x_.IsActive() || tab_ind_w_.IsActive()) {
            last_anim_tick_ = std::chrono::steady_clock::now();
            host_.SetAnimationActive(true);
        }
    }
    Focus(Tabs);
}

void SettingsDialog::SelectOption(std::size_t index) {
    if (focus_ == Theme) {
        form_.theme = static_cast<ThemeMode>(index);
    } else {
        form_.mode = static_cast<ProxyMode>(index);
        reveal_ = false;
    }
    invalid_ = None;
    error_text_.clear();
    dropdown_.Close();
}

std::optional<std::size_t> SettingsDialog::CategoryAt(float x, float y) const {
    const auto rect = Info(Categories).rect;
    if (!rect.contains(x, y) || x >= rect.right() - scroll_.ScrollbarInset()) {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>((y - rect.top() + scroll_.offset_y) / kRowHeight);
    if (index < form_.categories.size()) {
        return index;
    }
    return std::nullopt;
}

void SettingsDialog::SelectCategory(std::size_t index) {
    const auto count = form_.categories.size();
    scroll_.SetBounds(static_cast<float>(count) * kRowHeight, Info(Categories).rect.height());
    selected_cat_ = count == 0 ? 0 : std::min(index, count - 1);
    const float top = static_cast<float>(selected_cat_) * kRowHeight;
    scroll_.ScrollToSmooth(std::clamp(scroll_.offset_y, top + kRowHeight - scroll_.viewport_height,
                                     top), false);
}

void SettingsDialog::OpenCategory(std::optional<std::size_t> index) {
    std::optional<CategoryRule> rule;
    if (index) {
        rule = form_.categories.at(*index);
    }
    const bool locked = index && !form_.CanRenameCategory(*index);
    if (!category_dialog_.Open(host_.Window().Hwnd(), dark_title_bar_, rule, locked,
                               [this, index](CategoryRule next) -> std::string {
        if (const auto error = form_.ValidateCategory(index, next.name, next.extensions, next.save_dir);
            !error.empty()) {
            return std::string(error);
        }
        const auto selected = index.value_or(form_.categories.size());
        if (index) {
            form_.UpdateCategory(*index, std::move(next.name), std::move(next.extensions),
                                 std::move(next.save_dir));
        } else {
            form_.AddCategory(std::move(next.name), std::move(next.extensions),
                              std::move(next.save_dir));
        }
        SelectCategory(selected);
        Focus(Categories);
        invalid_ = None;
        error_text_.clear();
        host_.RequestRedraw();
        return {};
    })) {
        error_text_ = "Could not open the category editor.";
    }
}

void SettingsDialog::PointerText(float x, float y, bool down, bool shift) {
    auto& input = *Input(focus_);
    const auto rect = InputRect(focus_);
    const auto point = [&](TextInputState& target) {
        if (down) {
            HandleTextInputMouseDown(target, rect, fonts_.ui, x, y, false, true, shift);
        } else {
            HandleTextInputMouseMove(target, rect, fonts_.ui, x, false, true);
        }
    };
    if (focus_ != Password || reveal_) {
        point(input);
        return;
    }
    auto masked = Mask(input);
    point(masked);
    input.cursor = PasswordOffset(input.text, masked.cursor);
    input.anchor = PasswordOffset(input.text, masked.anchor);
    input.scroll_x = masked.scroll_x;
    input.mouse_selecting = masked.mouse_selecting;
}

void SettingsDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_ = None;
    if (dropdown_.open) {
        if (const auto index = dropdown_.HitTestItem(x, y)) {
            SelectOption(*index);
            return;
        }
        dropdown_.Close();
        if (Info(focus_).rect.contains(x, y)) {
            return;
        }
    }
    if (const auto tab = HitTestTabBar(kBar, kTabs.size(), x, y)) {
        SelectPage(*tab);
        return;
    }
    const auto field = std::ranges::find_if(kFields, [&](const Field& entry) {
        return entry.id != Tabs && Visible(entry, active_tab_) && entry.rect.contains(x, y);
    });
    if (field == kFields.end() || !Enabled(field->id)) {
        return;
    }
    Focus(field->id);
    if (focus_ == Categories) {
        if (!scroll_.BeginScrollbarDrag(Track(), x, y)) {
            if (const auto index = CategoryAt(x, y)) {
                selected_cat_ = *index;
            }
        }
    } else if (Spinner(focus_) && x >= InputRect(focus_).right()) {
        Arrow(y < field->rect.centerY());
    } else if (Input(focus_) != nullptr) {
        PointerText(x, y, true, shift);
    } else {
        pressed_ = focus_;
    }
}

void SettingsDialog::MouseUp(float x, float y) {
    scroll_.EndScrollbarDrag();
    if (auto* input = Input(focus_)) {
        input->mouse_selecting = false;
    }
    const auto field = std::exchange(pressed_, None);
    if (field != None && Info(field).rect.contains(x, y) && Enabled(field)) {
        Activate(field);
    }
}

void SettingsDialog::Arrow(bool forward) {
    if (focus_ == Tabs) {
        SelectPage((active_tab_ + (forward ? 1 : kTabs.size() - 1)) % kTabs.size());
    } else if (Spinner(focus_)) {
        form_.Step(focus_, forward ? 1 : -1);
        invalid_ = None;
        error_text_.clear();
    } else if (focus_ == Categories && Enabled(Categories)) {
        SelectCategory(forward ? selected_cat_ + 1 : selected_cat_ - std::min(selected_cat_, std::size_t{1}));
    } else if (focus_ == Theme || focus_ == Proxy) {
        if (!dropdown_.open) {
            Activate(focus_);
        }
        auto& index = dropdown_.selected_index;
        if (forward && index + 1 < dropdown_.options.size()) {
            ++index;
        } else if (!forward && index > 0) {
            --index;
        }
    }
}

void SettingsDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
        } else {
            Close();
        }
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        dropdown_.Close();
        if (ctrl) {
            Focus(Tabs);
            Arrow(!shift);
            return;
        }
        const auto step = shift ? kFields.size() - 1 : 1;
        auto index = (static_cast<std::size_t>(focus_) + step) % kFields.size();
        while (!Visible(kFields.at(index), active_tab_) || !Enabled(kFields.at(index).id)) {
            index = (index + step) % kFields.size();
        }
        Focus(kFields.at(index).id, true);
        return;
    }
    if (key == VK_UP || key == VK_DOWN) {
        keyboard_focus_ = true;
        Arrow(Spinner(focus_) ? key == VK_UP : key == VK_DOWN);
        return;
    }
    if (focus_ == Tabs && (key == VK_LEFT || key == VK_RIGHT)) {
        keyboard_focus_ = true;
        Arrow(key == VK_RIGHT);
        return;
    }
    if (auto* input = Input(focus_)) {
        EditKey(*input, key, ctrl, shift);
    } else if ((key == VK_RETURN || key == VK_SPACE) && Enabled(focus_)) {
        Activate(focus_);
    }
}

void SettingsDialog::EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_RETURN) {
        Save(true);
        return;
    }
    if (focus_ == Password && !reveal_ && ctrl && (key == 'C' || key == 'X')) {
        return;
    }
    auto* const hwnd = host_.Window().Hwnd();
    const TextInputKeyCallbacks clipboard{
        .get_clipboard = [hwnd] { return Win32Window::GetClipboardText(hwnd); },
        .set_clipboard = [hwnd](std::string_view value) { Win32Window::SetClipboardText(hwnd, value); },
    };
    bool modified = false;
    if (HandleTextInputKey(input, key, ctrl, shift, clipboard, &modified)) {
        cursor_visible_ = true;
        if (modified) {
            invalid_ = None;
            error_text_.clear();
        }
    }
}

void SettingsDialog::Activate(Setting field) {
    switch (field) {
    case Theme:
    case Proxy:
        if (dropdown_.open) {
            SelectOption(dropdown_.selected_index);
            break;
        }
        if (field == Theme) {
            dropdown_.options.assign(kThemes.begin(), kThemes.end());
            dropdown_.selected_index = static_cast<std::size_t>(form_.theme);
        } else {
            dropdown_.options.assign(kProxies.begin(), kProxies.end());
            dropdown_.selected_index = static_cast<std::size_t>(form_.mode);
        }
        LayoutDropdownPopup(dropdown_, FromSkRect(Info(field).rect), 580, 372);
        break;
    case Progress: form_.progress = !form_.progress; break;
    case Tray: form_.tray = !form_.tray; break;
    case Limit: form_.limited = !form_.limited; break;
    case Revocation: form_.revocation = !form_.revocation; break;
    case Clipboard: form_.clipboard = !form_.clipboard; break;
    case Startup: form_.startup = !form_.startup; break;
    case Reveal: reveal_ = !reveal_; break;
    case Register: integration_status_ = on_register_browser_(); break;
    case AddCategory: OpenCategory(std::nullopt); return;
    case Categories:
    case EditCategory: OpenCategory(selected_cat_); return;
    case DeleteCategory:
        if (form_.DeleteCategory(selected_cat_)) {
            SelectCategory(selected_cat_);
            Focus(Enabled(Categories) ? Categories : AddCategory);
        }
        break;
    case Browse:
    case ChangeFolder:
        if (const auto path = Win32Window::BrowseFolderDialog(host_.Window().Hwnd())) {
            if (field == Browse) {
                form_.folder.SetText(WideToUtf8(path->native()).value_or(""));
            } else {
                form_.categories.at(selected_cat_).save_dir = *path;
            }
        }
        break;
    case ResetFolder:
        form_.ResetFolder(selected_cat_);
        Focus(Categories);
        break;
    case Cancel: Close(); return;
    case Accept:
    case Apply: Save(field == Accept); return;
    default: return;
    }
    invalid_ = None;
    error_text_.clear();
}

void SettingsDialog::Save(bool close_after) {
    if (!form_.Changed()) {
        if (close_after) {
            Close();
        }
        return;
    }
    const auto next = form_.Build(engine_.Settings());
    if (!next) {
        const auto field = form_.Invalid();
        SelectPage(static_cast<std::size_t>(Info(field).page));
        invalid_ = field;
        Focus(field, true);
        switch (field) {
        case Concurrent: error_text_ = "Enter 1 to 16 simultaneous downloads."; break;
        case Connections: error_text_ = "Enter 1 to 32 connections per download."; break;
        case Speed: error_text_ = "Enter a positive whole number in KiB/s."; break;
        case Folder: error_text_ = "Choose a default download folder."; break;
        case Host: error_text_ = "Enter a proxy host."; break;
        case Port: error_text_ = "Enter a port from 1 to 65535."; break;
        default: break;
        }
        return;
    }
    const bool startup_changed = next->start_with_windows != form_.saved.start_with_windows;
    if (startup_changed && !SetAutoStartEnabled(next->start_with_windows, true, portable_)) {
        SelectPage(4);
        Focus(Startup);
        error_text_ = "Could not change Windows startup.";
        return;
    }
    if (const auto result = engine_.UpdateSettings(*next); !result) {
        error_text_ = result.error().message;
        if (startup_changed && !SetAutoStartEnabled(form_.saved.start_with_windows, true, portable_)) {
            error_text_ = "Could not restore Windows startup.";
        }
        return;
    }
    form_ = SettingsForm(*next);
    reveal_ = false;
    invalid_ = None;
    error_text_.clear();
    Focus(Accept);
    if (on_saved_) {
        on_saved_(*next);
    }
    if (close_after) {
        Close();
    }
}

void SettingsDialog::DrawFolders(SkCanvas* canvas) const {
    const auto body = Info(Categories).rect;
    const auto text = [&](std::string_view value, float x, float y, float width, ColorRgba color) {
        DrawTextBox(canvas, value, fonts_.ui, color, SkRect::MakeXYWH(x, y, width, kRowHeight));
    };
    text("Default folder", 16, 40, 200, palette_.text_primary);
    DrawInsetListFrame(canvas, SkRect::MakeLTRB(15, 99, 565, 257), palette_);
    SkPaint fill;
    fill.setColor(ToSkColor(palette_.bg_elevated));
    canvas->drawRect(SkRect::MakeXYWH(16, 100, 548, 24), fill);
    text("Category", 24, 101, 112, palette_.text_secondary);
    text("Folder", 152, 101, 400, palette_.text_secondary);
    fill.setColor(ToSkColor(palette_.border_subtle));
    canvas->drawRect(SkRect::MakeXYWH(143, 100, 1, 24), fill);
    canvas->save();
    canvas->clipRect(body);
    const auto& categories = form_.categories;
    const float inset = scroll_.ScrollbarInset();
    const auto first = static_cast<std::size_t>(scroll_.offset_y / kRowHeight);
    for (std::size_t i = first; i < categories.size(); ++i) {
        const float y = body.top() + (static_cast<float>(i) * kRowHeight) - scroll_.offset_y;
        if (y >= body.bottom()) {
            break;
        }
        const auto row = SkRect::MakeXYWH(16, y, body.width() - inset, kRowHeight);
        const bool selected = i == selected_cat_;
        if (selected || row.contains(mouse_x_, mouse_y_)) {
            fill.setColor(ToSkColor(selected ? palette_.bg_selected : palette_.bg_elevated));
            canvas->drawRect(row, fill);
        }
        const auto color = selected ? palette_.text_on_accent : palette_.text_primary;
        text(categories.at(i).name, 24, y, 112, color);
        text(WideToUtf8(form_.Destination(i).native()).value_or(""), 152, y, 404 - inset, color);
    }
    canvas->restore();
    DrawScrollbar(canvas, body, scroll_, mouse_x_, mouse_y_, palette_);
    if (selected_cat_ < categories.size()) {
        auto types = SettingsForm::FormatExtensionsList(categories.at(selected_cat_).extensions);
        if (types.empty()) {
            types = SettingsForm::IsProtectedCategory(categories.at(selected_cat_).name)
                        ? "Other file types" : "No extensions";
        }
        constexpr float types_width = 412.0F;
        const auto lines = WrapText(types, fonts_.ui, types_width);
        if (lines.size() > 2) {
            types = lines.front() + "\n" + EllipsizeText(lines.at(1) + " ...", fonts_.ui, types_width);
        }
        text("File types", 16, 260, 116, palette_.text_secondary);
        (void)DrawWrappedTextBox(canvas, types, fonts_.ui, palette_.text_primary,
                                 SkRect::MakeXYWH(152, 258, types_width, 32), TextAlign::Left,
                                 VerticalAlign::Center, 16);
    }
}

void SettingsDialog::DrawInput(SkCanvas* canvas, Setting field, TextInputState& input) {
    const auto rect = Info(field).rect;
    if (field == Password && !reveal_) {
        auto masked = Mask(input);
        DrawSearchInput(canvas, rect, masked, fonts_.ui, palette_, cursor_visible_, false, Enabled(field));
        input.scroll_x = masked.scroll_x;
        return;
    }
    DrawSearchInput(canvas, InputRect(field), input, fonts_.ui, palette_, cursor_visible_, false, Enabled(field));
    if (Spinner(field)) {
        for (const bool up : {true, false}) {
            const auto arrow = SkRect::MakeXYWH(rect.right() - 24, up ? rect.top() : rect.centerY(), 24, 14);
            DrawToolbarButton(canvas, arrow, {}, fonts_.ui, palette_, arrow.contains(mouse_x_, mouse_y_), false, true);
            DrawIcon(canvas, up ? IconId::ChevronUp : IconId::ChevronDown,
                     arrow.makeInset(6, 1), palette_.text_primary, 2);
        }
    }
}

void SettingsDialog::DrawField(SkCanvas* canvas, Setting field) {
    const auto& entry = Info(field);
    const auto rect = entry.rect;
    const bool enabled = Enabled(field);
    const bool hover = rect.contains(mouse_x_, mouse_y_);
    auto* input = Input(field);
    if ((input != nullptr || field == Theme || field == Proxy) && !entry.label.empty()) {
        DrawTextBox(canvas, entry.label, fonts_.ui, enabled ? palette_.text_primary : palette_.text_muted,
                    SkRect::MakeLTRB(16, rect.top(), rect.left() - 8, rect.bottom()));
    }
    if (input != nullptr) {
        DrawInput(canvas, field, *input);
        return;
    }
    const auto check = [&](bool value) {
        DrawCheckbox(canvas, rect, value, entry.label, fonts_.ui, palette_);
        if (keyboard_focus_ && focus_ == field) {
            DrawFocusRing(canvas, rect, palette_, 1.5F, 2.0F);
        }
    };
    switch (field) {
    case Theme:
    case Proxy: {
        const auto value = field == Theme ? kThemes.at(static_cast<std::size_t>(form_.theme)) :
                                           kProxies.at(static_cast<std::size_t>(form_.mode));
        DrawDropdownTrigger(canvas, rect, value, fonts_.ui, palette_, hover, dropdown_.open);
        if (keyboard_focus_ && focus_ == field) {
            DrawFocusRing(canvas, rect, palette_);
        }
        break;
    }
    case Progress: check(form_.progress); break;
    case Tray: check(form_.tray); break;
    case Limit: check(form_.limited); break;
    case Revocation: check(form_.revocation); break;
    case Clipboard: check(form_.clipboard); break;
    case Startup: check(form_.startup); break;
    case Categories:
        DrawFolders(canvas);
        if (keyboard_focus_ && focus_ == field) {
            DrawFocusRing(canvas, SkRect::MakeLTRB(15, 99, 565, 257), palette_, 1.5F, 2.0F);
        }
        break;
    case Tabs: {
        const TabIndicatorSpan span{.x = tab_ind_x_.current, .width = tab_ind_w_.current};
        const auto indicator =
            tab_ind_x_.initialized ? std::optional<TabIndicatorSpan>{span} : std::nullopt;
        DrawTabBar(canvas, kBar, kTabs, active_tab_,
                   HitTestTabBar(kBar, kTabs.size(), mouse_x_, mouse_y_), fonts_.ui, palette_,
                   indicator);
        if (keyboard_focus_ && focus_ == field) {
            DrawFocusRing(canvas, kBar, palette_, 2.0F, 0.0F);
        }
        break;
    }
    default: {
        const auto label = field == Reveal && reveal_ ? "Hide" : entry.label;
        const bool pressed = pressed_ == field && hover;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !pressed, pressed,
                          enabled, field == Accept);
        if (keyboard_focus_ && focus_ == field) {
            DrawFocusRing(canvas, rect, palette_);
        }
        break;
    }
    }
}

void SettingsDialog::DrawPage(SkCanvas* canvas) {
    const auto hint = [&](float x, float y, std::string_view value) {
        DrawTextBox(canvas, value, fonts_.ui, palette_.text_secondary, SkRect::MakeXYWH(x, y, 564 - x, 24));
    };
    const auto divider = [&](float y) {
        SkPaint paint;
        paint.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawRect(SkRect::MakeXYWH(16, y, 548, 1), paint);
    };
    switch (active_tab_) {
    case 0:
        divider(108);
        break;
    case 1:
        hint(296, 58, "1 to 16");
        hint(296, 98, "1 to 32");
        divider(140);
        hint(332, 158, "KiB/s across all downloads");
        divider(204);
        break;
    case 3:
        divider(96);
        hint(440, 114, "Port");
        if (form_.Manual()) {
            hint(136, 224, "Saved proxy passwords are protected by Windows.");
        }
        break;
    case 4:
        divider(132);
        hint(16, 148, "Connect installed browser extensions to Rapid Download Manager.");
        hint(200, 190, "Registration takes effect immediately.");
        hint(16, 224, integration_status_);
        break;
    default: break;
    }
    for (const auto& field : kFields) {
        if (Visible(field, active_tab_)) {
            DrawField(canvas, field.id);
        }
    }
}

void SettingsDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    DrawClassicDialogFooter(canvas, width, height, palette_,
                            invalid_ == None || invalid_ == Folder ? error_text_ : "", &fonts_.ui,
                            300);
    DrawPage(canvas);
    if (invalid_ != None) {
        SkPaint outline;
        outline.setStrokeWidth(1);
        outline.setStyle(SkPaint::kStroke_Style);
        outline.setColor(ToSkColor(palette_.status_error));
        canvas->drawRect(InputRect(invalid_).makeOutset(0.5F, 0.5F), outline);
        if (invalid_ == Folder) {
            return;
        }
        auto message = SkRect::MakeXYWH(136, 256, 428, 24);
        if (active_tab_ == 1) {
            message = SkRect::MakeXYWH(16, 264, 548, 24);
        }
        (void)DrawWrappedTextBox(canvas, error_text_, fonts_.ui, palette_.status_error,
                                 SkRect::MakeXYWH(message.x(), message.y(), message.width(),
                                                  std::max(message.height(), 32.0F)),
                                 TextAlign::Left, VerticalAlign::Top);
    }
    DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
