#include "ui/windows/scheduler_dialog.hpp"

#include "base/utf.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <array>
#include <string_view>

namespace rdm {
namespace {

constexpr std::array<const char*, 5> kActionLabels{"None", "Sleep", "Hibernate", "Shutdown",
                                                   "Run Command",};

struct SchedDef {
    SchedField id;
    SkRect rect;
    const char* label;
    constexpr SchedDef(SchedField f, SkRect r, const char* l) noexcept
        : id(f), rect(r), label(l) {}
};

constexpr std::array<SchedDef, 18> kSchedDefs{{
    {SchedField::Enable, SkRect::MakeXYWH(16, 16, 260, 24), "Enable scheduled queue window"},
    {SchedField::Start, SkRect::MakeXYWH(84, 52, 76, 26), "Start"},
    {SchedField::Stop, SkRect::MakeXYWH(212, 52, 76, 26), "Stop"},
    {SchedField::Sun, SkRect::MakeXYWH(84, 92, 52, 24), "Sun"},
    {SchedField::Mon, SkRect::MakeXYWH(142, 92, 52, 24), "Mon"},
    {SchedField::Tue, SkRect::MakeXYWH(200, 92, 52, 24), "Tue"},
    {SchedField::Wed, SkRect::MakeXYWH(258, 92, 52, 24), "Wed"},
    {SchedField::Thu, SkRect::MakeXYWH(316, 92, 52, 24), "Thu"},
    {SchedField::Fri, SkRect::MakeXYWH(374, 92, 52, 24), "Fri"},
    {SchedField::Sat, SkRect::MakeXYWH(432, 92, 52, 24), "Sat"},
    {SchedField::Action, SkRect::MakeXYWH(84, 128, 176, 26), "On finish"},
    {SchedField::Command, SkRect::MakeXYWH(84, 164, 356, 26), "Command"},
    {SchedField::Browse, SkRect::MakeXYWH(448, 164, 36, 26), "..."},
    {SchedField::StartQueue, SkRect::MakeXYWH(196, 240, 108, 28), "Start Queue"},
    {SchedField::StopQueue, SkRect::MakeXYWH(312, 240, 108, 28), "Stop Queue"},
    {SchedField::Save, SkRect::MakeXYWH(244, 324, 76, 28), "Save"},
    {SchedField::Cancel, SkRect::MakeXYWH(328, 324, 76, 28), "Cancel"},
    {SchedField::Apply, SkRect::MakeXYWH(412, 324, 72, 28), "Apply"},
},};

[[nodiscard]] const SchedDef& SchedInfo(SchedField field) noexcept {
    for (const auto& def : kSchedDefs) {
        if (def.id == field) {
            return def;
        }
    }
    return kSchedDefs.front();
}

[[nodiscard]] int DayIndexFor(SchedField field) noexcept {
    switch (field) {
    case SchedField::Sun: return 0;
    case SchedField::Mon: return 1;
    case SchedField::Tue: return 2;
    case SchedField::Wed: return 3;
    case SchedField::Thu: return 4;
    case SchedField::Fri: return 5;
    case SchedField::Sat: return 6;
    default: return -1;
    }
}

} // namespace

bool SchedulerDialog::Open(HWND owner, bool dark_title_bar) {
    form_ = SchedulerForm(engine_.Settings());
    action_dd_ = DropdownState{};
    action_dd_.id = 1;
    action_dd_.options.assign(kActionLabels.begin(), kActionLabels.end());
    action_dd_.selected_index = form_.action_index;
    pressed_ = SchedField::None;
    invalid_ = SchedField::None;
    error_text_.clear();
    Focus(SchedField::Enable);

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
        if (!action_dd_.open) {
            for (const SchedField f : {SchedField::Start, SchedField::Stop, SchedField::Command}) {
                if (Enabled(f) && FieldRect(f).contains(x, y)) {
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
        pressed_ = SchedField::None;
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
        if (input == nullptr || !Enabled(focus_) || cp < 0x20U || cp == 0x7FU) {
            return;
        }
        input->InsertChar(cp);
        cursor_visible_ = true;
        invalid_ = SchedField::None;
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

    const bool ok = host_.Create(L"Scheduler", 500, 360, std::move(cb), std::move(rcb), opts);
    if (!ok) {
        return false;
    }
    host_.Window().ResetCursorTimer(530);
    return true;
}

void SchedulerDialog::Close() noexcept { host_.Destroy(); }

void SchedulerDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

SkRect SchedulerDialog::FieldRect(SchedField field) noexcept {
    return SchedInfo(field).rect;
}

TextInputState* SchedulerDialog::Input(SchedField field) noexcept {
    switch (field) {
    case SchedField::Start: return &form_.start;
    case SchedField::Stop: return &form_.stop;
    case SchedField::Command: return &form_.command;
    default: return nullptr;
    }
}

bool SchedulerDialog::Enabled(SchedField field) const {
    if (DayIndexFor(field) >= 0) {
        return form_.enabled;
    }
    switch (field) {
    case SchedField::Start:
    case SchedField::Stop:
    case SchedField::Action: return form_.enabled;
    case SchedField::Command:
    case SchedField::Browse: return form_.enabled && form_.IsRunCommand();
    case SchedField::StartQueue: {
        const auto snap = engine_.Snapshot();
        return !snap || !snap->queue_running;
    }
    case SchedField::StopQueue: {
        const auto snap = engine_.Snapshot();
        return snap && snap->queue_running;
    }
    case SchedField::Apply: return form_.Changed();
    default: return field != SchedField::None;
    }
}

void SchedulerDialog::Focus(SchedField field, bool select_all) {
    if (auto* old = Input(focus_); old != nullptr && field != focus_) {
        old->Blur();
    }
    focus_ = field;
    if (auto* input = Input(field); input != nullptr) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void SchedulerDialog::Activate(SchedField field) {
    error_text_.clear();
    invalid_ = SchedField::None;
    if (const int day = DayIndexFor(field); day >= 0) {
        form_.ToggleDay(static_cast<std::size_t>(day));
        return;
    }
    switch (field) {
    case SchedField::Enable: form_.enabled = !form_.enabled; break;
    case SchedField::Action:
        if (action_dd_.open) {
            form_.action_index = action_dd_.selected_index;
            action_dd_.Close();
        } else {
            action_dd_.selected_index = form_.action_index;
            LayoutDropdownPopup(action_dd_, FromSkRect(FieldRect(SchedField::Action)), 500.0F,
                                360.0F);
        }
        break;
    case SchedField::Browse:
        if (const auto path = Win32Window::BrowseFileDialog(
                host_.Window().Hwnd(), L"Select Post-Download Command",
                L"Executables and Scripts (*.exe;*.bat;*.cmd;*.ps1)", L"*.exe;*.bat;*.cmd;*.ps1")) {
            form_.command.SetText(WideToUtf8(path->wstring()).value_or(""));
        }
        break;
    case SchedField::StartQueue: engine_.StartQueue(); break;
    case SchedField::StopQueue: engine_.StopQueue(); break;
    case SchedField::Save: Save(true); return;
    case SchedField::Apply: Save(false); return;
    case SchedField::Cancel: Close(); return;
    default: break;
    }
}

void SchedulerDialog::Save(bool close_after) {
    if (!form_.Changed()) {
        if (close_after) {
            Close();
        }
        return;
    }
    const SchedField bad = form_.Invalid();
    if (bad != SchedField::None) {
        invalid_ = bad;
        Focus(bad == SchedField::Days ? SchedField::Sun : bad, Input(bad) != nullptr);
        switch (bad) {
        case SchedField::Start:
        case SchedField::Stop: error_text_ = "Enter valid 24-hour HH:MM times."; break;
        case SchedField::Days: error_text_ = "Select at least one active day."; break;
        case SchedField::Command: error_text_ = "Enter a post-download command."; break;
        default: break;
        }
        return;
    }
    const auto next = form_.Build(engine_.Settings());
    if (!next.has_value()) {
        return;
    }
    if (const auto res = engine_.UpdateSettings(*next); !res) {
        error_text_ = res.error().message;
        return;
    }
    if (close_after) {
        Close();
        return;
    }
    form_ = SchedulerForm(*next);
    action_dd_.selected_index = form_.action_index;
}

void SchedulerDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_ = SchedField::None;
    if (action_dd_.open) {
        if (const auto index = action_dd_.HitTestItem(x, y)) {
            form_.action_index = *index;
            action_dd_.selected_index = *index;
            action_dd_.Close();
            invalid_ = SchedField::None;
            error_text_.clear();
            return;
        }
        action_dd_.Close();
        if (FieldRect(SchedField::Action).contains(x, y)) {
            return;
        }
    }
    for (const auto& def : kSchedDefs) {
        if (def.rect.contains(x, y)) {
            if (!Enabled(def.id)) {
                return;
            }
            Focus(def.id, false);
            if (auto* input = Input(def.id); input != nullptr) {
                (void)HandleTextInputMouseDown(*input, def.rect, fonts_.ui, x, y, false, true,
                                               shift);
            } else if (def.id == SchedField::Action) {
                Activate(def.id);
            } else {
                pressed_ = def.id;
            }
            return;
        }
    }
}

void SchedulerDialog::MouseUp(float x, float y) {
    if (auto* input = Input(focus_); input != nullptr) {
        input->mouse_selecting = false;
    }
    const SchedField released = pressed_;
    pressed_ = SchedField::None;
    if (released != SchedField::None && Enabled(released) && FieldRect(released).contains(x, y)) {
        Activate(released);
    }
}

void SchedulerDialog::CycleFocus(bool shift) {
    std::size_t idx = 0;
    for (std::size_t i = 0; i < kSchedDefs.size(); ++i) {
        if (kSchedDefs.at(i).id == focus_) {
            idx = i;
            break;
        }
    }
    for (std::size_t step = 0; step < kSchedDefs.size(); ++step) {
        idx = shift ? ((idx + kSchedDefs.size() - 1U) % kSchedDefs.size())
                    : ((idx + 1U) % kSchedDefs.size());
        const SchedField candidate = kSchedDefs.at(idx).id;
        if (Enabled(candidate)) {
            Focus(candidate, Input(candidate) != nullptr);
            return;
        }
    }
}

void SchedulerDialog::EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift) {
    auto* const hwnd = host_.Window().Hwnd();
    const TextInputKeyCallbacks clipboard{
        .get_clipboard = [hwnd] { return Win32Window::GetClipboardText(hwnd); },
        .set_clipboard =
            [hwnd](std::string_view value) { Win32Window::SetClipboardText(hwnd, value); },
    };
    bool modified = false;
    if (HandleTextInputKey(input, key, ctrl, shift, clipboard, &modified)) {
        cursor_visible_ = true;
        if (modified) {
            invalid_ = SchedField::None;
            error_text_.clear();
        }
    }
}

void SchedulerDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        if (action_dd_.open) {
            action_dd_.Close();
        } else {
            Close();
        }
        return;
    }
    if (action_dd_.open && (key == VK_UP || key == VK_DOWN || key == VK_RETURN)) {
        if (key == VK_RETURN) {
            form_.action_index = action_dd_.selected_index;
            action_dd_.Close();
        } else if (!action_dd_.options.empty()) {
            const std::size_t n = action_dd_.options.size();
            action_dd_.selected_index = (key == VK_DOWN) ? ((action_dd_.selected_index + 1U) % n)
                                                         : ((action_dd_.selected_index + n - 1U) % n);
        }
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        CycleFocus(shift);
        return;
    }
    if (key == VK_RETURN) {
        if (focus_ == SchedField::Cancel) {
            Close();
        } else if (focus_ == SchedField::Apply) {
            Save(false);
        } else if (focus_ == SchedField::StartQueue || focus_ == SchedField::StopQueue ||
                   focus_ == SchedField::Browse) {
            Activate(focus_);
        } else {
            Save(true);
        }
        return;
    }
    if (auto* input = Input(focus_); input != nullptr) {
        EditKey(*input, key, ctrl, shift);
        return;
    }
    if (key == VK_SPACE && Enabled(focus_)) {
        Activate(focus_);
    }
}

void SchedulerDialog::DrawSingleField(SkCanvas* canvas, SchedField id, SkRect rect,
                                      const char* label) {
    const bool enabled = Enabled(id);
    const bool hover = enabled && rect.contains(mouse_x_, mouse_y_);
    if (id == SchedField::Enable) {
        DrawCheckbox(canvas, rect, form_.enabled, label, fonts_.ui, palette_);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_, 1.5F, 2.0F);
        }
        return;
    }
    if (const int day = DayIndexFor(id); day >= 0) {
        const bool on =
            (form_.days_mask & static_cast<std::uint8_t>(1U << static_cast<unsigned>(day))) != 0U;
        DrawToolbarButton(canvas, rect, label, fonts_.caption, palette_, hover, false, enabled,
                          on && enabled);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_);
        }
        return;
    }
    if (auto* input = Input(id); input != nullptr) {
        const SkFont& f = (id == SchedField::Command) ? fonts_.ui : fonts_.mono;
        DrawSearchInput(canvas, rect, *input, f, palette_, cursor_visible_, false, enabled);
        return;
    }
    if (id == SchedField::Action) {
        DrawDropdownTrigger(canvas, rect, kActionLabels.at(form_.action_index), fonts_.ui, palette_,
                            hover, action_dd_.open, enabled);
        if (keyboard_focus_ && focus_ == id) {
            DrawFocusRing(canvas, rect, palette_);
        }
        return;
    }
    const bool down = pressed_ == id && hover;
    const bool primary = (id == SchedField::Save);
    DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !down, down, enabled,
                      primary);
    if (keyboard_focus_ && focus_ == id) {
        DrawFocusRing(canvas, rect, palette_);
    }
}

void SchedulerDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    const ColorRgba lbl_col = form_.enabled ? palette_.text_secondary : palette_.text_muted;
    DrawTextBox(canvas, "Start", fonts_.ui, lbl_col, SkRect::MakeXYWH(16.0F, 52.0F, 62.0F, 26.0F),
                TextAlign::Left, false);
    DrawTextBox(canvas, "Stop", fonts_.ui, lbl_col, SkRect::MakeXYWH(172.0F, 52.0F, 36.0F, 26.0F),
                TextAlign::Left, false);
    DrawTextBox(canvas, "Days", fonts_.ui, lbl_col, SkRect::MakeXYWH(16.0F, 92.0F, 62.0F, 24.0F),
                TextAlign::Left, false);
    DrawTextBox(canvas, "On finish", fonts_.ui, lbl_col,
                SkRect::MakeXYWH(16.0F, 128.0F, 62.0F, 26.0F), TextAlign::Left, false);
    const ColorRgba cmd_col =
        (form_.enabled && form_.IsRunCommand()) ? palette_.text_secondary : palette_.text_muted;
    DrawTextBox(canvas, "Command", fonts_.ui, cmd_col,
                SkRect::MakeXYWH(16.0F, 164.0F, 62.0F, 26.0F), TextAlign::Left, false);

    if (const std::string summary = form_.WindowSummary(); !summary.empty()) {
        (void)DrawWrappedTextBox(canvas, summary, fonts_.caption, palette_.text_muted,
                                 SkRect::MakeXYWH(300.0F, 48.0F, 184.0F, 34.0F), TextAlign::Left,
                                 VerticalAlign::Center);
    }

    SkPaint sep;
    sep.setColor(ToSkColor(palette_.border_subtle));
    sep.setStrokeWidth(1.0F);
    canvas->drawLine(16.0F, 212.5F, width - 16.0F, 212.5F, sep);

    const auto snap = engine_.Snapshot();
    const bool running = snap && snap->queue_running;
    DrawTextBox(canvas, running ? "Queue: Running" : "Queue: Stopped", fonts_.ui,
                running ? palette_.status_completed : palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, 240.0F, 172.0F, 28.0F), TextAlign::Left, true);

    DrawClassicDialogFooter(canvas, width, height, palette_, error_text_, &fonts_.ui,
                            SchedInfo(SchedField::Save).rect.left() - 8.0F);

    for (const auto& def : kSchedDefs) {
        DrawSingleField(canvas, def.id, def.rect, def.label);
    }

    if (invalid_ != SchedField::None && invalid_ != SchedField::Days) {
        SkPaint err;
        err.setStyle(SkPaint::kStroke_Style);
        err.setStrokeWidth(1.0F);
        err.setColor(ToSkColor(palette_.status_error));
        canvas->drawRect(FieldRect(invalid_).makeOutset(0.5F, 0.5F), err);
    }
    DrawDropdownPopup(canvas, action_dd_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
