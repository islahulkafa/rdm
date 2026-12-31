#include "ui/windows/properties_dialog.hpp"

#include "base/utf.hpp"
#include "ui/layout/complete_summary.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <array>
#include <string_view>

namespace rdm {
namespace {

constexpr std::array<const char*, 3> kPriorities{"Low", "Normal", "High"};

struct PropDef {
    PropField id;
    SkRect rect;
    const char* label;
    constexpr PropDef(PropField f, SkRect r, const char* l) noexcept : id(f), rect(r), label(l) {}
};

constexpr std::array<PropDef, 14> kPropDefs{{
    {PropField::Url, SkRect::MakeXYWH(112, 84, 412, 26), "Address"},
    {PropField::Referer, SkRect::MakeXYWH(112, 120, 412, 26), "Referer"},
    {PropField::Cookies, SkRect::MakeXYWH(112, 156, 412, 26), "Cookies"},
    {PropField::Checksum, SkRect::MakeXYWH(112, 192, 412, 26), "Checksum"},
    {PropField::Category, SkRect::MakeXYWH(112, 228, 180, 26), "Category"},
    {PropField::Priority, SkRect::MakeXYWH(364, 228, 160, 26), "Priority"},
    {PropField::Speed, SkRect::MakeXYWH(112, 264, 104, 26), "Speed limit"},
    {PropField::Connections, SkRect::MakeXYWH(112, 300, 56, 26), "Connections"},
    {PropField::ConnDown, SkRect::MakeXYWH(172, 300, 24, 26), ""},
    {PropField::ConnUp, SkRect::MakeXYWH(198, 300, 24, 26), ""},
    {PropField::VerifyChecksum, SkRect::MakeXYWH(16, 380, 136, 28), "Verify Checksum..."},
    {PropField::SaveResume, SkRect::MakeXYWH(240, 380, 116, 28), "Save & Resume"},
    {PropField::Save, SkRect::MakeXYWH(364, 380, 76, 28), "Save"},
    {PropField::Cancel, SkRect::MakeXYWH(448, 380, 76, 28), "Cancel"},
},};

[[nodiscard]] const PropDef& PropInfo(PropField field) noexcept {
    for (const auto& def : kPropDefs) {
        if (def.id == field) {
            return def;
        }
    }
    return kPropDefs.front();
}

[[nodiscard]] bool IsFooterButton(PropField field) noexcept {
    return field == PropField::VerifyChecksum || field == PropField::SaveResume ||
           field == PropField::Save || field == PropField::Cancel;
}

[[nodiscard]] bool IsMutatingTextKey(std::uint32_t key, bool ctrl) noexcept {
    if (key == VK_BACK || key == VK_DELETE) {
        return true;
    }
    return ctrl && (key == 'X' || key == 'V' || key == 'Z' || key == 'Y');
}

[[nodiscard]] std::string_view StateName(TaskState st) noexcept {
    switch (st) {
    case TaskState::Queued: return "Queued";
    case TaskState::Starting: return "Starting";
    case TaskState::Downloading: return "Downloading";
    case TaskState::Paused: return "Paused";
    case TaskState::Verifying: return "Verifying";
    case TaskState::Completed: return "Completed";
    case TaskState::Failed: return "Failed";
    case TaskState::Cancelled: return "Cancelled";
    }
    return "Unknown";
}

} // namespace

bool PropertiesDialog::Open(HWND owner, bool dark_title_bar, DownloadId id, DoneCallback on_done,
                            VerifyCallback on_verify) {
    const auto rec = engine_.GetDownloadRecord(id);
    if (!rec.has_value()) {
        return false;
    }
    on_done_ = std::move(on_done);
    on_verify_ = std::move(on_verify);
    form_ = PropertiesForm(*rec, engine_.Settings());
    dropdown_ = {};
    dropdown_field_ = PropField::None;
    pressed_ = PropField::None;
    invalid_ = PropField::None;
    error_text_.clear();
    Focus(form_.Completed() ? PropField::Category : PropField::Url, false);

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
        if (Input(focus_) != nullptr) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (auto* input = Input(focus_); input != nullptr && input->mouse_selecting) {
            (void)HandleTextInputMouseMove(*input, FieldRect(focus_), fonts_.ui, x, false, true);
        }
        bool over_input = false;
        if (!dropdown_.open) {
            for (const auto& def : kPropDefs) {
                if (Input(def.id) != nullptr && Enabled(def.id) &&
                    !(form_.Completed() && def.id == PropField::Connections) &&
                    def.rect.contains(x, y)) {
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
        pressed_ = PropField::None;
        if (auto* input = Input(focus_); input != nullptr) {
            input->mouse_selecting = false;
        }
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
    cb.on_char = [this](std::uint32_t cp) {
        auto* input = Input(focus_);
        if (input == nullptr || form_.Completed() || cp < 0x20U || cp == 0x7FU) {
            return;
        }
        input->InsertChar(cp);
        cursor_visible_ = true;
        invalid_ = PropField::None;
        error_text_.clear();
        host_.RequestRedraw();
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

    const bool ok = host_.Create(L"Download Properties", 540, 416, std::move(cb), std::move(rcb), opts);
    if (ok) {
        host_.Window().ResetCursorTimer(530);
    }
    return ok;
}

void PropertiesDialog::Close() noexcept { host_.Destroy(); }

void PropertiesDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

SkRect PropertiesDialog::FieldRect(PropField field) noexcept {
    return PropInfo(field).rect;
}

TextInputState* PropertiesDialog::Input(PropField field) noexcept {
    switch (field) {
    case PropField::Url: return &form_.url;
    case PropField::Referer: return &form_.referer;
    case PropField::Cookies: return &form_.cookies;
    case PropField::Checksum: return &form_.checksum;
    case PropField::Speed: return &form_.speed;
    case PropField::Connections: return &form_.connections;
    default: return nullptr;
    }
}

bool PropertiesDialog::Visible(PropField field) const noexcept {
    if (field == PropField::SaveResume) {
        return form_.CanResume();
    }
    if (field == PropField::VerifyChecksum) {
        return form_.Completed();
    }
    return field != PropField::None;
}

bool PropertiesDialog::Enabled(PropField field) const noexcept {
    if (!Visible(field)) {
        return false;
    }
    if (form_.Completed()) {
        return field == PropField::Url || field == PropField::Referer ||
               field == PropField::Cookies || field == PropField::Checksum ||
               field == PropField::Category || field == PropField::Save ||
               field == PropField::Cancel || (field == PropField::VerifyChecksum && on_verify_);
    }
    if (field == PropField::Save && !form_.Changed()) {
        return false;
    }
    return true;
}

void PropertiesDialog::Focus(PropField field, bool select_all) {
    if (auto* old = Input(focus_); old != nullptr && field != focus_) {
        old->Blur();
    }
    focus_ = field;
    if (auto* input = Input(field); input != nullptr) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void PropertiesDialog::SelectDropdownOption(std::size_t index) {
    if (dropdown_field_ == PropField::Category) {
        form_.category_index = index;
    } else if (dropdown_field_ == PropField::Priority) {
        form_.priority_index = index;
    }
    invalid_ = PropField::None;
    error_text_.clear();
    dropdown_.Close();
    dropdown_field_ = PropField::None;
}

void PropertiesDialog::Activate(PropField field) {
    switch (field) {
    case PropField::Category:
    case PropField::Priority:
        if (dropdown_.open && dropdown_field_ == field) {
            SelectDropdownOption(dropdown_.selected_index);
            break;
        }
        dropdown_field_ = field;
        if (field == PropField::Category) {
            dropdown_.options = form_.categories;
            dropdown_.selected_index = form_.category_index;
        } else {
            dropdown_.options.assign(kPriorities.begin(), kPriorities.end());
            dropdown_.selected_index = form_.priority_index;
        }
        LayoutDropdownPopup(dropdown_, FromSkRect(FieldRect(field)), 540.0F, 416.0F);
        break;
    case PropField::ConnDown: form_.StepConnections(-1); break;
    case PropField::ConnUp: form_.StepConnections(1); break;
    case PropField::VerifyChecksum:
        if (Enabled(field)) {
            on_verify_(form_.saved.id);
        }
        return;
    case PropField::SaveResume: Save(true); return;
    case PropField::Save: Save(false); return;
    case PropField::Cancel: Close(); return;
    default: return;
    }
    invalid_ = PropField::None;
    error_text_.clear();
}

void PropertiesDialog::Save(bool resume_after) {
    const PropField bad = form_.Invalid();
    if (bad != PropField::None) {
        invalid_ = bad;
        Focus(bad, true);
        switch (bad) {
        case PropField::Url: error_text_ = "Enter a valid HTTP or HTTPS URL."; break;
        case PropField::Speed: error_text_ = "Enter a whole number in KiB/s (0 = unlimited)."; break;
        case PropField::Connections: error_text_ = "Enter 1 to 32 connections."; break;
        default: break;
        }
        return;
    }
    const auto patch = form_.BuildPatch();
    if (!patch.has_value()) {
        return;
    }
    if (form_.Changed()) {
        if (const auto res = engine_.UpdateDownloadProperties(form_.saved.id, *patch); !res) {
            error_text_ = res.error().message;
            return;
        }
    }
    if (resume_after && form_.CanResume()) {
        if (const auto res = engine_.Resume(form_.saved.id); !res) {
            error_text_ = res.error().message;
            return;
        }
    }
    auto cb = std::move(on_done_);
    Close();
    if (cb) {
        cb();
    }
}

void PropertiesDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_ = PropField::None;
    if (dropdown_.open) {
        if (const auto index = dropdown_.HitTestItem(x, y)) {
            SelectDropdownOption(*index);
            return;
        }
        dropdown_.Close();
        const PropField prev = dropdown_field_;
        dropdown_field_ = PropField::None;
        if (prev != PropField::None && FieldRect(prev).contains(x, y)) {
            return;
        }
    }
    for (const auto& def : kPropDefs) {
        if (Visible(def.id) && def.rect.contains(x, y)) {
            if (!Enabled(def.id)) {
                return;
            }
            Focus(def.id, false);
            if (auto* input = Input(def.id); input != nullptr) {
                (void)HandleTextInputMouseDown(*input, def.rect, fonts_.ui, x, y, false, true,
                                               shift);
            } else if (def.id == PropField::Category || def.id == PropField::Priority) {
                Activate(def.id);
            } else {
                pressed_ = def.id;
            }
            return;
        }
    }
}

void PropertiesDialog::MouseUp(float x, float y) {
    if (auto* input = Input(focus_); input != nullptr) {
        input->mouse_selecting = false;
    }
    const PropField released = pressed_;
    pressed_ = PropField::None;
    if (released != PropField::None && Enabled(released) && FieldRect(released).contains(x, y)) {
        Activate(released);
    }
}

void PropertiesDialog::EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift) {
    if (form_.Completed() && IsMutatingTextKey(key, ctrl)) {
        return;
    }
    auto* const hwnd = host_.Window().Hwnd();
    const TextInputKeyCallbacks clipboard{
        .get_clipboard = form_.Completed()
                             ? std::function<std::string()>{}
                             : [hwnd] { return Win32Window::GetClipboardText(hwnd); },
        .set_clipboard =
            [hwnd](std::string_view value) { (void)Win32Window::SetClipboardText(hwnd, value); },
    };
    bool modified = false;
    if (HandleTextInputKey(input, key, ctrl, shift, clipboard, &modified)) {
        cursor_visible_ = true;
        if (modified) {
            invalid_ = PropField::None;
            error_text_.clear();
        }
    }
}

void PropertiesDialog::CycleFocus(bool shift) {
    std::size_t idx = 0;
    for (std::size_t i = 0; i < kPropDefs.size(); ++i) {
        if (kPropDefs.at(i).id == focus_) {
            idx = i;
            break;
        }
    }
    for (std::size_t step = 0; step < kPropDefs.size(); ++step) {
        idx = shift ? ((idx + kPropDefs.size() - 1U) % kPropDefs.size())
                    : ((idx + 1U) % kPropDefs.size());
        const PropField candidate = kPropDefs.at(idx).id;
        if (Enabled(candidate)) {
            Focus(candidate, Input(candidate) != nullptr);
            return;
        }
    }
}

void PropertiesDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
            dropdown_field_ = PropField::None;
        } else {
            Close();
        }
        return;
    }
    if (dropdown_.open && (key == VK_UP || key == VK_DOWN || key == VK_RETURN)) {
        if (key == VK_RETURN) {
            SelectDropdownOption(dropdown_.selected_index);
        } else if (!dropdown_.options.empty()) {
            const std::size_t n = dropdown_.options.size();
            dropdown_.selected_index = (key == VK_DOWN) ? ((dropdown_.selected_index + 1U) % n)
                                                        : ((dropdown_.selected_index + n - 1U) % n);
        }
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        CycleFocus(shift);
        return;
    }
    if (key == VK_RETURN) {
        Enter();
        return;
    }
    if (auto* input = Input(focus_); input != nullptr) {
        EditKey(*input, key, ctrl, shift);
        return;
    }
    if (key == VK_SPACE) {
        Activate(focus_);
    }
}

void PropertiesDialog::Enter() {
    if (focus_ == PropField::VerifyChecksum || focus_ == PropField::Cancel) {
        Activate(focus_);
        return;
    }
    if (focus_ == PropField::SaveResume || (Input(focus_) != nullptr && form_.CanResume())) {
        Save(true);
    } else if (Enabled(PropField::Save)) {
        Save(false);
    } else if (focus_ == PropField::Category || focus_ == PropField::Priority) {
        Activate(focus_);
    }
}

void PropertiesDialog::DrawSingleField(SkCanvas* canvas, PropField id, SkRect rect) {
    const bool enabled = Enabled(id);
    const bool hover = enabled && rect.contains(mouse_x_, mouse_y_);
    if (auto* input = Input(id); input != nullptr) {
        DrawSearchInput(canvas, rect, *input, fonts_.ui, palette_, cursor_visible_, false,
                        !form_.Completed() || id != PropField::Connections);
        return;
    }
    if (id == PropField::Category || id == PropField::Priority) {
        const std::string_view val =
            (id == PropField::Category) ? form_.categories.at(form_.category_index)
                                        : std::string_view(kPriorities.at(form_.priority_index));
        DrawDropdownTrigger(canvas, rect, val, fonts_.ui, palette_, hover,
                            dropdown_.open && dropdown_field_ == id, enabled);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_);
        }
        return;
    }
    if (id == PropField::ConnDown || id == PropField::ConnUp) {
        const bool down = pressed_ == id && hover;
        DrawToolbarButton(canvas, rect, "", fonts_.ui, palette_, hover && !down, down, enabled,
                          false);
        const SkRect ibox = SkRect::MakeXYWH(std::round(rect.centerX() - 6.0F),
                                             std::round(rect.centerY() - 6.0F), 12.0F, 12.0F);
        DrawIcon(canvas, id == PropField::ConnUp ? IconId::ChevronUp : IconId::ChevronDown, ibox,
                 enabled ? palette_.text_primary : palette_.text_muted, 1.6F);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_);
        }
    }
}

