#include "ui/windows/main_window.hpp"

#include "base/utf.hpp"
#include "ui/platform/windows_integration.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <format>
#include <utility>
#include <windows.h>

namespace rdm {
namespace {

constexpr float kMenuBarH = 24.0F;
constexpr float kToolbarH = 66.0F;
constexpr float kNoticeBannerH = 32.0F;
constexpr float kSearchBarH = 28.0F;
constexpr float kSidebarHeaderH = 24.0F;
constexpr float kTreeRowH = 22.0F;
constexpr float kHeaderH = 24.0F;
constexpr float kRowH = 24.0F;
constexpr float kStatusBarH = 22.0F;

constexpr int kTbAddUrl = 1;
constexpr int kTbResume = 2;
constexpr int kTbPause = 3;
constexpr int kTbPauseAll = 4;
constexpr int kTbRemove = 5;
constexpr int kTbDeleteCompleted = 6;
constexpr int kTbOptions = 7;
constexpr int kTbScheduler = 8;
constexpr int kTbStartQueue = 9;
constexpr int kTbStopQueue = 10;

constexpr std::uint32_t kCtxOpenFile = 101;
constexpr std::uint32_t kCtxOpenFolder = 102;
constexpr std::uint32_t kCtxOpenProgress = 103;
constexpr std::uint32_t kCtxResume = 104;
constexpr std::uint32_t kCtxPause = 105;
constexpr std::uint32_t kCtxCopyUrl = 106;
constexpr std::uint32_t kCtxRemove = 107;
constexpr std::uint32_t kCtxAddUrl = 108;
constexpr std::uint32_t kCtxStopAll = 109;
constexpr std::uint32_t kCtxDeleteCompleted = 110;
constexpr std::uint32_t kCtxStartQueue = 111;
constexpr std::uint32_t kCtxStopQueue = 112;
constexpr std::uint32_t kCtxScheduler = 113;
constexpr std::uint32_t kCtxOptions = 114;
constexpr std::uint32_t kCtxAbout = 115;
constexpr std::uint32_t kCtxExit = 116;
constexpr std::uint32_t kCtxToggleSidebar = 117;
constexpr std::uint32_t kCtxToggleSearch = 118;
constexpr std::uint32_t kCtxResetColumns = 119;
constexpr std::uint32_t kCtxBatchAdd = 120;
constexpr std::uint32_t kCtxImportUrls = 121;
constexpr std::uint32_t kCtxExportUrls = 122;
constexpr std::uint32_t kCtxProperties = 123;
constexpr std::uint32_t kCtxPriorityHigh = 124;
constexpr std::uint32_t kCtxPriorityNormal = 125;
constexpr std::uint32_t kCtxPriorityLow = 126;
constexpr std::uint32_t kCtxMoveQueueTop = 127;
constexpr std::uint32_t kCtxSpeedToggle = 128;
constexpr std::uint32_t kCtxSpeedUnlimited = 129;
constexpr std::uint32_t kCtxSpeed512K = 130;
constexpr std::uint32_t kCtxSpeed1M = 131;
constexpr std::uint32_t kCtxSpeed2M = 132;
constexpr std::uint32_t kCtxSpeed5M = 133;
constexpr std::uint32_t kCtxSpeed10M = 134;
constexpr std::uint32_t kCtxRefreshAddress = 135;
constexpr std::uint32_t kCtxMoveQueueUp = 136;
constexpr std::uint32_t kCtxMoveQueueDown = 137;
constexpr std::uint32_t kCtxMoveQueueBottom = 138;
constexpr std::uint32_t kCtxVerifyChecksum = 139;
constexpr std::uint32_t kCtxRetryAllFailed = 140;
constexpr std::uint32_t kCtxQueueOrder = 141;

constexpr std::array<const char*, kTableColumnCount> kColumnHeaders{
    "File Name", "Q", "Size", "Status", "Time left", "Transfer rate", "Last Try Date", "Save to"};

[[nodiscard]] std::string LowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] std::string FileExtensionLower(std::string_view filename) {
    const std::size_t dot = filename.rfind('.');
    if (dot == std::string_view::npos || dot + 1U >= filename.size()) {
        return {};
    }
    return LowerAscii(filename.substr(dot + 1U));
}

[[nodiscard]] std::string FormatEpochTime(std::int64_t sec) {
    if (sec <= 0) {
        return "";
    }
    const std::time_t t = static_cast<std::time_t>(sec);
    std::tm tm_local{};
    if (localtime_s(&tm_local, &t) != 0) {
        return "";
    }
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%b %d %H:%M", &tm_local);
    return buf;
}

[[nodiscard]] std::string StatusTextFor(const DownloadItemSnapshot& item) {
    switch (item.state) {
    case TaskState::Queued:
        if (item.priority == DownloadPriority::High) {
            return "Queued (High)";
        }
        if (item.priority == DownloadPriority::Low) {
            return "Queued (Low)";
        }
        return "Queued";
    case TaskState::Starting:
        return "Connecting...";
    case TaskState::Downloading:
        if (item.total_size && *item.total_size > 0ULL) {
            const double pct =
                100.0 * static_cast<double>(item.downloaded_bytes) /
                static_cast<double>(*item.total_size);
            return std::format("{:.2f}%", std::clamp(pct, 0.0, 100.0));
        }
        return FormatBytes(item.downloaded_bytes);
    case TaskState::Paused:
        if (item.total_size && *item.total_size > 0ULL) {
            const double pct =
                100.0 * static_cast<double>(item.downloaded_bytes) /
                static_cast<double>(*item.total_size);
            return std::format("{:.2f}% (Paused)", std::clamp(pct, 0.0, 100.0));
        }
        return "Paused";
    case TaskState::Verifying:
        return "Verifying...";
    case TaskState::Completed:
        return "Complete";
    case TaskState::Failed:
        return item.error_message.empty() ? "Error" : ("Error: " + item.error_message);
    case TaskState::Cancelled:
        return "Cancelled";
    }
    return "";
}

[[nodiscard]] ColorRgba StatusColorFor(TaskState st, const ThemePalette& p) noexcept {
    switch (st) {
    case TaskState::Downloading:
    case TaskState::Starting:
        return p.status_downloading;
    case TaskState::Completed:
        return p.text_primary;
    case TaskState::Paused:
    case TaskState::Queued:
        return p.text_secondary;
    case TaskState::Verifying:
        return p.status_warning;
    case TaskState::Failed:
    case TaskState::Cancelled:
        return p.status_error;
    }
    return p.text_secondary;
}

[[nodiscard]] bool IsUnfinishedState(TaskState st) noexcept {
    return st != TaskState::Completed;
}

} // namespace

MainWindow::MainWindow(GpuContext& gpu, Engine& engine, const UiFonts& fonts, ThemePalette& palette,
                       UiState& ui_state, MainWindowActions actions) noexcept
    : engine_(engine),
      fonts_(fonts),
      palette_(palette),
      ui_state_(ui_state),
      actions_(std::move(actions)),
      host_(gpu) {
    menu_bar_items_ = {
        {"Tasks", SkRect::MakeEmpty()},
        {"File", SkRect::MakeEmpty()},
        {"Downloads", SkRect::MakeEmpty()},
        {"View", SkRect::MakeEmpty()},
        {"Help", SkRect::MakeEmpty()},
    };
    toolbar_btns_ = {
        {kTbAddUrl, IconId::Plus, "Add URL", "Add a new download URL (Ctrl+N)", IconTone::Green,
         SkRect::MakeEmpty(), {}, true},
        {kTbResume, IconId::CircleDown, "Resume", "Resume selected download(s)", IconTone::Blue,
         SkRect::MakeEmpty(), {}, false},
        {kTbPause, IconId::CircleStop, "Stop", "Stop selected download(s)", IconTone::Red,
         SkRect::MakeEmpty(), {}, false},
        {kTbPauseAll, IconId::StopHand, "Stop All", "Stop all active downloads", IconTone::Red,
         SkRect::MakeEmpty(), {}, true},
        {kTbRemove, IconId::Trash, "Delete", "Remove selected download(s) (Del)", IconTone::Neutral,
         SkRect::MakeEmpty(), {}, false},
        {kTbDeleteCompleted, IconId::TrashCheck, "Delete Comp.", "Remove all completed downloads",
         IconTone::Red, SkRect::MakeEmpty(), {}, true},
        {kTbOptions, IconId::Settings, "Options", "Configure Rapid Download Manager options",
         IconTone::Blue, SkRect::MakeEmpty(), {}, true},
        {kTbScheduler, IconId::Clock, "Scheduler", "Configure download queues and schedule",
         IconTone::Teal, SkRect::MakeEmpty(), {}, true},
        {kTbStartQueue, IconId::QueueStart, "Start Queue", "Start processing the download queue",
         IconTone::Blue, SkRect::MakeEmpty(), {}, true},
        {kTbStopQueue, IconId::QueueStop, "Stop Queue", "Stop processing the download queue",
         IconTone::Red, SkRect::MakeEmpty(), {}, false},
    };
}

ColorRgba MainWindow::ResolveTone(IconTone tone) const noexcept {
    switch (tone) {
    case IconTone::Blue:
        return palette_.icon_blue;
    case IconTone::Green:
        return palette_.icon_green;
    case IconTone::Orange:
        return palette_.icon_orange;
    case IconTone::Red:
        return palette_.icon_red;
    case IconTone::Teal:
        return palette_.icon_teal;
    case IconTone::Neutral:
        return palette_.text_secondary;
    }
    return palette_.text_secondary;
}

