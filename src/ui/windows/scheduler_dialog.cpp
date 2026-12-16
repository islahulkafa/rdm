#include "ui/windows/scheduler_dialog.hpp"

#include "ui/widgets/widgets.hpp"

#include <charconv>
#include <format>
#include <windows.h>

namespace rdm {
namespace {

constexpr std::array<const char*, 7> kDayLabels{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr std::array<const char*, 5> kActionLabels{"None", "Sleep", "Hibernate", "Shutdown",
                                                   "Run Command"};

[[nodiscard]] std::string FormatMinute(std::uint16_t m) {
    const std::uint16_t clamped = static_cast<std::uint16_t>(m % 1440U);
    return std::format("{:02}:{:02}", clamped / 60U, clamped % 60U);
}

[[nodiscard]] std::optional<std::uint16_t> ParseHhMm(std::string_view sv) noexcept {
    const auto colon = sv.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    int hh = -1;
    int mm = -1;
    const auto* a = sv.data();
    if (std::from_chars(a, a + colon, hh).ptr != a + colon) {
        return std::nullopt;
    }
    if (std::from_chars(a + colon + 1U, a + sv.size(), mm).ptr != a + sv.size()) {
        return std::nullopt;
    }
    if (hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(hh * 60 + mm);
}

} // namespace

bool SchedulerDialog::Open(HWND owner, bool dark_title_bar) {
    if (IsOpen()) {
        host_.Window().ShowAndRestore();
        return true;
    }
    const auto s = engine_.Settings().scheduler;
    enabled_ = s.enabled;
    days_mask_ = s.days_mask;
    start_input_.SetText(FormatMinute(s.start_minute));
    start_input_.Blur();
    stop_input_.SetText(FormatMinute(s.stop_minute));
    stop_input_.Blur();
    cmd_input_.SetText(s.post_command);
    cmd_input_.Blur();
    action_dd_ = DropdownState{};
    action_dd_.id = 1;
    action_dd_.options.assign(kActionLabels.begin(), kActionLabels.end());
    action_dd_.selected_index = static_cast<std::size_t>(s.post_action);
    if (action_dd_.selected_index >= action_dd_.options.size()) {
        action_dd_.selected_index = 0;
    }
    error_text_.clear();
    cursor_visible_ = true;

    host_.SetClearColor(palette_.bg_surface);

    auto get_clip = [this]() { return Win32Window::GetClipboardText(host_.Window().Hwnd()); };
    auto set_clip = [this](std::string_view sv) {
        Win32Window::SetClipboardText(host_.Window().Hwnd(), sv);
    };

    Win32Callbacks cb;
    cb.on_cursor_tick = [this]() {
        cursor_visible_ = !cursor_visible_;
        host_.RequestRedraw();
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (start_input_.mouse_selecting) {
            (void)HandleTextInputMouseMove(start_input_, start_rect_, fonts_.ui, x, false, true);
        }
        if (stop_input_.mouse_selecting) {
            (void)HandleTextInputMouseMove(stop_input_, stop_rect_, fonts_.ui, x, false, true);
        }
        if (cmd_input_.mouse_selecting) {
            (void)HandleTextInputMouseMove(cmd_input_, cmd_rect_, fonts_.ui, x, false, true);
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (down) {
            if (action_dd_.open) {
                if (const auto hit = action_dd_.HitTestItem(x, y)) {
                    action_dd_.selected_index = *hit;
                    action_dd_.Close();
                    host_.RequestRedraw();
                    return;
                }
                action_dd_.Close();
            }

            const std::array<std::pair<TextInputState*, SkRect>, 3> inputs{{
                {&start_input_, start_rect_},
                {&stop_input_, stop_rect_},
                {&cmd_input_, cmd_rect_},
            }};
            bool hit_inp = false;
            for (auto& [inp, r] : inputs) {
                if (!r.contains(x, y)) {
                    inp->Blur();
                } else {
                    hit_inp =
                        HandleTextInputMouseDown(*inp, r, fonts_.ui, x, y, false, true, shift);
                }
            }
            if (hit_inp) {
                cursor_visible_ = true;
                host_.Window().ResetCursorTimer(530);
                host_.RequestRedraw();
                return;
            }
            if (action_rect_.contains(x, y)) {
                action_dd_.open = !action_dd_.open;
                if (action_dd_.open) {
                    LayoutDropdownPopup(action_dd_, FromSkRect(action_rect_),
                                        host_.LogicalWidth(), host_.LogicalHeight(), 24.0F);
                }
                host_.RequestRedraw();
                return;
            }
            host_.RequestRedraw();
            return;
        }

        start_input_.mouse_selecting = false;
        stop_input_.mouse_selecting = false;
        cmd_input_.mouse_selecting = false;

        if (enabled_rect_.contains(x, y)) {
            enabled_ = !enabled_;
            host_.RequestRedraw();
            return;
        }
        for (std::size_t d = 0; d < 7U; ++d) {
            if (day_rects_[d].contains(x, y)) {
                days_mask_ ^= static_cast<std::uint8_t>(1U << d);
                host_.RequestRedraw();
                return;
            }
        }
        if (start_queue_btn_.contains(x, y)) {
            engine_.StartQueue();
            host_.RequestRedraw();
        } else if (stop_queue_btn_.contains(x, y)) {
            engine_.StopQueue();
            host_.RequestRedraw();
        } else if (save_btn_.contains(x, y)) {
            Save();
        } else if (cancel_btn_.contains(x, y)) {
            Close();
        }
    };
    cb.on_key = [this, get_clip, set_clip](std::uint32_t vk, bool down, bool ctrl, bool shift,
                                           bool) {
        if (!down) {
            return;
        }
        if (vk == VK_ESCAPE) {
            Close();
            return;
        }
        if (vk == VK_TAB) {
            const std::array<TextInputState*, 3> order{&start_input_, &stop_input_, &cmd_input_};
            (void)CycleTextInputFocus(order, shift);
            cursor_visible_ = true;
            host_.RequestRedraw();
            return;
        }
        if (vk == VK_RETURN) {
            Save();
            return;
        }
        for (auto* inp : {&start_input_, &stop_input_, &cmd_input_}) {
            if (inp->focused &&
                HandleTextInputKey(*inp, vk, ctrl, shift, {get_clip, set_clip}, nullptr)) {
                cursor_visible_ = true;
                host_.RequestRedraw();
                break;
            }
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        if (cp < 0x20U || cp == 0x7FU) {
            return;
        }
        for (auto* inp : {&start_input_, &stop_input_, &cmd_input_}) {
            if (inp->focused) {
                inp->InsertChar(cp);
                cursor_visible_ = true;
                host_.RequestRedraw();
                break;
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

    const bool ok = host_.Create(L"Scheduler", 480, 340, std::move(cb), std::move(rcb), opts);
    if (ok) {
        host_.Window().ResetCursorTimer(530);
    }
    return ok;
}

void SchedulerDialog::Close() noexcept { host_.Destroy(); }

void SchedulerDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void SchedulerDialog::Save() {
    const auto st = ParseHhMm(start_input_.text);
    const auto sp = ParseHhMm(stop_input_.text);
    if (!st || !sp) {
        error_text_ = "Times must be valid 24-hour HH:MM values.";
        host_.RequestRedraw();
        return;
    }
    auto next = engine_.Settings();
    next.scheduler.enabled = enabled_;
    next.scheduler.start_minute = *st;
    next.scheduler.stop_minute = *sp;
    next.scheduler.days_mask = days_mask_;
    next.scheduler.post_action = static_cast<PostQueueAction>(action_dd_.selected_index);
    next.scheduler.post_command = cmd_input_.text;

    if (const auto res = engine_.UpdateSettings(std::move(next)); !res) {
        error_text_ = res.error().message;
        host_.RequestRedraw();
        return;
    }
    Close();
}

void SchedulerDialog::Layout(float width, float height) noexcept {
    const float m = DialogMetrics::kMargin;
    enabled_rect_ = SkRect::MakeXYWH(m, 18.0F, 260.0F, 22.0F);
    start_rect_ = SkRect::MakeXYWH(m + 96.0F, 52.0F, 92.0F, DialogMetrics::kInputH);
    stop_rect_ = SkRect::MakeXYWH(start_rect_.right() + 74.0F, 52.0F, 92.0F,
                                  DialogMetrics::kInputH);

    float dx = m;
    const float dw = (width - m * 2.0F - 36.0F) / 7.0F;
    for (std::size_t i = 0; i < 7U; ++i) {
        day_rects_[i] = SkRect::MakeXYWH(dx, 92.0F, dw, 24.0F);
        dx += dw + 6.0F;
    }

    action_rect_ = SkRect::MakeXYWH(m + 120.0F, 132.0F, 180.0F, DialogMetrics::kInputH);
    cmd_rect_ = SkRect::MakeXYWH(m + 120.0F, 168.0F, width - m * 2.0F - 120.0F,
                                 DialogMetrics::kInputH);

    start_queue_btn_ = SkRect::MakeXYWH(m, 214.0F, 124.0F, DialogMetrics::kButtonH);
    stop_queue_btn_ = SkRect::MakeXYWH(m + 134.0F, 214.0F, 124.0F, DialogMetrics::kButtonH);

    const auto [primary, cancel] = ComputeDialogFooterButtons(width, height, 88.0F, 88.0F);
    save_btn_ = ToSkRect(primary);
    cancel_btn_ = ToSkRect(cancel);
}

void SchedulerDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    DrawCheckbox(canvas, enabled_rect_, enabled_, "Enable scheduled queue window", fonts_.ui_bold,
                 palette_);

    DrawTextBox(canvas, "Start (HH:MM):", fonts_.ui, palette_.text_secondary,
                SkRect::MakeLTRB(DialogMetrics::kMargin, start_rect_.top(),
                                 start_rect_.left() - 6.0F, start_rect_.bottom()),
                TextAlign::Left, false);
    DrawSearchInput(canvas, start_rect_, start_input_, fonts_.mono, palette_, cursor_visible_,
                    false);

    DrawTextBox(canvas, "Stop:", fonts_.ui, palette_.text_secondary,
                SkRect::MakeLTRB(start_rect_.right() + 12.0F, stop_rect_.top(),
                                 stop_rect_.left() - 6.0F, stop_rect_.bottom()),
                TextAlign::Right, false);
    DrawSearchInput(canvas, stop_rect_, stop_input_, fonts_.mono, palette_, cursor_visible_, false);

    for (std::size_t i = 0; i < 7U; ++i) {
        const bool on = (days_mask_ & static_cast<std::uint8_t>(1U << i)) != 0U;
        DrawCheckbox(canvas, day_rects_[i], on, kDayLabels[i], fonts_.caption, palette_);
    }

    DrawTextBox(canvas, "On queue finish:", fonts_.ui, palette_.text_secondary,
                SkRect::MakeLTRB(DialogMetrics::kMargin, action_rect_.top(),
                                 action_rect_.left() - 6.0F, action_rect_.bottom()),
                TextAlign::Left, false);
    DrawDropdownTrigger(canvas, action_rect_,
                        action_dd_.selected_index < action_dd_.options.size()
                            ? action_dd_.options[action_dd_.selected_index]
                            : "None",
                        fonts_.ui, palette_, action_rect_.contains(mouse_x_, mouse_y_),
                        action_dd_.open);

    DrawTextBox(canvas, "Post command:", fonts_.ui, palette_.text_secondary,
                SkRect::MakeLTRB(DialogMetrics::kMargin, cmd_rect_.top(), cmd_rect_.left() - 6.0F,
                                 cmd_rect_.bottom()),
                TextAlign::Left, false);
    DrawSearchInput(canvas, cmd_rect_, cmd_input_, fonts_.ui, palette_, cursor_visible_, false);

    const auto snap = engine_.Snapshot();
    const bool queue_running = snap && snap->queue_running;
    DrawToolbarButton(canvas, start_queue_btn_, "Start Queue", fonts_.ui, palette_,
                      start_queue_btn_.contains(mouse_x_, mouse_y_), false, !queue_running, false);
    DrawToolbarButton(canvas, stop_queue_btn_, "Stop Queue", fonts_.ui, palette_,
                      stop_queue_btn_.contains(mouse_x_, mouse_y_), false, queue_running, false);

    DrawClassicDialogFooter(canvas, width, height, palette_, error_text_, &fonts_.caption,
                            save_btn_.left() - 8.0F);
    DrawToolbarButton(canvas, save_btn_, "Save", fonts_.ui, palette_,
                      save_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts_.ui, palette_,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);

    DrawDropdownPopup(canvas, action_dd_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