void PropertiesDialog::DrawFields(SkCanvas* canvas) {
    for (const auto& def : kPropDefs) {
        if (!Visible(def.id) || IsFooterButton(def.id)) {
            continue;
        }
        if (!std::string_view(def.label).empty()) {
            const bool priority = def.id == PropField::Priority;
            const float x = priority ? 308.0F : 16.0F;
            const float width = priority ? 52.0F : 88.0F;
            DrawTextBox(canvas, def.label, fonts_.ui, palette_.text_secondary,
                        SkRect::MakeXYWH(x, def.rect.top(), width, def.rect.height()),
                        TextAlign::Left, false);
        }
        DrawSingleField(canvas, def.id, def.rect);
    }
}

void PropertiesDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    const FileBadgeVisual badge = ResolveFileBadge(form_.saved.filename, form_.saved.url, palette_);
    DrawFileBadge(canvas, 36.0F, 16.0F, badge, fonts_.ui, palette_, form_.Completed());

    const float hx = 72.0F;
    const float hw = std::max(40.0F, width - hx - 16.0F);
    const std::string title = form_.saved.filename.empty() ? form_.saved.url : form_.saved.filename;
    const float title_h = DrawWrappedTextBox(canvas, title, fonts_.ui, palette_.text_primary,
                                             SkRect::MakeXYWH(hx, 14.0F, hw, 36.0F),
                                             TextAlign::Left, VerticalAlign::Top);

    std::string sub = std::string(StateName(form_.saved.state));
    if (form_.saved.total_size.has_value()) {
        sub += ", " + FormatBytes(*form_.saved.total_size);
    } else if (form_.saved.downloaded_bytes > 0ULL) {
        sub += ", " + FormatBytes(form_.saved.downloaded_bytes);
    }
    if (form_.saved.state == TaskState::Failed && !form_.saved.error_message.empty()) {
        sub += ": " + form_.saved.error_message;
    }
    const ColorRgba sub_color = (form_.saved.state == TaskState::Failed)
                                    ? palette_.status_error
                                    : palette_.text_secondary;
    const float sub_top = std::max(40.0F, 14.0F + title_h + 2.0F);
    (void)DrawWrappedTextBox(canvas, sub, fonts_.ui, sub_color,
                             SkRect::MakeXYWH(hx, sub_top, hw, std::max(0.0F, 70.0F - sub_top)),
                             TextAlign::Left, VerticalAlign::Top);

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(16.0F, 72.5F, width - 16.0F, 72.5F, sep);

    DrawFields(canvas);

    DrawTextBox(canvas, "KiB/s (0 = unlimited)", fonts_.ui, palette_.text_muted,
                SkRect::MakeXYWH(224.0F, 264.0F, 160.0F, 26.0F), TextAlign::Left, false);

    DrawTextBox(canvas, "Save to", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, 336.0F, 88.0F, 20.0F), TextAlign::Left, false);
    const auto save_path = form_.saved.final_path.empty() ? form_.saved.save_dir
                                                          : form_.saved.final_path;
    (void)DrawWrappedTextBox(canvas, WideToUtf8(save_path.wstring()).value_or(""), fonts_.ui,
                             palette_.text_muted, SkRect::MakeXYWH(112.0F, 334.0F, 412.0F, 34.0F),
                             TextAlign::Left, VerticalAlign::Top);

    const float err_max_x = (form_.CanResume() ? PropInfo(PropField::SaveResume).rect.left()
                                               : PropInfo(PropField::Save).rect.left()) -
                            8.0F;
    DrawClassicDialogFooter(canvas, width, height, palette_,
                            form_.Completed() ? std::string_view{} : error_text_, &fonts_.ui,
                            err_max_x);
    if (form_.Completed()) {
        (void)DrawWrappedTextBox(
            canvas, error_text_, fonts_.ui, palette_.status_error,
            SkRect::MakeLTRB(PropInfo(PropField::VerifyChecksum).rect.right() + 8.0F, 378.0F,
                             err_max_x, 410.0F),
            TextAlign::Left, VerticalAlign::Center);
    }

    for (const PropField btn : {PropField::VerifyChecksum, PropField::SaveResume, PropField::Save,
                                PropField::Cancel,}) {
        if (!Visible(btn)) {
            continue;
        }
        const auto& def = PropInfo(btn);
        const bool enabled = Enabled(btn);
        const bool hover = enabled && def.rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_ == btn && hover;
        const bool primary =
            (btn == PropField::SaveResume) || (btn == PropField::Save && !form_.CanResume());
        DrawToolbarButton(canvas, def.rect, def.label, fonts_.ui, palette_, hover && !down, down,
                          enabled, primary);
        if (keyboard_focus_ && focus_ == btn) {
            DrawFocusRing(canvas, def.rect, palette_);
        }
    }

    if (invalid_ != PropField::None) {
        SkPaint err;
        err.setStyle(SkPaint::kStroke_Style);
        err.setStrokeWidth(1.0F);
        err.setColor(ToSkColor(palette_.status_error));
        canvas->drawRect(FieldRect(invalid_).makeOutset(0.5F, 0.5F), err);
    }

    DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