bool MainWindow::Create(bool start_hidden, bool dark_title_bar) {
    host_.SetClearColor(palette_.bg_surface);

    auto get_clip = [this]() { return Win32Window::GetClipboardText(host_.Window().Hwnd()); };
    auto set_clip = [this](std::string_view sv) {
        Win32Window::SetClipboardText(host_.Window().Hwnd(), sv);
    };

    Win32Callbacks cb;
    cb.on_wake = [this]() {
        if (actions_.on_wake) {
            actions_.on_wake();
        }
    };
    cb.on_clipboard_update = [this]() {
        if (actions_.on_clipboard_update) {
            actions_.on_clipboard_update();
        }
    };
    cb.on_system_settings_changed = [this]() {
        if (actions_.on_system_settings_changed) {
            actions_.on_system_settings_changed();
        }
    };
    cb.on_drop_files = [this](std::vector<std::filesystem::path> files) {
        if (actions_.on_drop_files) {
            actions_.on_drop_files(std::move(files));
        }
    };
    cb.on_drop_text = [this](std::string txt) {
        if (actions_.on_drop_text) {
            actions_.on_drop_text(std::move(txt));
        }
    };
    cb.on_drag_state = [this](bool active, std::string hint) {
        drag_active_ = active;
        drag_hint_ = std::move(hint);
        host_.RequestRedraw();
    };
    cb.on_tray_command = [this](std::uint32_t cmd) {
        switch (cmd) {
        case kTrayCmdAddUrl:
            if (actions_.on_add_url) {
                actions_.on_add_url("");
            }
            break;
        case kTrayCmdPauseAll:
            engine_.PauseAll();
            break;
        case kTrayCmdResumeQueue:
            engine_.StartQueue();
            break;
        case kTrayCmdToggleClipboard:
            if (actions_.on_toggle_clipboard_monitor) {
                actions_.on_toggle_clipboard_monitor();
            }
            break;
        case kTrayCmdExit:
            if (actions_.on_exit) {
                actions_.on_exit();
            }
            break;
        default:
            break;
        }
    };
    cb.on_close_requested = [this]() {
        SyncUiStateToPlacement();
        if (engine_.Settings().close_to_tray) {
            return true;
        }
        if (actions_.on_exit) {
            actions_.on_exit();
        }
        return false;
    };
    cb.on_destroyed = [this]() { SyncUiStateToPlacement(); };
    cb.on_cursor_tick = [this]() {
        if (search_input_.focused) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_leave = [this]() {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        hovered_menu_bar_idx_.reset();
        hovered_toolbar_id_.reset();
        hovered_sidebar_.reset();
        hovered_row_.reset();
        host_.Window().CancelHoverTimer();
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;

        if (search_bar_visible_ && search_input_.mouse_selecting) {
            (void)HandleTextInputMouseMove(search_input_, search_rect_, fonts_.ui, x, true, true);
            host_.RequestRedraw();
            return;
        }

        if (resizing_sidebar_) {
            const float delta = x - sidebar_resize_start_x_;
            sidebar_width_ = std::clamp(sidebar_resize_start_w_ + delta, 140.0F, 360.0F);
            host_.RequestRedraw();
            return;
        }

        if (table_scroll_.scrollbar_dragging) {
            const UiRect track = ScrollState::ScrollbarTrackRect(FromSkRect(table_body_rect_));
            if (table_scroll_.UpdateScrollbarDrag(track, y)) {
                host_.RequestRedraw();
            }
            return;
        }

        if (resizing_col_.has_value()) {
            const float delta = x - resize_start_x_;
            ResizeTableColumnOrdered(ui_state_.custom_col_widths, col_widths_,
                                     ui_state_.column_order, *resizing_col_,
                                     resize_start_w_ + delta, table_body_rect_.width());
            host_.RequestRedraw();
            return;
        }

        if (drag_col_.has_value()) {
            drag_col_curr_x_ = x;
            if (std::abs(x - drag_col_start_x_) > 6.0F) {
                drag_col_active_ = true;
            }
            host_.RequestRedraw();
            return;
        }

        if (context_menu_open_ && context_menu_rect_.contains(x, y)) {
            hovered_row_.reset();
            hovered_sidebar_.reset();
            hovered_toolbar_id_.reset();
            host_.Window().CancelHoverTimer();
            host_.RequestRedraw();
            return;
        }

        hovered_menu_bar_idx_.reset();
        if (menu_bar_rect_.contains(x, y)) {
            for (std::size_t i = 0; i < menu_bar_items_.size(); ++i) {
                if (menu_bar_items_[i].rect.contains(x, y)) {
                    hovered_menu_bar_idx_ = i;
                    if (context_menu_open_ && active_menu_bar_idx_.has_value() &&
                        *active_menu_bar_idx_ != i) {
                        OpenMenuBarDropdown(i);
                    }
                    break;
                }
            }
        }

        CursorShape shape = CursorShape::Arrow;
        if (search_bar_visible_ && search_rect_.contains(x, y) &&
            !SearchInputClearRect(search_rect_).contains(x, y)) {
            shape = CursorShape::IBeam;
        } else if (ui_state_.sidebar_visible && splitter_rect_.contains(x, y)) {
            shape = CursorShape::SizeWE;
        } else if (table_header_rect_.contains(x, y) &&
                   HitTestColumnDividerOrdered(x - table_header_rect_.left(), col_widths_,
                                               ui_state_.column_order)
                       .has_value()) {
            shape = CursorShape::SizeWE;
        }
        host_.Window().SetCursorShape(shape);

        std::optional<int> new_tb;
        for (const auto& tb : toolbar_btns_) {
            if (tb.rect.contains(x, y)) {
                new_tb = tb.id;
                break;
            }
        }
        if (new_tb != hovered_toolbar_id_) {
            hovered_toolbar_id_ = new_tb;
            host_.Window().CancelHoverTimer();
            if (new_tb.has_value()) {
                tooltip_hover_at_ = std::chrono::steady_clock::now();
                host_.Window().ScheduleHoverTimer(450);
            }
        }

        hovered_sidebar_.reset();
        if (ui_state_.sidebar_visible && sidebar_rect_.contains(x, y)) {
            for (std::size_t i = 0; i < sidebar_nodes_.size(); ++i) {
                if (sidebar_nodes_[i].rect.contains(x, y)) {
                    hovered_sidebar_ = i;
                    break;
                }
            }
        }

        hovered_row_.reset();
        if (table_body_rect_.contains(x, y)) {
            const float rel_y = y - table_body_rect_.top() + table_scroll_.offset_y;
            if (rel_y >= 0.0F) {
                const auto idx = static_cast<std::size_t>(rel_y / kRowH);
                if (idx < filtered_rows_.size()) {
                    hovered_row_ = idx;
                }
            }
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool ctrl,
                                bool shift) {
        if (btn == MouseButton::Right) {
            if (!down) {
                active_menu_bar_idx_.reset();
                if (table_body_rect_.contains(x, y)) {
                    const float rel_y = y - table_body_rect_.top() + table_scroll_.offset_y;
                    const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
                    if (idx < filtered_rows_.size()) {
                        if (!selected_ids_.contains(filtered_rows_[idx].id)) {
                            selected_ids_.clear();
                            selected_ids_.insert(filtered_rows_[idx].id);
                            anchor_id_ = filtered_rows_[idx].id;
                            UpdateToolbarEnablement();
                        }
                        OpenContextMenuAt(x, y);
                    }
                }
            }
            return;
        }
        if (btn != MouseButton::Left) {
            return;
        }

        if (down) {
            if (notice_focus_) {
                notice_focus_.reset();
                host_.RequestRedraw();
            }
            if (menu_bar_rect_.contains(x, y)) {
                for (std::size_t i = 0; i < menu_bar_items_.size(); ++i) {
                    if (menu_bar_items_[i].rect.contains(x, y)) {
                        if (context_menu_open_ && active_menu_bar_idx_.has_value() &&
                            *active_menu_bar_idx_ == i) {
                            context_menu_open_ = false;
                            active_menu_bar_idx_.reset();
                        } else {
                            OpenMenuBarDropdown(i);
                        }
                        host_.RequestRedraw();
                        return;
                    }
                }
            }

            if (context_menu_open_) {
                if (context_menu_rect_.contains(x, y)) {
                    for (const auto& item : context_menu_items_) {
                        if (!item.is_separator && item.rect.contains(x, y)) {
                            const std::uint32_t cmd = item.command_id;
                            context_menu_open_ = false;
                            active_menu_bar_idx_.reset();
                            HandleContextMenuCommand(cmd);
                            host_.RequestRedraw();
                            return;
                        }
                    }
                }
                context_menu_open_ = false;
                active_menu_bar_idx_.reset();
                host_.RequestRedraw();
                return;
            }

            if (const auto action = HitTestNoticeAction(x, y)) {
                search_input_.Blur();
                notice_pressed_ = action;
                host_.RequestRedraw();
                return;
            }

            if (speed_pane_rect_.contains(x, y)) {
                OpenSpeedLimiterMenu(speed_pane_rect_.left(), speed_pane_rect_.top());
                return;
            }

            if (search_bar_visible_) {
                if (search_close_rect_.contains(x, y)) {
                    search_bar_visible_ = false;
                    search_input_.Blur();
                    if (!search_input_.text.empty()) {
                        search_input_.SetText("");
                        RebuildFilteredRows();
                    }
                    host_.RequestRedraw();
                    return;
                }
                if (search_rect_.contains(x, y)) {
                    if (!search_input_.text.empty() &&
                        SearchInputClearRect(search_rect_).contains(x, y)) {
                        search_input_.SetText("");
                        RebuildFilteredRows();
                        host_.RequestRedraw();
                        return;
                    }
                    if (HandleTextInputMouseDown(search_input_, search_rect_, fonts_.ui, x, y, true,
                                                 true, shift)) {
                        cursor_visible_ = true;
                        host_.Window().ResetCursorTimer(530);
                        host_.RequestRedraw();
                        return;
                    }
                } else {
                    search_input_.Blur();
                }
            } else {
                search_input_.Blur();
            }

            if (ui_state_.sidebar_visible && sidebar_close_rect_.contains(x, y)) {
                ui_state_.sidebar_visible = false;
                host_.RequestRedraw();
                return;
            }

            if (ui_state_.sidebar_visible && splitter_rect_.contains(x, y)) {
                resizing_sidebar_ = true;
                sidebar_resize_start_x_ = x;
                sidebar_resize_start_w_ = sidebar_width_;
                return;
            }

            const UiRect track = ScrollState::ScrollbarTrackRect(FromSkRect(table_body_rect_));
            if (table_scroll_.BeginScrollbarDrag(track, x, y)) {
                host_.RequestRedraw();
                return;
            }

            if (table_header_rect_.contains(x, y)) {
                const float local_x = x - table_header_rect_.left();
                if (const auto div = HitTestColumnDividerOrdered(local_x, col_widths_,
                                                                 ui_state_.column_order)) {
                    resizing_col_ = div;
                    resize_start_x_ = x;
                    resize_start_w_ = col_widths_[*div];
                    return;
                }
                if (const auto col = HitTestColumnHeaderOrdered(local_x, col_widths_,
                                                                ui_state_.column_order)) {
                    drag_col_ = col;
                    drag_col_start_x_ = x;
                    drag_col_curr_x_ = x;
                    drag_col_active_ = false;
                    return;
                }
            }

            if (ui_state_.sidebar_visible && sidebar_rect_.contains(x, y)) {
                for (const auto& node : sidebar_nodes_) {
                    if (node.is_folder && node.expander_rect.contains(x, y)) {
                        ToggleSidebarGroup(node.group_id);
                        RebuildFilteredRows();
                        host_.RequestRedraw();
                        return;
                    }
                    if (node.rect.contains(x, y)) {
                        active_filter_ = node.kind;
                        active_category_ = node.category_name;
                        RebuildFilteredRows();
                        host_.RequestRedraw();
                        return;
                    }
                }
            }

            if (table_body_rect_.contains(x, y)) {
                const float rel_y = y - table_body_rect_.top() + table_scroll_.offset_y;
                const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
                if (idx < filtered_rows_.size()) {
                    ApplyRowSelectionClick(idx, ctrl, shift);
                } else if (!ctrl && !shift) {
                    selected_ids_.clear();
                    UpdateToolbarEnablement();
                }
                host_.RequestRedraw();
            }
            return;
        }

        // Mouse up
        if (const auto pressed = std::exchange(notice_pressed_, std::nullopt)) {
            if (HitTestNoticeAction(x, y) == pressed) {
                ActivateNoticeAction(*pressed);
            }
            host_.RequestRedraw();
            return;
        }
        search_input_.mouse_selecting = false;
        resizing_sidebar_ = false;
        table_scroll_.EndScrollbarDrag();
        resizing_col_.reset();

        if (drag_col_.has_value()) {
            const std::size_t dragged = *drag_col_;
            const bool did_drag = drag_col_active_;
            drag_col_.reset();
            drag_col_active_ = false;
            if (did_drag) {
                const auto drop = ComputeColumnDropTarget(
                    x - table_header_rect_.left(), col_widths_, ui_state_.column_order);
                ReorderColumn(ui_state_.column_order, dragged, drop.visual_slot);
            } else {
                if (ui_state_.sort_column == dragged) {
                    ui_state_.sort_ascending = !ui_state_.sort_ascending;
                } else {
                    ui_state_.sort_column = dragged;
                    ui_state_.sort_ascending = true;
                }
                RebuildFilteredRows();
            }
            host_.RequestRedraw();
            return;
        }

        for (const auto& tb : toolbar_btns_) {
            if (tb.enabled && tb.rect.contains(x, y)) {
                DispatchToolbarAction(tb.id);
                return;
            }
        }
    };
    cb.on_capture_lost = [this] {
        if (notice_pressed_) {
            notice_pressed_.reset();
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_double_click = [this](MouseButton btn, float x, float y) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (ui_state_.sidebar_visible && sidebar_rect_.contains(x, y)) {
            for (const auto& node : sidebar_nodes_) {
                if (node.is_folder && node.rect.contains(x, y) &&
                    !node.expander_rect.contains(x, y)) {
                    ToggleSidebarGroup(node.group_id);
                    RebuildFilteredRows();
                    host_.RequestRedraw();
                    return;
                }
            }
            return;
        }
        if (!table_body_rect_.contains(x, y)) {
            return;
        }
        const float rel_y = y - table_body_rect_.top() + table_scroll_.offset_y;
        const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
        if (idx >= filtered_rows_.size()) {
            return;
        }
        const auto& item = filtered_rows_[idx];
        if (item.state == TaskState::Completed && !item.final_path.empty()) {
            (void)ShellOpenFile(item.final_path);
        } else if (actions_.on_open_progress) {
            actions_.on_open_progress(item.id);
        }
    };
    cb.on_mouse_wheel = [this](float delta, float x, float y, bool) {
        if (table_body_rect_.contains(x, y)) {
            table_scroll_.ScrollBy(-delta * kRowH * 2.5F);
            host_.RequestRedraw();
        }
    };
    cb.on_key = [this, get_clip, set_clip](std::uint32_t vk, bool down, bool ctrl, bool shift,
                                           bool alt) {
        if (!down) {
            return;
        }
        if (context_menu_open_) {
            HandleContextMenuKey(vk);
            return;
        }
        if (ctrl && (vk == 'N' || vk == 'n')) {
            DispatchToolbarAction(kTbAddUrl);
            return;
        }
        if (ctrl && (vk == 'B' || vk == 'b')) {
            if (actions_.on_open_batch) {
                actions_.on_open_batch();
            }
            return;
        }
        if (alt && vk == VK_RETURN && !selected_ids_.empty()) {
            const auto sel = SelectedIds();
            if (!sel.empty() && actions_.on_open_properties) {
                actions_.on_open_properties(sel.front());
            }
            return;
        }
        if (ctrl && (vk == 'F' || vk == 'f')) {
            notice_focus_.reset();
            search_bar_visible_ = true;
            search_input_.Focus(true);
            cursor_visible_ = true;
            host_.Window().ResetCursorTimer(530);
            host_.RequestRedraw();
            return;
        }
        if ((crash_notice_visible_ || refresh_filename_) && !context_menu_open_ && !ctrl && !alt) {
            if (vk == VK_TAB) {
                search_input_.Blur();
                CycleNoticeFocus(shift);
                host_.RequestRedraw();
                return;
            }
            if (notice_focus_ && (vk == VK_RETURN || vk == VK_SPACE || vk == VK_ESCAPE)) {
                const bool dismiss = vk == VK_ESCAPE && *notice_focus_ != NoticeAction::CancelRefresh;
                ActivateNoticeAction(dismiss ? NoticeAction::Dismiss : *notice_focus_);
                return;
            }
        }
        if (search_bar_visible_ && search_input_.focused) {
            bool modified = false;
            if (HandleTextInputKey(search_input_, vk, ctrl, shift, {get_clip, set_clip},
                                   &modified)) {
                if (modified) {
                    RebuildFilteredRows();
                }
                cursor_visible_ = true;
                host_.RequestRedraw();
                return;
            }
            if (vk == VK_ESCAPE) {
                if (!search_input_.text.empty()) {
                    search_input_.SetText("");
                    RebuildFilteredRows();
                } else {
                    search_bar_visible_ = false;
                    search_input_.Blur();
                }
                host_.RequestRedraw();
                return;
            }
        }
        if (ctrl && !alt && (vk == 'A' || vk == 'a') && !filtered_rows_.empty()) {
            selected_ids_.clear();
            for (const auto& row : filtered_rows_) {
                selected_ids_.insert(row.id);
            }
            anchor_id_ = filtered_rows_.front().id;
            focused_row_id_ = filtered_rows_.front().id;
            UpdateToolbarEnablement();
            host_.RequestRedraw();
            return;
        }
        if (!ctrl && !alt) {
            std::optional<RowNavKey> nav_key;
            switch (vk) {
            case VK_UP:
                nav_key = RowNavKey::Up;
                break;
            case VK_DOWN:
                nav_key = RowNavKey::Down;
                break;
            case VK_PRIOR:
                nav_key = RowNavKey::PageUp;
                break;
            case VK_NEXT:
                nav_key = RowNavKey::PageDown;
                break;
            case VK_HOME:
                nav_key = RowNavKey::Home;
                break;
            case VK_END:
                nav_key = RowNavKey::End;
                break;
            default:
                break;
            }
            if (nav_key.has_value() && !filtered_rows_.empty()) {
                std::optional<std::size_t> current_idx;
                if (focused_row_id_.has_value()) {
                    for (std::size_t i = 0; i < filtered_rows_.size(); ++i) {
                        if (filtered_rows_[i].id == *focused_row_id_) {
                            current_idx = i;
                            break;
                        }
                    }
                }
                if (!current_idx.has_value() && !selected_ids_.empty()) {
                    for (std::size_t i = 0; i < filtered_rows_.size(); ++i) {
                        if (selected_ids_.contains(filtered_rows_[i].id)) {
                            current_idx = i;
                            break;
                        }
                    }
                }
                const auto page_rows = static_cast<std::size_t>(
                    std::max(1.0F, std::floor(table_body_rect_.height() / kRowH)));
                if (const auto next_idx = ComputeNextRowIndex(current_idx, filtered_rows_.size(),
                                                              page_rows, *nav_key)) {
                    ApplyRowSelectionClick(*next_idx, false, shift);
                    focused_row_id_ = filtered_rows_[*next_idx].id;
                    table_scroll_.offset_y = ScrollOffsetForRow(
                        *next_idx, kRowH, table_scroll_.offset_y, table_body_rect_.height());
                    host_.RequestRedraw();
                    return;
                }
            }
            if (vk == VK_RETURN && !selected_ids_.empty()) {
                const auto sel = SelectedIds();
                if (!sel.empty()) {
                    const DownloadId target_id = focused_row_id_.has_value() &&
                                                         selected_ids_.contains(*focused_row_id_)
                                                     ? *focused_row_id_
                                                     : sel.front();
                    for (const auto& item : filtered_rows_) {
                        if (item.id == target_id) {
                            if (item.state == TaskState::Completed && !item.final_path.empty()) {
                                (void)ShellOpenFile(item.final_path);
                            } else if (actions_.on_open_progress) {
                                actions_.on_open_progress(item.id);
                            }
                            break;
                        }
                    }
                }
                return;
            }
            if ((vk == VK_APPS || (shift && vk == VK_F10)) && !filtered_rows_.empty()) {
                std::size_t target_idx = 0U;
                bool found = false;
                if (focused_row_id_.has_value()) {
                    for (std::size_t i = 0; i < filtered_rows_.size(); ++i) {
                        if (filtered_rows_[i].id == *focused_row_id_) {
                            target_idx = i;
                            found = true;
                            break;
                        }
                    }
                }
                if (!found && !selected_ids_.empty()) {
                    for (std::size_t i = 0; i < filtered_rows_.size(); ++i) {
                        if (selected_ids_.contains(filtered_rows_[i].id)) {
                            target_idx = i;
                            found = true;
                            break;
                        }
                    }
                }
                if (found) {
                    const float ry = table_body_rect_.top() +
                                     (static_cast<float>(target_idx) * kRowH) -
                                     table_scroll_.offset_y + (kRowH * 0.5F);
                    const float menu_y = std::clamp(ry, table_body_rect_.top() + 4.0F,
                                                    table_body_rect_.bottom() - 4.0F);
                    OpenContextMenuAt(table_body_rect_.left() + 36.0F, menu_y);
                    host_.RequestRedraw();
                    return;
                }
            }
            if (vk == VK_ESCAPE && !selected_ids_.empty()) {
                selected_ids_.clear();
                anchor_id_.reset();
                focused_row_id_.reset();
                UpdateToolbarEnablement();
                host_.RequestRedraw();
                return;
            }
        }
        if (vk == VK_DELETE && !selected_ids_.empty()) {
            DispatchToolbarAction(kTbRemove);
        } else if (vk == VK_SPACE && !selected_ids_.empty()) {
            const auto ids = SelectedIds();
            bool any_active = false;
            for (const auto& row : filtered_rows_) {
                if (selected_ids_.contains(row.id) &&
                    (row.state == TaskState::Downloading || row.state == TaskState::Starting ||
                     row.state == TaskState::Queued)) {
                    any_active = true;
                    break;
                }
            }
            for (DownloadId id : ids) {
                if (any_active) {
                    (void)engine_.Pause(id);
                } else {
                    (void)engine_.Resume(id);
                }
            }
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        if (!search_bar_visible_ || !search_input_.focused || cp < 0x20U || cp == 0x7FU) {
            return;
        }
        search_input_.InsertChar(cp);
        RebuildFilteredRows();
        cursor_visible_ = true;
        host_.RequestRedraw();
    };

    HostRenderCallbacks rcb;
    rcb.on_render = [this](SkCanvas* canvas, float w, float h) { RenderOffscreen(canvas, w, h); };

    Win32WindowOptions opts;
    opts.is_main_window = true;
    opts.resizable = true;
    opts.start_hidden = start_hidden;
    opts.dark_title_bar = dark_title_bar;

    const int w = ui_state_.window_w > 0 ? ui_state_.window_w : 1160;
    const int h = ui_state_.window_h > 0 ? ui_state_.window_h : 680;
    const bool ok = host_.Create(L"Rapid Download Manager", w, h, std::move(cb), std::move(rcb),
                                 opts);
    if (ok && ui_state_.has_window_rect) {
        WindowPlacementState ps;
        ps.x = ui_state_.window_x;
        ps.y = ui_state_.window_y;
        ps.width = ui_state_.window_w;
        ps.height = ui_state_.window_h;
        ps.maximized = ui_state_.window_maximized;
        host_.Window().RestorePlacementState(ps);
    }
    if (ok) {
        host_.Window().SetTrayClipboardChecked(engine_.Settings().clipboard_monitor);
        (void)host_.Window().SetClipboardWatcherEnabled(engine_.Settings().clipboard_monitor);
    }
    return ok;
}

void MainWindow::Destroy() noexcept { host_.Destroy(); }

void MainWindow::UpdatePalette(bool dark_title_bar) noexcept {
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void MainWindow::SyncUiStateToPlacement() noexcept {
    if (host_.Window().Hwnd() == nullptr) {
        return;
    }
    const auto ps = host_.Window().GetPlacementState();
    ui_state_.has_window_rect = true;
    ui_state_.window_x = ps.x;
    ui_state_.window_y = ps.y;
    ui_state_.window_w = ps.width;
    ui_state_.window_h = ps.height;
    ui_state_.window_maximized = ps.maximized;
}

void MainWindow::OnSnapshot(std::shared_ptr<const EngineSnapshot> snap, bool force_redraw) {
    if (!snap) {
        return;
    }
    const bool changed = !snapshot_ || snapshot_->seq != snap->seq;
    snapshot_ = std::move(snap);
    if (changed || force_redraw) {
        RebuildFilteredRows();

        std::vector<TaskbarDownloadInput> tb_inputs;
        tb_inputs.reserve(snapshot_->items.size());
        for (const auto& it : snapshot_->items) {
            tb_inputs.push_back(TaskbarDownloadInput{
                it.state == TaskState::Downloading || it.state == TaskState::Starting,
                it.state == TaskState::Paused,
                it.state == TaskState::Failed,
                it.state == TaskState::Completed,
                it.downloaded_bytes,
                it.total_size.value_or(0ULL),
            });
        }
        const auto summary = ComputeTaskbarProgress(tb_inputs);
        host_.Window().SetTaskbarProgress(summary.mode, summary.completed, summary.total);
    }
    if ((changed || force_redraw) && host_.Window().IsVisible()) {
        host_.RequestRedraw();
    }
}

std::vector<DownloadId> MainWindow::SelectedIds() const {
    std::vector<DownloadId> out;
    out.reserve(selected_ids_.size());
    for (const auto& row : filtered_rows_) {
        if (selected_ids_.contains(row.id)) {
            out.push_back(row.id);
        }
    }
    return out;
}

void MainWindow::UpdateToolbarEnablement() {
    bool can_resume = false;
    bool can_pause = false;
    const bool has_sel = !selected_ids_.empty();
    for (const auto& row : filtered_rows_) {
        if (!selected_ids_.contains(row.id)) {
            continue;
        }
        if (row.state == TaskState::Paused || row.state == TaskState::Failed) {
            can_resume = true;
        }
        if (row.state == TaskState::Downloading || row.state == TaskState::Starting ||
            row.state == TaskState::Queued) {
            can_pause = true;
        }
    }
    const bool queue_running = snapshot_ && snapshot_->queue_running;
    for (auto& tb : toolbar_btns_) {
        if (tb.id == kTbResume) {
            tb.enabled = can_resume;
        } else if (tb.id == kTbPause) {
            tb.enabled = can_pause;
        } else if (tb.id == kTbRemove) {
            tb.enabled = has_sel;
        } else if (tb.id == kTbStartQueue) {
            tb.enabled = !queue_running;
        } else if (tb.id == kTbStopQueue) {
            tb.enabled = queue_running;
        }
    }
}

void MainWindow::ToggleSidebarGroup(int group_id) {
    switch (group_id) {
    case 0:
        expand_all_ = !expand_all_;
        break;
    case 1:
        expand_unfinished_ = !expand_unfinished_;
        break;
    case 2:
        expand_finished_ = !expand_finished_;
        break;
    case 3:
        expand_queues_ = !expand_queues_;
        break;
    default:
        break;
    }
}

void MainWindow::RebuildFilteredRows() {
    filtered_rows_.clear();
    if (!snapshot_) {
        sidebar_nodes_.clear();
        UpdateToolbarEnablement();
        return;
    }

    if (!active_category_.empty()) {
        const auto settings = engine_.Settings();
        if (std::ranges::none_of(settings.categories, [this](const CategoryRule& rule) {
                return rule.name == active_category_;
            })) {
            active_filter_ = SidebarFilterKind::All;
            active_category_.clear();
        }
    }
    const std::string q = LowerAscii(search_input_.text);
    for (const auto& it : snapshot_->items) {
        bool match_filter = true;
        switch (active_filter_) {
        case SidebarFilterKind::All:
            break;
        case SidebarFilterKind::Unfinished:
            match_filter = IsUnfinishedState(it.state);
            break;
        case SidebarFilterKind::Finished:
            match_filter = (it.state == TaskState::Completed);
            break;
        case SidebarFilterKind::QueueMain:
            match_filter = (it.state == TaskState::Queued || it.state == TaskState::Downloading ||
                            it.state == TaskState::Starting);
            break;
        }
        if (match_filter && !active_category_.empty()) {
            match_filter = (it.category == active_category_);
        }
        if (!match_filter) {
            continue;
        }
        if (!q.empty()) {
            const std::string name_l = LowerAscii(it.filename);
            const std::string url_l = LowerAscii(it.url);
            const std::string dir_l = LowerAscii(WideToUtf8(it.save_dir.wstring()).value_or(""));
            if (name_l.find(q) == std::string::npos && url_l.find(q) == std::string::npos &&
                dir_l.find(q) == std::string::npos) {
                continue;
            }
        }
        filtered_rows_.push_back(it);
    }

    const std::size_t scol = ui_state_.sort_column;
    const bool asc = ui_state_.sort_ascending;
    std::stable_sort(filtered_rows_.begin(), filtered_rows_.end(),
                     [scol, asc](const DownloadItemSnapshot& a, const DownloadItemSnapshot& b) {
                         int cmp = 0;
                         switch (scol) {
                         case 0:
                             cmp = a.filename.compare(b.filename);
                             break;
                         case 1:
                         case 3:
                             cmp = (static_cast<int>(a.state) < static_cast<int>(b.state))
                                       ? -1
                                       : ((static_cast<int>(a.state) > static_cast<int>(b.state))
                                              ? 1
                                              : 0);
                             break;
                         case 2: {
                             const auto sa = a.total_size.value_or(a.downloaded_bytes);
                             const auto sb = b.total_size.value_or(b.downloaded_bytes);
                             cmp = (sa < sb) ? -1 : ((sa > sb) ? 1 : 0);
                             break;
                         }
                         case 4: {
                             const auto ea = a.eta_seconds.value_or(UINT64_MAX);
                             const auto eb = b.eta_seconds.value_or(UINT64_MAX);
                             cmp = (ea < eb) ? -1 : ((ea > eb) ? 1 : 0);
                             break;
                         }
                         case 5:
                             cmp = (a.speed_bps < b.speed_bps) ? -1
                                                               : ((a.speed_bps > b.speed_bps) ? 1
                                                                                              : 0);
                             break;
                         case 6:
                             cmp = (a.last_try_epoch_sec < b.last_try_epoch_sec)
                                       ? -1
                                       : ((a.last_try_epoch_sec > b.last_try_epoch_sec) ? 1 : 0);
                             break;
                         case 7:
                             cmp = a.save_dir.compare(b.save_dir);
                             break;
                         default:
                             break;
                         }
                         if (cmp == 0) {
                             return asc ? (a.id < b.id) : (a.id > b.id);
                         }
                         return asc ? (cmp < 0) : (cmp > 0);
                     });

    const auto settings = engine_.Settings();
    auto category_icon = [](std::string_view name) -> std::pair<IconId, IconTone> {
        if (name == "Compressed") {
            return {IconId::FileArchive, IconTone::Orange};
        }
        if (name == "Documents") {
            return {IconId::FileText, IconTone::Blue};
        }
        if (name == "Music") {
            return {IconId::FileAudio, IconTone::Blue};
        }
        if (name == "Programs") {
            return {IconId::FileProgram, IconTone::Teal};
        }
        if (name == "Video") {
            return {IconId::FileVideo, IconTone::Blue};
        }
        return {IconId::Folder, IconTone::Orange};
    };

    auto push_category_children = [&](SidebarFilterKind kind, bool parent_has_next_sibling) {
        std::vector<const CategoryRule*> cats;
        for (const auto& c : settings.categories) {
            if (c.name != "General") {
                cats.push_back(&c);
            }
        }
        const std::uint32_t mask = parent_has_next_sibling ? 1U : 0U;
        for (std::size_t i = 0; i < cats.size(); ++i) {
            const auto [ic, tone] = category_icon(cats[i]->name);
            const bool last = (i + 1U == cats.size());
            sidebar_nodes_.push_back({kind, cats[i]->name, cats[i]->name, ic, tone, 1, mask, last,
                                      false, false, -1, {}, {}});
        }
    };

    sidebar_nodes_.clear();
    sidebar_nodes_.push_back({SidebarFilterKind::All, "All Downloads", "", IconId::Folder,
                              IconTone::Orange, 0, 0, false, true, expand_all_, 0, {}, {}});
    if (expand_all_) {
        push_category_children(SidebarFilterKind::All, true);
    }
    sidebar_nodes_.push_back({SidebarFilterKind::Unfinished, "Unfinished", "", IconId::Folder,
                              IconTone::Green, 0, 0, false, true, expand_unfinished_, 1, {}, {}});
    if (expand_unfinished_) {
        push_category_children(SidebarFilterKind::Unfinished, true);
    }
    sidebar_nodes_.push_back({SidebarFilterKind::Finished, "Finished", "", IconId::FolderCheck,
                              IconTone::Blue, 0, 0, false, true, expand_finished_, 2, {}, {}});
    if (expand_finished_) {
        push_category_children(SidebarFilterKind::Finished, true);
    }
    sidebar_nodes_.push_back({SidebarFilterKind::QueueMain, "Queues", "", IconId::Queue,
                              IconTone::Orange, 0, 0, true, true, expand_queues_, 3, {}, {}});
    if (expand_queues_) {
        sidebar_nodes_.push_back({SidebarFilterKind::QueueMain, "Main Download Queue", "",
                                  IconId::QueueStart, IconTone::Blue, 1, 0, true, false, false, -1,
                                  {}, {}});
    }

    UpdateToolbarEnablement();
}

void MainWindow::Layout(float width, float height) {
    menu_bar_rect_ = SkRect::MakeXYWH(0.0F, 0.0F, width, kMenuBarH);
    float mx = 4.0F;
    for (auto& item : menu_bar_items_) {
        const float tw =
            fonts_.ui.measureText(item.label.data(), item.label.size(), SkTextEncoding::kUTF8);
        const float mw = std::ceil(tw) + 16.0F;
        item.rect = SkRect::MakeXYWH(mx, 1.0F, mw, kMenuBarH - 2.0F);
        mx += mw;
    }

    toolbar_rect_ = SkRect::MakeXYWH(0.0F, kMenuBarH, width, kToolbarH);
    float tx = 6.0F;
    const float btn_w = std::clamp((width - 28.0F) / static_cast<float>(toolbar_btns_.size()),
                                   64.0F, 78.0F);
    const float btn_h = kToolbarH - 8.0F;
    for (auto& tb : toolbar_btns_) {
        tb.rect = SkRect::MakeXYWH(tx, kMenuBarH + 4.0F, btn_w, btn_h);
        tx += btn_w + 2.0F;
    }

    const float toolbar_bottom = toolbar_rect_.bottom();
    crash_banner_rect_ = SkRect::MakeEmpty();
    crash_open_rect_ = SkRect::MakeEmpty();
    crash_dismiss_rect_ = SkRect::MakeEmpty();
    if (crash_notice_visible_) {
        crash_banner_rect_ = SkRect::MakeXYWH(0.0F, toolbar_bottom, width, kNoticeBannerH);
        crash_dismiss_rect_ = SkRect::MakeXYWH(width - 82.0F, toolbar_bottom + 4.0F, 74.0F, 24.0F);
        crash_open_rect_ = SkRect::MakeXYWH(crash_dismiss_rect_.left() - 116.0F,
                                          toolbar_bottom + 4.0F, 110.0F, 24.0F);
    }
    float content_top = toolbar_bottom + (crash_notice_visible_ ? kNoticeBannerH : 0.0F);
    refresh_banner_rect_ = SkRect::MakeEmpty();
    refresh_cancel_rect_ = SkRect::MakeEmpty();
    if (refresh_filename_) {
        refresh_banner_rect_ = SkRect::MakeXYWH(0.0F, content_top, width, kNoticeBannerH);
        refresh_cancel_rect_ = SkRect::MakeXYWH(width - 82.0F, content_top + 4.0F, 74.0F, 24.0F);
        content_top += kNoticeBannerH;
    }
    const float content_bot = std::max(content_top + 48.0F, height - kStatusBarH);
    status_rect_ = SkRect::MakeLTRB(0.0F, height - kStatusBarH, width, height);

    const float max_sb = std::max(140.0F, width - 320.0F);
    const float sb_w = ui_state_.sidebar_visible ? std::clamp(sidebar_width_, 140.0F, max_sb) : 0.0F;

    if (ui_state_.sidebar_visible) {
        sidebar_frame_rect_ = SkRect::MakeLTRB(0.0F, content_top, sb_w, content_bot);
        sidebar_header_rect_ = SkRect::MakeLTRB(0.0F, content_top, sb_w - 1.0F,
                                                content_top + kSidebarHeaderH);
        sidebar_close_rect_ = SkRect::MakeXYWH(sidebar_header_rect_.right() - 20.0F,
                                               sidebar_header_rect_.top() + 3.0F, 16.0F, 16.0F);
        sidebar_rect_ = SkRect::MakeLTRB(0.0F, sidebar_header_rect_.bottom(), sb_w - 1.0F,
                                         content_bot);
        splitter_rect_ =
            SkRect::MakeLTRB(sb_w - 3.0F, content_top, sb_w + 3.0F, content_bot);

        float sy = sidebar_rect_.top() + 3.0F;
        for (auto& node : sidebar_nodes_) {
            node.rect =
                SkRect::MakeXYWH(sidebar_rect_.left() + 2.0F, sy,
                                 std::max(0.0F, sidebar_rect_.width() - 4.0F), kTreeRowH);
            const float cur_x =
                std::floor(node.rect.left() + 4.0F + static_cast<float>(node.depth) * 16.0F + 7.0F) +
                0.5F;
            const float mid_y = std::floor(sy + kTreeRowH * 0.5F) + 0.5F;
            node.expander_rect = SkRect::MakeXYWH(cur_x - 7.0F, mid_y - 7.0F, 14.0F, 14.0F);
            sy += kTreeRowH;
        }
    } else {
        sidebar_frame_rect_ = SkRect::MakeEmpty();
        sidebar_header_rect_ = SkRect::MakeEmpty();
        sidebar_close_rect_ = SkRect::MakeEmpty();
        sidebar_rect_ = SkRect::MakeEmpty();
        splitter_rect_ = SkRect::MakeEmpty();
    }

    const float right_x = sb_w;
    const float right_r = std::max(right_x + 200.0F, width);
    float table_frame_top = content_top;

    if (search_bar_visible_) {
        search_bar_rect_ = SkRect::MakeLTRB(right_x, content_top, right_r, content_top + kSearchBarH);
        const float sw = std::clamp(search_bar_rect_.width() - 130.0F, 140.0F, 300.0F);
        search_rect_ = SkRect::MakeXYWH(search_bar_rect_.left() + 6.0F,
                                        search_bar_rect_.top() + 2.0F, sw, kSearchBarH - 4.0F);
        search_close_rect_ = SkRect::MakeXYWH(search_bar_rect_.right() - 22.0F,
                                              search_bar_rect_.centerY() - 9.0F, 18.0F, 18.0F);
        table_frame_top = search_bar_rect_.bottom();
    } else {
        search_bar_rect_ = SkRect::MakeEmpty();
        search_rect_ = SkRect::MakeEmpty();
        search_close_rect_ = SkRect::MakeEmpty();
    }

    table_frame_rect_ = SkRect::MakeLTRB(right_x, table_frame_top, right_r, content_bot);
    table_header_rect_ =
        SkRect::MakeLTRB(right_x, table_frame_top, right_r, table_frame_top + kHeaderH);
    table_body_rect_ = SkRect::MakeLTRB(right_x, table_header_rect_.bottom(), right_r, content_bot);

    if (ui_state_.custom_col_widths[1] > 48.0F) {
        ui_state_.custom_col_widths.fill(0.0F);
    }

    col_widths_ = ComputeTableColumnWidths(
        std::max(100.0F, table_body_rect_.width() - table_scroll_.ScrollbarInset()),
        ui_state_.custom_col_widths, ui_state_.visible_cols);

    table_scroll_.SetBounds(static_cast<float>(filtered_rows_.size()) * kRowH,
                            table_body_rect_.height());
}

void MainWindow::SetCrashNotice(const std::optional<CrashNotice>& notice) {
    crash_notice_visible_ = notice.has_value();
    notice_focus_.reset();
    notice_pressed_.reset();
    host_.RequestRedraw();
}

void MainWindow::SetRefreshNotice(std::optional<std::string> filename) {
    refresh_filename_ = std::move(filename);
    notice_focus_.reset();
    notice_pressed_.reset();
    host_.RequestRedraw();
}

void MainWindow::CycleNoticeFocus(bool reverse) {
    std::array<std::optional<NoticeAction>, 4> order{};
    std::size_t count = 1;
    if (crash_notice_visible_) {
        order.at(count++) = NoticeAction::Open;
        order.at(count++) = NoticeAction::Dismiss;
    }
    if (refresh_filename_) {
        order.at(count++) = NoticeAction::CancelRefresh;
    }
    const auto current = std::ranges::find(order, notice_focus_);
    const auto index = static_cast<std::size_t>(current - order.begin());
    notice_focus_ = order.at((index + (reverse ? count - 1 : 1)) % count);
}

std::optional<MainWindow::NoticeAction>
MainWindow::HitTestNoticeAction(float x, float y) const noexcept {
    if (refresh_filename_ && refresh_cancel_rect_.contains(x, y)) {
        return NoticeAction::CancelRefresh;
    }
    if (crash_notice_visible_) {
        if (crash_open_rect_.contains(x, y)) {
            return NoticeAction::Open;
        }
        if (crash_dismiss_rect_.contains(x, y)) {
            return NoticeAction::Dismiss;
        }
    }
    return std::nullopt;
}

void MainWindow::ActivateNoticeAction(NoticeAction action) {
    if (action == NoticeAction::CancelRefresh) {
        if (actions_.on_cancel_refresh_address) {
            actions_.on_cancel_refresh_address();
        }
    } else if (action == NoticeAction::Dismiss) {
        SetCrashNotice(std::nullopt);
    } else if (actions_.on_open_crashes) {
        actions_.on_open_crashes();
    }
}

void MainWindow::DispatchToolbarAction(int id) {
    const auto sel = SelectedIds();
    switch (id) {
    case kTbAddUrl:
        if (actions_.on_add_url) {
            actions_.on_add_url("");
        }
        break;
    case kTbResume:
        for (DownloadId did : sel) {
            (void)engine_.Resume(did);
        }
        break;
    case kTbPause:
        for (DownloadId did : sel) {
            (void)engine_.Pause(did);
        }
        break;
    case kTbPauseAll:
        engine_.PauseAll();
        break;
    case kTbRemove:
        if (!sel.empty() && actions_.on_request_remove) {
            actions_.on_request_remove(sel);
        }
        break;
    case kTbDeleteCompleted:
        engine_.DeleteCompleted();
        break;
    case kTbOptions:
        if (actions_.on_open_settings) {
            actions_.on_open_settings();
        }
        break;
    case kTbScheduler:
        if (actions_.on_open_scheduler) {
            actions_.on_open_scheduler();
        }
        break;
    case kTbStartQueue:
        engine_.StartQueue();
        break;
    case kTbStopQueue:
        engine_.StopQueue();
        break;
    default:
        break;
    }
}

void MainWindow::OpenMenuBarDropdown(std::size_t menu_idx) {
    if (menu_idx >= menu_bar_items_.size()) {
        return;
    }
    context_menu_items_.clear();
    switch (menu_idx) {
    case 0: // Tasks
        context_menu_items_ = {
            {"Add new download...  Ctrl+N", IconId::Plus, kCtxAddUrl, false, false, false, false,
             {}, {}},
            {"Add batch download...  Ctrl+B", IconId::Layers, kCtxBatchAdd, false, false, false,
             false, {}, {}},
            {"Import URLs...", IconId::Folder, kCtxImportUrls, false, false, false, false, {}, {}},
            {"Export URLs...", IconId::Copy, kCtxExportUrls, false, false, false, false, {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {"Exit", std::nullopt, kCtxExit, false, false, false, false, {}, {}},
        };
        break;
    case 1: // File
        context_menu_items_ = {
            {"Open File", IconId::FileText, kCtxOpenFile, false, false, false, false, {}, {}},
            {"Open Containing Folder", IconId::Folder, kCtxOpenFolder, false, false, false, false,
             {}, {}},
            {"Copy URL", IconId::Copy, kCtxCopyUrl, false, false, false, false, {}, {}},
            {"Properties...  Alt+Enter", IconId::Info, kCtxProperties, false, false, false, false,
             {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {"Remove...  Del", IconId::Trash, kCtxRemove, false, true, false, false, {}, {}},
        };
        break;
    case 2: { // Downloads
        const std::uint64_t cur_lim = engine_.Settings().global_speed_limit_bps;
        context_menu_items_ = {
            {"Resume", IconId::CircleDown, kCtxResume, false, false, false, false, {}, {}},
            {"Stop", IconId::CircleStop, kCtxPause, false, false, false, false, {}, {}},
            {"Stop All", IconId::StopHand, kCtxStopAll, false, false, false, false, {}, {}},
            {"Retry All Failed", IconId::Refresh, kCtxRetryAllFailed, false, false, false, false,
             {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {"Delete Completed", IconId::TrashCheck, kCtxDeleteCompleted, false, false, false,
             false, {}, {}},
            {"Start Queue", IconId::QueueStart, kCtxStartQueue, false, false, false, false, {}, {}},
            {"Stop Queue", IconId::QueueStop, kCtxStopQueue, false, false, false, false, {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {cur_lim > 0ULL ? "Turn Off Speed Limiter" : "Turn On Speed Limiter",
             IconId::SpeedLimit, kCtxSpeedToggle, false, false, true, cur_lim > 0ULL, {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {"Scheduler...", IconId::Clock, kCtxScheduler, false, false, false, false, {}, {}},
            {"Options...", IconId::Settings, kCtxOptions, false, false, false, false, {}, {}},
        };
        break;
    }
    case 3: // View
        context_menu_items_ = {
            {"Categories Panel", std::nullopt, kCtxToggleSidebar, false, false, true,
             ui_state_.sidebar_visible, {}, {}},
            {"Find / Filter  Ctrl+F", std::nullopt, kCtxToggleSearch, false, false, true,
             search_bar_visible_, {}, {}},
            {"", std::nullopt, 0, true, false, false, false, {}, {}},
            {"Reset Column Widths", std::nullopt, kCtxResetColumns, false, false, false, false, {},
             {}},
        };
        break;
    case 4: // Help
        context_menu_items_ = {
            {"About Rapid Download Manager...", IconId::Info, kCtxAbout, false, false, false, false,
             {}, {}},
        };
        break;
    default:
        return;
    }

    const SkRect& anchor = menu_bar_items_[menu_idx].rect;
    LayoutContextMenu(context_menu_items_, context_menu_rect_, anchor.left(), kMenuBarH,
                      host_.LogicalWidth(), host_.LogicalHeight(), fonts_.ui, 190.0F);
    active_menu_bar_idx_ = menu_idx;
    context_menu_focus_.reset();
    context_menu_open_ = true;
}

void MainWindow::ApplyRowSelectionClick(std::size_t row_idx, bool ctrl, bool shift) {
    const DownloadId clicked_id = filtered_rows_[row_idx].id;
    if (shift && anchor_id_.has_value()) {
        std::optional<std::size_t> anchor_idx;
        for (std::size_t i = 0; i < filtered_rows_.size(); ++i) {
            if (filtered_rows_[i].id == *anchor_id_) {
                anchor_idx = i;
                break;
            }
        }
        if (anchor_idx.has_value()) {
            selected_ids_.clear();
            const auto lo = std::min(*anchor_idx, row_idx);
            const auto hi = std::max(*anchor_idx, row_idx);
            for (std::size_t i = lo; i <= hi; ++i) {
                selected_ids_.insert(filtered_rows_[i].id);
            }
            focused_row_id_ = clicked_id;
            UpdateToolbarEnablement();
            return;
        }
    }
    if (ctrl) {
        if (selected_ids_.contains(clicked_id)) {
            selected_ids_.erase(clicked_id);
        } else {
            selected_ids_.insert(clicked_id);
        }
    } else {
        selected_ids_.clear();
        selected_ids_.insert(clicked_id);
    }
    anchor_id_ = clicked_id;
    focused_row_id_ = clicked_id;
    UpdateToolbarEnablement();
}

void MainWindow::OpenSpeedLimiterMenu(float x, float y) {
    const std::uint64_t cur_lim = engine_.Settings().global_speed_limit_bps;
    context_menu_items_ = {
        {cur_lim > 0ULL ? "Turn Off Speed Limiter" : "Turn On Speed Limiter", IconId::SpeedLimit,
         kCtxSpeedToggle, false, false, true, cur_lim > 0ULL, {}, {}},
        {"", std::nullopt, 0, true, false, false, false, {}, {}},
        {"Unlimited", std::nullopt, kCtxSpeedUnlimited, false, false, true, cur_lim == 0ULL, {}, {}},
        {"512 KiB/s", std::nullopt, kCtxSpeed512K, false, false, true, cur_lim == 524288ULL, {}, {}},
        {"1 MiB/s", std::nullopt, kCtxSpeed1M, false, false, true, cur_lim == 1048576ULL, {}, {}},
        {"2 MiB/s", std::nullopt, kCtxSpeed2M, false, false, true, cur_lim == 2097152ULL, {}, {}},
        {"5 MiB/s", std::nullopt, kCtxSpeed5M, false, false, true, cur_lim == 5242880ULL, {}, {}},
        {"10 MiB/s", std::nullopt, kCtxSpeed10M, false, false, true, cur_lim == 10485760ULL, {},
         {}},
    };
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y - 210.0F, host_.LogicalWidth(),
                      host_.LogicalHeight(), fonts_.ui, 180.0F);
    active_menu_bar_idx_.reset();
    context_menu_focus_.reset();
    context_menu_open_ = true;
    host_.RequestRedraw();
}

void MainWindow::OpenContextMenuAt(float x, float y) {
    if (selected_ids_.empty()) {
        return;
    }
    const auto sel = SelectedIds();
    const DownloadItemSnapshot* first = nullptr;
    if (!sel.empty()) {
        for (const auto& row : filtered_rows_) {
            if (row.id == sel.front()) {
                first = &row;
                break;
            }
        }
    }
    const auto prio = first != nullptr ? first->priority : DownloadPriority::Normal;
    context_menu_items_ = {
        {"Open File", IconId::FileText, kCtxOpenFile, false, false, false, false, {}, {}},
        {"Open Containing Folder", IconId::Folder, kCtxOpenFolder, false, false, false, false, {}, {}},
        {"Progress Window...", IconId::Activity, kCtxOpenProgress, false, false, false, false, {}, {}},
        {"Properties...  Alt+Enter", IconId::Info, kCtxProperties, false, false, false, false, {}, {}},
        {"", std::nullopt, 0, true, false, false, false, {}, {}},
        {"Resume", IconId::CircleDown, kCtxResume, false, false, false, false, {}, {}},
        {"Stop", IconId::CircleStop, kCtxPause, false, false, false, false, {}, {}},
        {"Copy URL", IconId::Copy, kCtxCopyUrl, false, false, false, false, {}, {}},
        {"", std::nullopt, 0, true, false, false, false, {}, {}},
        {"Priority: High", std::nullopt, kCtxPriorityHigh, false, false, true,
         prio == DownloadPriority::High, {}, {}},
        {"Priority: Normal", std::nullopt, kCtxPriorityNormal, false, false, true,
         prio == DownloadPriority::Normal, {}, {}},
        {"Priority: Low", std::nullopt, kCtxPriorityLow, false, false, true,
         prio == DownloadPriority::Low, {}, {}},
        {"", std::nullopt, 0, true, false, false, false, {}, {}},
        {"Remove...", IconId::Trash, kCtxRemove, false, true, false, false, {}, {}},
    };
    if (sel.size() == 1 && first != nullptr && first->state == TaskState::Queued) {
        context_menu_items_.insert(context_menu_items_.end() - 2,
                                   ContextMenuItem{"Queue Order...", IconId::ArrowUpDown,
                                                   kCtxQueueOrder, false, false, false, false,
                                                   {}, {}});
    }
    if (sel.size() == 1 && first != nullptr && first->state == TaskState::Completed &&
        !first->final_path.empty()) {
        context_menu_items_.insert(context_menu_items_.begin() + 4,
                                   ContextMenuItem{"Verify Checksum...", IconId::Shield,
                                                   kCtxVerifyChecksum, false, false, false, false,
                                                   {}, {}});
    }
    if (sel.size() == 1 && first != nullptr && first->state != TaskState::Completed) {
        const auto copy_url = std::ranges::find(context_menu_items_, kCtxCopyUrl,
                                                 &ContextMenuItem::command_id);
        context_menu_items_.insert(copy_url,
                                   ContextMenuItem{"Refresh Download Address", std::nullopt,
                                                   kCtxRefreshAddress, false, false, false, false,
                                                   {}, {}});
    }
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, host_.LogicalWidth(),
                      host_.LogicalHeight(), fonts_.ui);
    active_menu_bar_idx_.reset();
    context_menu_focus_.reset();
    context_menu_open_ = true;
    host_.RequestRedraw();
}

void MainWindow::OpenQueueOrderMenu() {
    const auto x = context_menu_rect_.left();
    const auto y = context_menu_rect_.top();
    context_menu_items_ = {
        {"Move Up", IconId::ArrowUp, kCtxMoveQueueUp, false, false, false, false, {}, {}},
        {"Move Down", IconId::ArrowDown, kCtxMoveQueueDown, false, false, false, false, {}, {}},
        {"Move to Top", std::nullopt, kCtxMoveQueueTop, false, false, false, false, {}, {}},
        {"Move to Bottom", std::nullopt, kCtxMoveQueueBottom, false, false, false, false, {}, {}},
    };
    LayoutContextMenu(context_menu_items_, context_menu_rect_, x, y, host_.LogicalWidth(),
                      host_.LogicalHeight(), fonts_.ui);
    context_menu_focus_ = 0;
    context_menu_open_ = true;
}

void MainWindow::HandleContextMenuKey(std::uint32_t key) {
    if (key == VK_UP || key == VK_DOWN) {
        const auto count = context_menu_items_.size();
        auto index = context_menu_focus_.value_or(key == VK_UP ? 0 : count - 1);
        for (std::size_t visited = 0; visited < count; ++visited) {
            index = (index + (key == VK_UP ? count - 1 : 1)) % count;
            if (!context_menu_items_.at(index).is_separator) {
                context_menu_focus_ = index;
                break;
            }
        }
    } else if (key == VK_ESCAPE) {
        context_menu_open_ = false;
        active_menu_bar_idx_.reset();
    } else if ((key == VK_RETURN || key == VK_SPACE) && context_menu_focus_) {
        const auto command = context_menu_items_.at(*context_menu_focus_).command_id;
        context_menu_open_ = false;
        active_menu_bar_idx_.reset();
        HandleContextMenuCommand(command);
    }
    host_.RequestRedraw();
}

void MainWindow::HandleContextMenuCommand(std::uint32_t cmd) {
    const auto sel = SelectedIds();
    const DownloadItemSnapshot* first = nullptr;
    if (!sel.empty()) {
        for (const auto& row : filtered_rows_) {
            if (row.id == sel.front()) {
                first = &row;
                break;
            }
        }
    }
    switch (cmd) {
    case kCtxAddUrl:
        DispatchToolbarAction(kTbAddUrl);
        break;
    case kCtxBatchAdd:
        if (actions_.on_open_batch) {
            actions_.on_open_batch();
        }
        break;
    case kCtxImportUrls:
        if (actions_.on_import_urls) {
            actions_.on_import_urls();
        }
        break;
    case kCtxExportUrls:
        if (actions_.on_export_urls) {
            actions_.on_export_urls(sel);
        }
        break;
    case kCtxRefreshAddress:
        if (sel.size() == 1 && first != nullptr && first->state != TaskState::Completed &&
            actions_.on_refresh_address) {
            actions_.on_refresh_address(first->id);
        }
        break;
    case kCtxProperties:
        if (first != nullptr && actions_.on_open_properties) {
            actions_.on_open_properties(first->id);
        }
        break;
    case kCtxPriorityHigh:
        for (DownloadId did : sel) {
            (void)engine_.SetDownloadPriority(did, DownloadPriority::High);
        }
        break;
    case kCtxPriorityNormal:
        for (DownloadId did : sel) {
            (void)engine_.SetDownloadPriority(did, DownloadPriority::Normal);
        }
        break;
    case kCtxPriorityLow:
        for (DownloadId did : sel) {
            (void)engine_.SetDownloadPriority(did, DownloadPriority::Low);
        }
        break;
    case kCtxQueueOrder:
        if (sel.size() == 1 && first != nullptr && first->state == TaskState::Queued) {
            OpenQueueOrderMenu();
        }
        break;
    case kCtxMoveQueueTop:
    case kCtxMoveQueueUp:
    case kCtxMoveQueueDown:
    case kCtxMoveQueueBottom:
        if (sel.size() == 1 && first != nullptr && first->state == TaskState::Queued) {
            switch (cmd) {
            case kCtxMoveQueueTop: (void)engine_.MoveQueuedToFront(first->id); break;
            case kCtxMoveQueueUp: (void)engine_.MoveQueuedUp(first->id); break;
            case kCtxMoveQueueDown: (void)engine_.MoveQueuedDown(first->id); break;
            case kCtxMoveQueueBottom: (void)engine_.MoveQueuedToBottom(first->id); break;
            default: break;
            }
        }
        break;
    case kCtxVerifyChecksum:
        if (sel.size() == 1 && first != nullptr && first->state == TaskState::Completed &&
            actions_.on_verify_checksum) {
            actions_.on_verify_checksum(first->id);
        }
        break;
    case kCtxRetryAllFailed:
        (void)engine_.RetryAllFailed();
        break;
    case kCtxSpeedToggle: {
        const std::uint64_t cur = engine_.Settings().global_speed_limit_bps;
        if (cur > 0ULL) {
            last_speed_limit_bps_ = cur;
            if (actions_.on_set_speed_limit) {
                actions_.on_set_speed_limit(0ULL);
            }
        } else if (actions_.on_set_speed_limit) {
            actions_.on_set_speed_limit(last_speed_limit_bps_ > 0ULL ? last_speed_limit_bps_
                                                                      : 1048576ULL);
        }
        break;
    }
    case kCtxSpeedUnlimited:
        if (actions_.on_set_speed_limit) {
            actions_.on_set_speed_limit(0ULL);
        }
        break;
    case kCtxSpeed512K:
    case kCtxSpeed1M:
    case kCtxSpeed2M:
    case kCtxSpeed5M:
    case kCtxSpeed10M: {
        std::uint64_t bps = 1048576ULL;
        if (cmd == kCtxSpeed512K) {
            bps = 524288ULL;
        } else if (cmd == kCtxSpeed2M) {
            bps = 2097152ULL;
        } else if (cmd == kCtxSpeed5M) {
            bps = 5242880ULL;
        } else if (cmd == kCtxSpeed10M) {
            bps = 10485760ULL;
        }
        last_speed_limit_bps_ = bps;
        if (actions_.on_set_speed_limit) {
            actions_.on_set_speed_limit(bps);
        }
        break;
    }
    case kCtxOpenFile:
        if (first != nullptr && first->state == TaskState::Completed) {
            (void)ShellOpenFile(first->final_path);
        }
        break;
    case kCtxOpenFolder:
        if (first != nullptr) {
            const auto& target =
                (first->state == TaskState::Completed && !first->final_path.empty())
                    ? first->final_path
                    : first->part_path;
            (void)ShellRevealInExplorer(target);
        }
        break;
    case kCtxOpenProgress:
        if (first != nullptr && actions_.on_open_progress) {
            actions_.on_open_progress(first->id);
        }
        break;
    case kCtxResume:
        for (DownloadId did : sel) {
            (void)engine_.Resume(did);
        }
        break;
    case kCtxPause:
        for (DownloadId did : sel) {
            (void)engine_.Pause(did);
        }
        break;
    case kCtxStopAll:
        engine_.PauseAll();
        break;
    case kCtxDeleteCompleted:
        engine_.DeleteCompleted();
        break;
    case kCtxStartQueue:
        engine_.StartQueue();
        break;
    case kCtxStopQueue:
        engine_.StopQueue();
        break;
    case kCtxScheduler:
        if (actions_.on_open_scheduler) {
            actions_.on_open_scheduler();
        }
        break;
    case kCtxOptions:
        if (actions_.on_open_settings) {
            actions_.on_open_settings();
        }
        break;
    case kCtxAbout:
        if (actions_.on_open_about) {
            actions_.on_open_about();
        }
        break;
    case kCtxExit:
        if (actions_.on_exit) {
            actions_.on_exit();
        }
        break;
    case kCtxToggleSidebar:
        ui_state_.sidebar_visible = !ui_state_.sidebar_visible;
        break;
    case kCtxToggleSearch:
        search_bar_visible_ = !search_bar_visible_;
        if (search_bar_visible_) {
            search_input_.Focus(true);
            cursor_visible_ = true;
            host_.Window().ResetCursorTimer(530);
        } else {
            search_input_.Blur();
            if (!search_input_.text.empty()) {
                search_input_.SetText("");
                RebuildFilteredRows();
            }
        }
        break;
    case kCtxResetColumns:
        ui_state_.custom_col_widths.fill(0.0F);
        ui_state_.visible_cols = kDefaultVisibleColumns;
        ui_state_.column_order = kDefaultColumnOrder;
        break;
    case kCtxCopyUrl:
        if (first != nullptr) {
            Win32Window::SetClipboardText(Hwnd(), first->url);
        }
        break;
    case kCtxRemove:
        if (!sel.empty() && actions_.on_request_remove) {
            actions_.on_request_remove(sel);
        }
        break;
    default:
        break;
    }
}

void MainWindow::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    const bool is_light = palette_.bg_canvas.r > 128;

    // Window chrome surface background
    {
        SkPaint bg;
        bg.setColor(ToSkColor(palette_.bg_surface));
        canvas->drawRect(SkRect::MakeXYWH(0.0F, 0.0F, width, height), bg);
    }

    // Native-style Menu Bar (Tasks, File, Downloads, View, Help)
    {
        SkPaint mb_bg;
        mb_bg.setColor(is_light ? SkColorSetARGB(255, 255, 255, 255)
                                : ToSkColor(palette_.bg_surface));
        canvas->drawRect(menu_bar_rect_, mb_bg);

        SkPaint sep;
        sep.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawLine(0.0F, kMenuBarH - 0.5F, width, kMenuBarH - 0.5F, sep);

        for (std::size_t i = 0; i < menu_bar_items_.size(); ++i) {
            const auto& item = menu_bar_items_[i];
            const bool is_open =
                context_menu_open_ && active_menu_bar_idx_.has_value() && *active_menu_bar_idx_ == i;
            const bool is_hov = hovered_menu_bar_idx_.has_value() && *hovered_menu_bar_idx_ == i;
            if (is_open || is_hov) {
                SkPaint hi;
                hi.setColor(is_light ? (is_open ? SkColorSetARGB(255, 204, 232, 255)
                                                : SkColorSetARGB(255, 229, 243, 255))
                                     : ToSkColor(palette_.bg_elevated));
                canvas->drawRect(item.rect, hi);
                SkPaint br;
                br.setStyle(SkPaint::kStroke_Style);
                br.setColor(is_light ? SkColorSetARGB(255, 153, 209, 255)
                                     : ToSkColor(palette_.border_strong));
                SkRect r = item.rect;
                r.inset(0.5F, 0.5F);
                canvas->drawRect(r, br);
            }
            DrawTextBox(canvas, item.label, fonts_.ui, palette_.text_primary, item.rect,
                        TextAlign::Center, false);
        }
    }

    // Tall IDM Icon-over-Label Toolbar
    {
        SkPaint tb_bg;
        tb_bg.setColor(ToSkColor(palette_.bg_surface));
        canvas->drawRect(toolbar_rect_, tb_bg);

        SkPaint sep;
        sep.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawLine(0.0F, toolbar_rect_.bottom() - 0.5F, width, toolbar_rect_.bottom() - 0.5F,
                         sep);

        for (const auto& tb : toolbar_btns_) {
            const bool hov = (hovered_toolbar_id_.has_value() && *hovered_toolbar_id_ == tb.id);
            DrawIdmToolbarButton(canvas, tb.rect, tb.icon, tb.label, fonts_.caption, palette_,
                                 ResolveTone(tb.tone), hov, false, tb.enabled);
        }
    }

    const auto draw_notice = [&](SkRect rect, float text_end, ColorRgba accent,
                                 std::string_view text) {
        SkPaint paint;
        paint.setColor(ToSkColor(palette_.bg_elevated));
        canvas->drawRect(rect, paint);
        paint.setColor(ToSkColor(accent));
        canvas->drawRect(SkRect::MakeXYWH(rect.left(), rect.top(), 3.0F, rect.height()), paint);
        if (text_end > 12.0F) {
            DrawTextBox(canvas, text, fonts_.ui, palette_.text_primary,
                        SkRect::MakeLTRB(12.0F, rect.top(), text_end, rect.bottom()),
                        TextAlign::Left, true);
        }
    };
    const auto draw_button = [&](NoticeAction action, SkRect rect, std::string_view label) {
        const bool hover = rect.contains(mouse_x_, mouse_y_);
        const bool pressed = hover && notice_pressed_ == action;
        DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !pressed, pressed, true);
        if (notice_focus_ == action) {
            DrawFocusRing(canvas, rect, palette_, 2.5F, 2.0F);
        }
    };
    if (crash_notice_visible_) {
        draw_notice(crash_banner_rect_, crash_open_rect_.left() - 8.0F, palette_.status_warning,
                    "Previous session crashed \xE2\x80\x94 diagnostics saved.");
        draw_button(NoticeAction::Open, crash_open_rect_, "Open Crashes");
        draw_button(NoticeAction::Dismiss, crash_dismiss_rect_, "Dismiss");
    }
    if (refresh_filename_) {
        draw_notice(refresh_banner_rect_, refresh_cancel_rect_.left() - 8.0F, palette_.accent_primary,
                    "Download again in your browser to refresh the address for " + *refresh_filename_);
        draw_button(NoticeAction::CancelRefresh, refresh_cancel_rect_, "Cancel");
    }

    // Categories Sidebar Pane (Inset Frame + Header + Collapsible Tree)
    if (ui_state_.sidebar_visible) {
        SkPaint frame_fill;
        frame_fill.setColor(ToSkColor(palette_.bg_sidebar));
        canvas->drawRect(sidebar_frame_rect_, frame_fill);

        // Panel Header ("Categories" + close x)
        {
            SkPaint hdr_bg;
            hdr_bg.setColor(ToSkColor(palette_.bg_surface));
            canvas->drawRect(sidebar_header_rect_, hdr_bg);

            SkPaint sep;
            sep.setColor(ToSkColor(palette_.border_subtle));
            canvas->drawLine(sidebar_header_rect_.left(), sidebar_header_rect_.bottom() - 0.5F,
                             sidebar_header_rect_.right(), sidebar_header_rect_.bottom() - 0.5F,
                             sep);

            DrawTextBox(canvas, "Categories", fonts_.caption, palette_.text_primary,
                        SkRect::MakeLTRB(sidebar_header_rect_.left() + 6.0F,
                                         sidebar_header_rect_.top(),
                                         sidebar_close_rect_.left() - 4.0F,
                                         sidebar_header_rect_.bottom()),
                        TextAlign::Left, true);

            const bool close_hov = sidebar_close_rect_.contains(mouse_x_, mouse_y_);
            if (close_hov) {
                SkPaint ch;
                ch.setColor(ToSkColor(palette_.bg_elevated));
                canvas->drawRect(sidebar_close_rect_, ch);
            }
            DrawIcon(canvas, IconId::Close, sidebar_close_rect_.makeInset(3.0F, 3.0F),
                     close_hov ? palette_.text_primary : palette_.text_secondary, 1.6F);
        }

        canvas->save();
        canvas->clipRect(sidebar_rect_);
        for (std::size_t i = 0; i < sidebar_nodes_.size(); ++i) {
            const auto& node = sidebar_nodes_[i];
            if (node.rect.bottom() > sidebar_rect_.bottom() + kTreeRowH) {
                break;
            }
            const bool active =
                (node.kind == active_filter_) && (node.category_name == active_category_);
            const bool hov = (hovered_sidebar_.has_value() && *hovered_sidebar_ == i);

            DrawTreeViewBranches(canvas, node.rect.left() + 4.0F, node.rect.top(),
                                 node.rect.height(), node.depth, node.branch_mask, node.is_last,
                                 node.is_folder, node.expanded, palette_);

            const float icon_x =
                node.rect.left() + 18.0F + static_cast<float>(node.depth) * 16.0F;
            const SkRect item_hi = SkRect::MakeLTRB(icon_x - 2.0F, node.rect.top(),
                                                    node.rect.right() - 2.0F, node.rect.bottom());
            if (active) {
                SkPaint bg;
                bg.setColor(ToSkColor(palette_.bg_selected));
                canvas->drawRect(item_hi, bg);
            } else if (hov) {
                SkPaint bg;
                bg.setColor(is_light ? SkColorSetARGB(255, 229, 243, 255)
                                     : ToSkColor(palette_.bg_elevated));
                canvas->drawRect(item_hi, bg);
            }

            const ColorRgba fg = active ? palette_.text_on_accent : palette_.text_primary;
            const ColorRgba ic_col = active ? palette_.text_on_accent : ResolveTone(node.tone);
            DrawIcon(canvas, node.icon,
                     SkRect::MakeXYWH(icon_x, node.rect.centerY() - 7.0F, 14.0F, 14.0F), ic_col,
                     1.5F);
            DrawTextBox(canvas, node.label, fonts_.ui, fg,
                        SkRect::MakeLTRB(icon_x + 19.0F, node.rect.top(), node.rect.right() - 4.0F,
                                         node.rect.bottom()),
                        TextAlign::Left, true);
        }
        canvas->restore();

        SkPaint divider;
        divider.setColor(ToSkColor((resizing_sidebar_ || splitter_rect_.contains(mouse_x_, mouse_y_))
                                       ? palette_.border_strong
                                       : palette_.border_subtle));
        const float div_x = std::floor(sidebar_frame_rect_.right()) - 0.5F;
        canvas->drawLine(div_x, sidebar_frame_rect_.top(), div_x, sidebar_frame_rect_.bottom(),
                         divider);
    }

    // Optional Ctrl+F Filter Strip
    if (search_bar_visible_) {
        SkPaint sb_sep;
        sb_sep.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawLine(search_bar_rect_.left(), search_bar_rect_.bottom() - 0.5F,
                         search_bar_rect_.right(), search_bar_rect_.bottom() - 0.5F, sb_sep);
        const bool clear_hov = SearchInputClearRect(search_rect_).contains(mouse_x_, mouse_y_);
        DrawSearchInput(canvas, search_rect_, search_input_, fonts_.ui, palette_, cursor_visible_,
                        true, true, clear_hov);

        const std::size_t total = snapshot_ ? snapshot_->items.size() : 0U;
        const std::string match_txt = std::format("{} of {}", filtered_rows_.size(), total);
        DrawTextBox(canvas, match_txt, fonts_.caption, palette_.text_muted,
                    SkRect::MakeLTRB(search_rect_.right() + 10.0F, search_bar_rect_.top(),
                                     search_close_rect_.left() - 6.0F, search_bar_rect_.bottom()),
                    TextAlign::Left, true);

        const bool close_hov = search_close_rect_.contains(mouse_x_, mouse_y_);
        if (close_hov) {
            SkPaint ch;
            ch.setColor(ToSkColor(palette_.bg_elevated));
            canvas->drawRect(search_close_rect_, ch);
        }
        DrawIcon(canvas, IconId::Close, search_close_rect_.makeInset(3.5F, 3.5F),
                 close_hov ? palette_.text_primary : palette_.text_secondary, 1.6F);
    }

    // Download List Table Pane (Inset Frame + ListView Header + Compact Rows)
    {
        SkPaint body_bg;
        body_bg.setColor(ToSkColor(palette_.bg_canvas));
        canvas->drawRect(table_frame_rect_, body_bg);

        // Column header
        {
            SkPaint hdr_bg;
            hdr_bg.setColor(is_light ? SkColorSetARGB(255, 250, 250, 250)
                                     : ToSkColor(palette_.bg_elevated));
            canvas->drawRect(table_header_rect_, hdr_bg);

            SkPaint sep;
            sep.setColor(ToSkColor(palette_.border_subtle));
            canvas->drawLine(table_header_rect_.left(), table_header_rect_.bottom() - 0.5F,
                             table_header_rect_.right(), table_header_rect_.bottom() - 0.5F, sep);

            float hx = table_header_rect_.left();
            for (std::size_t col : ui_state_.column_order) {
                if (col >= kTableColumnCount || col_widths_[col] <= 0.0F) {
                    continue;
                }
                const float cw = col_widths_[col];
                const SkRect cell =
                    SkRect::MakeXYWH(hx, table_header_rect_.top(), cw, table_header_rect_.height());
                const bool is_sorted = (ui_state_.sort_column == col);
                const TextAlign align =
                    (col == 1U && !is_sorted) ? TextAlign::Center : TextAlign::Left;
                const float pad_l = (col == 1U && !is_sorted) ? 4.0F : 8.0F;
                const float pad_r = is_sorted ? ((col == 1U) ? 16.0F : 20.0F)
                                              : ((col == 1U) ? 4.0F : 6.0F);
                DrawTextBox(canvas, kColumnHeaders[col], fonts_.ui, palette_.text_secondary,
                            SkRect::MakeLTRB(cell.left() + pad_l, cell.top(), cell.right() - pad_r,
                                             cell.bottom()),
                            align, true);

                if (is_sorted && cw >= 28.0F) {
                    const float chev_sz = (col == 1U) ? 10.0F : 12.0F;
                    const SkRect tri_box = SkRect::MakeXYWH(
                        cell.right() - chev_sz - 4.0F, cell.centerY() - chev_sz * 0.5F, chev_sz,
                        chev_sz);
                    DrawIcon(canvas,
                             ui_state_.sort_ascending ? IconId::ChevronUp : IconId::ChevronDown,
                             tri_box, palette_.text_secondary, 1.9F);
                }

                hx += cw;
                canvas->drawLine(std::floor(hx) + 0.5F, cell.top() + 3.0F,
                                 std::floor(hx) + 0.5F, cell.bottom() - 3.0F, sep);
            }

            if (drag_col_active_ && drag_col_.has_value()) {
                const auto drop = ComputeColumnDropTarget(
                    drag_col_curr_x_ - table_header_rect_.left(), col_widths_,
                    ui_state_.column_order);
                SkPaint ind;
                ind.setColor(ToSkColor(palette_.accent_primary));
                ind.setStrokeWidth(2.0F);
                const float ix = table_header_rect_.left() + drop.indicator_x;
                canvas->drawLine(ix, table_header_rect_.top(), ix, table_header_rect_.bottom(), ind);
            }
        }

        // Table rows
        canvas->save();
        canvas->clipRect(table_body_rect_);

        auto file_icon_for = [&](std::string_view fname) -> std::pair<IconId, IconTone> {
            const std::string ext = FileExtensionLower(fname);
            if (ext == "zip" || ext == "rar" || ext == "7z" || ext == "tar" || ext == "gz" ||
                ext == "bz2" || ext == "xz" || ext == "zst" || ext == "iso") {
                return {IconId::FileArchive, IconTone::Orange};
            }
            if (ext == "mp3" || ext == "flac" || ext == "wav" || ext == "aac" || ext == "ogg" ||
                ext == "m4a" || ext == "opus") {
                return {IconId::FileAudio, IconTone::Blue};
            }
            if (ext == "mp4" || ext == "mkv" || ext == "flv" || ext == "avi" || ext == "mov" ||
                ext == "webm" || ext == "wmv") {
                return {IconId::FileVideo, IconTone::Teal};
            }
            if (ext == "exe" || ext == "msi" || ext == "msix" || ext == "bat" || ext == "cmd" ||
                ext == "dll") {
                return {IconId::FileProgram, IconTone::Blue};
            }
            if (ext == "pdf" || ext == "doc" || ext == "docx" || ext == "xls" || ext == "xlsx" ||
                ext == "ppt" || ext == "pptx") {
                return {IconId::FileText, IconTone::Red};
            }
            return {IconId::FileText, IconTone::Neutral};
        };

        auto queue_icon_for = [](TaskState st) -> std::pair<IconId, IconTone> {
            switch (st) {
            case TaskState::Completed:
                return {IconId::CheckCircle, IconTone::Green};
            case TaskState::Downloading:
            case TaskState::Starting:
            case TaskState::Verifying:
                return {IconId::ArrowDown, IconTone::Green};
            case TaskState::Queued:
                return {IconId::Queue, IconTone::Blue};
            case TaskState::Paused:
                return {IconId::PauseCircle, IconTone::Orange};
            case TaskState::Failed:
            case TaskState::Cancelled:
                return {IconId::AlertTriangle, IconTone::Red};
            }
            return {IconId::FileText, IconTone::Neutral};
        };

        if (filtered_rows_.empty()) {
            const std::string empty_msg =
                search_input_.text.empty()
                    ? "No downloads in this view. Click Add URL (Ctrl+N) or drop a link here."
                    : "No downloads match the current filter.";
            (void)DrawWrappedTextBox(canvas, empty_msg, fonts_.ui, palette_.text_muted,
                                     table_body_rect_.makeInset(24.0F, 16.0F), TextAlign::Center,
                                     VerticalAlign::Center);
        } else {
            const VisibleRows vis = ComputeVisibleRows(filtered_rows_.size(), kRowH,
                                                       table_scroll_.offset_y,
                                                       table_body_rect_.height());
            SkPaint row_div;
            row_div.setColor(ToSkColor(palette_.border_subtle, is_light ? 85 : 55));

            for (std::size_t idx = vis.first; idx < vis.last_exclusive; ++idx) {
                const auto& row = filtered_rows_[idx];
                const float ry = table_body_rect_.top() + vis.first_row_y +
                                 static_cast<float>(idx - vis.first) * kRowH;
                const SkRect row_rect = SkRect::MakeXYWH(table_body_rect_.left(), ry,
                                                         table_body_rect_.width(), kRowH);
                const bool sel = selected_ids_.contains(row.id);
                const bool hov = (hovered_row_.has_value() && *hovered_row_ == idx);
                if (sel) {
                    SkPaint sp;
                    sp.setColor(ToSkColor(palette_.bg_selected));
                    canvas->drawRect(row_rect, sp);
                } else if (hov) {
                    SkPaint hp;
                    hp.setColor(is_light ? SkColorSetARGB(255, 229, 243, 255)
                                         : ToSkColor(palette_.bg_elevated, 140));
                    canvas->drawRect(row_rect, hp);
                }
                canvas->drawLine(row_rect.left(), std::floor(row_rect.bottom()) - 0.5F,
                                 row_rect.right(), std::floor(row_rect.bottom()) - 0.5F, row_div);

                const ColorRgba fg = sel ? palette_.text_on_accent : palette_.text_primary;
                const ColorRgba fg_muted =
                    sel ? palette_.text_on_accent : palette_.text_secondary;

                float cx = table_body_rect_.left();
                for (std::size_t col : ui_state_.column_order) {
                    if (col >= kTableColumnCount || col_widths_[col] <= 0.0F) {
                        continue;
                    }
                    const float cw = col_widths_[col];
                    const SkRect cell = SkRect::MakeLTRB(cx + 8.0F, ry, cx + cw - 6.0F, ry + kRowH);
                    const float raw_cx = cx;
                    cx += cw;
                    if (cell.width() <= 2.0F) {
                        continue;
                    }
                    switch (col) {
                    case 0: {
                        const auto [fic, ftone] = file_icon_for(row.filename);
                        const SkRect ic_box = SkRect::MakeXYWH(cell.left(), ry + 4.5F, 15.0F, 15.0F);
                        DrawIcon(canvas, fic, ic_box,
                                 sel ? palette_.text_on_accent : ResolveTone(ftone), 1.5F);
                        const SkRect txt_box =
                            SkRect::MakeLTRB(ic_box.right() + 6.0F, ry, cell.right(), ry + kRowH);
                        DrawTextBox(canvas, row.filename, fonts_.ui, fg, txt_box, TextAlign::Left,
                                    true);
                        break;
                    }
                    case 1: {
                        const auto [qic, qtone] = queue_icon_for(row.state);
                        const SkRect ic_box =
                            SkRect::MakeXYWH(raw_cx + (cw - 13.0F) * 0.5F, ry + 5.5F, 13.0F, 13.0F);
                        DrawIcon(canvas, qic, ic_box,
                                 sel ? palette_.text_on_accent : ResolveTone(qtone), 1.6F);
                        break;
                    }
                    case 2:
                        DrawTextBox(canvas,
                                    row.total_size ? FormatBytes(*row.total_size)
                                                   : FormatBytes(row.downloaded_bytes),
                                    fonts_.ui, fg_muted, cell, TextAlign::Left, true);
                        break;
                    case 3:
                        DrawTextBox(canvas, StatusTextFor(row), fonts_.ui,
                                    sel ? palette_.text_on_accent
                                        : StatusColorFor(row.state, palette_),
                                    cell, TextAlign::Left, true);
                        break;
                    case 4:
                        DrawTextBox(canvas,
                                    (row.state == TaskState::Downloading && row.eta_seconds)
                                        ? FormatEta(*row.eta_seconds)
                                        : "",
                                    fonts_.ui, fg_muted, cell, TextAlign::Left, true);
                        break;
                    case 5:
                        DrawTextBox(canvas,
                                    row.speed_bps > 0ULL ? FormatSpeed(row.speed_bps) : "",
                                    fonts_.ui, fg_muted, cell, TextAlign::Left, true);
                        break;
                    case 6:
                        DrawTextBox(canvas, FormatEpochTime(row.last_try_epoch_sec), fonts_.ui,
                                    fg_muted, cell, TextAlign::Left, true);
                        break;
                    case 7:
                        DrawTextBox(canvas, WideToUtf8(row.save_dir.wstring()).value_or(""),
                                    fonts_.ui, fg_muted, cell, TextAlign::Left, true);
                        break;
                    default:
                        break;
                    }
                }
            }
        }
        DrawScrollbar(canvas, table_body_rect_, table_scroll_, mouse_x_, mouse_y_, palette_);
        canvas->restore();
    }

    // Compact Native Windows Status Bar with vertical pane dividers
    {
        SkPaint st_bg;
        st_bg.setColor(ToSkColor(palette_.bg_surface));
        canvas->drawRect(status_rect_, st_bg);

        SkPaint sep;
        sep.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawLine(status_rect_.left(), status_rect_.top() + 0.5F, status_rect_.right(),
                         status_rect_.top() + 0.5F, sep);

        const std::uint32_t act = snapshot_ ? snapshot_->active_count : 0U;
        const std::uint32_t qd = snapshot_ ? snapshot_->queued_count : 0U;
        const std::uint64_t spd = snapshot_ ? snapshot_->total_speed_bps : 0ULL;
        const std::uint64_t free_b = snapshot_ ? snapshot_->free_disk_bytes : 0ULL;
        const std::uint64_t lim_bps = engine_.Settings().global_speed_limit_bps;
        const bool q_on = snapshot_ && snapshot_->queue_running;

        const std::array<std::string, 6> panes{
            std::format("Active: {}", act),
            std::format("Queued: {}", qd),
            std::format("Transfer rate: {}", FormatSpeed(spd)),
            std::format("Queue: {}", q_on ? "Running" : "Stopped"),
            lim_bps > 0ULL ? std::format("Speed limit: {}", FormatSpeed(lim_bps))
                           : std::string("Speed limit: Off"),
            std::format("Free disk: {}", free_b > 0ULL ? FormatBytes(free_b) : "--"),
        };
        const std::array<float, 6> pane_w{84.0F, 84.0F, 168.0F, 118.0F, 166.0F, 160.0F};
        speed_pane_rect_ = SkRect::MakeEmpty();
        float sx = 8.0F;
        for (std::size_t i = 0; i < panes.size(); ++i) {
            const float w =
                (i + 1U == panes.size()) ? std::max(80.0F, width - sx - 8.0F) : pane_w[i];
            if (sx + 20.0F >= width) {
                break;
            }
            const SkRect pane_rect =
                SkRect::MakeXYWH(sx, status_rect_.top(), w - 8.0F, status_rect_.height());
            if (i == 4U) {
                speed_pane_rect_ = pane_rect;
                if (!context_menu_open_ && pane_rect.contains(mouse_x_, mouse_y_)) {
                    SkPaint hp;
                    hp.setColor(ToSkColor(palette_.bg_elevated));
                    canvas->drawRect(pane_rect, hp);
                }
            }
            const ColorRgba pane_col =
                (i == 4U && lim_bps > 0ULL) ? palette_.accent_primary : palette_.text_secondary;
            DrawTextBox(canvas, panes[i], fonts_.caption, pane_col, pane_rect, TextAlign::Left,
                        true);
            sx += w;
            if (i + 1U < panes.size() && sx < width - 8.0F) {
                canvas->drawLine(std::floor(sx) - 3.5F, status_rect_.top() + 4.0F,
                                 std::floor(sx) - 3.5F, status_rect_.bottom() - 4.0F, sep);
            }
        }
    }

    if (drag_active_) {
        SkPaint ov;
        ov.setColor(ToSkColor(palette_.accent_primary, 48));
        canvas->drawRect(table_body_rect_, ov);
        (void)DrawWrappedTextBox(canvas, drag_hint_, fonts_.title, palette_.text_primary,
                                 table_body_rect_.makeInset(24.0F, 16.0F), TextAlign::Center,
                                 VerticalAlign::Center);
    }

    if (context_menu_open_) {
        DrawContextMenu(canvas, context_menu_rect_, context_menu_items_, mouse_x_, mouse_y_,
                        fonts_.ui, palette_, 1.0F);
        if (context_menu_focus_) {
            DrawFocusRing(canvas, context_menu_items_.at(*context_menu_focus_).rect.makeInset(2, 2),
                          palette_);
        }
    }

    if (hovered_toolbar_id_.has_value() && !context_menu_open_ &&
        (std::chrono::steady_clock::now() - tooltip_hover_at_) >= std::chrono::milliseconds(450)) {
        for (const auto& tb : toolbar_btns_) {
            if (tb.id == *hovered_toolbar_id_ && tb.rect.contains(mouse_x_, mouse_y_)) {
                DrawTooltip(canvas, tb.rect, width, height, tb.tooltip, fonts_.caption, palette_,
                            1.0F);
                break;
            }
        }
    }
}

} // namespace rdm
