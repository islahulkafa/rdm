#pragma once

#include "engine/engine.hpp"
#include "os/crash_handler.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace rdm {

struct MainWindowActions {
    std::function<void(std::string initial_url)> on_add_url;
    std::function<void()> on_open_batch;
    std::function<void()> on_import_urls;
    std::function<void(std::vector<DownloadId>)> on_export_urls;
    std::function<void(DownloadId)> on_open_properties;
    std::function<void(DownloadId)> on_verify_checksum;
    std::function<void(std::uint64_t bps)> on_set_speed_limit;
    std::function<void()> on_open_settings;
    std::function<void()> on_open_scheduler;
    std::function<void()> on_open_about;
    std::function<void()> on_open_crashes;
    std::function<void(DownloadId)> on_open_progress;
    std::function<void(DownloadId)> on_refresh_address;
    std::function<void()> on_cancel_refresh_address;
    std::function<void(std::vector<DownloadId>)> on_request_remove;
    std::function<void()> on_toggle_clipboard_monitor;
    std::function<void()> on_clipboard_update;
    std::function<void()> on_system_settings_changed;
    std::function<void(std::vector<std::filesystem::path>)> on_drop_files;
    std::function<void(std::string)> on_drop_text;
    std::function<void()> on_wake;
    std::function<void()> on_exit;
};

class MainWindow {
public:
    MainWindow(GpuContext& gpu, Engine& engine, const UiFonts& fonts, ThemePalette& palette,
               UiState& ui_state, MainWindowActions actions) noexcept;

    [[nodiscard]] bool Create(bool start_hidden, bool dark_title_bar);
    void Destroy() noexcept;

    void OnSnapshot(std::shared_ptr<const EngineSnapshot> snap, bool force_redraw = false);
    void SetCrashNotice(const std::optional<CrashNotice>& notice);
    void SetRefreshNotice(std::optional<std::string> filename);
    void UpdatePalette(bool dark_title_bar) noexcept;
    void SyncUiStateToPlacement() noexcept;
    void RequestRedraw() noexcept { host_.RequestRedraw(); }
    void PostWake() noexcept { host_.Window().PostWake(); }

    void RenderOffscreen(SkCanvas* canvas, float width, float height);

    [[nodiscard]] Win32Window& Window() noexcept { return host_.Window(); }
    [[nodiscard]] HWND Hwnd() const noexcept { return host_.Window().Hwnd(); }
    [[nodiscard]] std::vector<DownloadId> SelectedIds() const;

private:
    enum class NoticeAction { Open, Dismiss, CancelRefresh };

    enum class SidebarFilterKind {
        All,
        Unfinished,
        Finished,
        QueueMain,
    };

    enum class IconTone {
        Blue,
        Green,
        Orange,
        Red,
        Teal,
        Neutral,
    };

    struct MenuBarItem {
        std::string label;
        SkRect rect{SkRect::MakeEmpty()};
    };

    struct SidebarNode {
        SidebarFilterKind kind{SidebarFilterKind::All};
        std::string label;
        std::string category_name;
        IconId icon{IconId::Folder};
        IconTone tone{IconTone::Orange};
        std::uint16_t depth{0};
        std::uint32_t branch_mask{0};
        bool is_last{false};
        bool is_folder{false};
        bool expanded{false};
        int group_id{-1};
        SkRect rect{SkRect::MakeEmpty()};
        SkRect expander_rect{SkRect::MakeEmpty()};
    };

    struct ToolbarButton {
        int id{0};
        IconId icon{IconId::Plus};
        std::string label;
        std::string tooltip;
        IconTone tone{IconTone::Blue};
        SkRect rect{SkRect::MakeEmpty()};
        AnimatedFloat hover_anim{0.0F, 0.0F, AnimTiming::kHoverInLambda};
        bool enabled{true};
    };

    void RebuildFilteredRows();
    void Layout(float width, float height);
    void UpdateToolbarEnablement();
    void DispatchToolbarAction(int id);
    void ActivateNoticeAction(NoticeAction action);
    void CycleNoticeFocus(bool reverse);
    [[nodiscard]] std::optional<NoticeAction> HitTestNoticeAction(float x, float y) const noexcept;
    void OpenMenuBarDropdown(std::size_t menu_idx);
    void OpenSpeedLimiterMenu(float x, float y);
    void OpenContextMenuAt(float x, float y);
    void HandleContextMenuCommand(std::uint32_t cmd);
    void HandleContextMenuKey(std::uint32_t key);
    void OpenQueueOrderMenu();
    void ApplyRowSelectionClick(std::size_t row_idx, bool ctrl, bool shift);
    void ToggleSidebarGroup(int group_id);
    [[nodiscard]] ColorRgba ResolveTone(IconTone tone) const noexcept;

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette& palette_;
    UiState& ui_state_;
    MainWindowActions actions_;
    SkiaWindowHost host_;

    std::shared_ptr<const EngineSnapshot> snapshot_;
    std::vector<DownloadItemSnapshot> filtered_rows_;
    std::set<DownloadId> selected_ids_;
    std::optional<DownloadId> anchor_id_;
    std::optional<DownloadId> focused_row_id_;

    SidebarFilterKind active_filter_{SidebarFilterKind::All};
    std::string active_category_;
    bool expand_all_{true};
    bool expand_unfinished_{false};
    bool expand_finished_{false};
    bool expand_queues_{false};
    std::vector<SidebarNode> sidebar_nodes_;

    bool search_bar_visible_{false};
    TextInputState search_input_{"", "Filter by file name, URL, or folder..."};
    bool cursor_visible_{true};

    std::vector<MenuBarItem> menu_bar_items_;
    std::optional<std::size_t> hovered_menu_bar_idx_;
    std::optional<std::size_t> active_menu_bar_idx_;

    std::vector<ToolbarButton> toolbar_btns_;
    SkRect menu_bar_rect_{SkRect::MakeEmpty()};
    SkRect toolbar_rect_{SkRect::MakeEmpty()};
    bool crash_notice_visible_{false};
    SkRect crash_banner_rect_{SkRect::MakeEmpty()};
    SkRect crash_open_rect_{SkRect::MakeEmpty()};
    SkRect crash_dismiss_rect_{SkRect::MakeEmpty()};
    std::optional<std::string> refresh_filename_;
    SkRect refresh_banner_rect_{SkRect::MakeEmpty()};
    SkRect refresh_cancel_rect_{SkRect::MakeEmpty()};
    std::optional<NoticeAction> notice_focus_;
    std::optional<NoticeAction> notice_pressed_;
    SkRect search_bar_rect_{SkRect::MakeEmpty()};
    SkRect search_rect_{SkRect::MakeEmpty()};
    SkRect search_close_rect_{SkRect::MakeEmpty()};
    SkRect sidebar_frame_rect_{SkRect::MakeEmpty()};
    SkRect sidebar_header_rect_{SkRect::MakeEmpty()};
    SkRect sidebar_close_rect_{SkRect::MakeEmpty()};
    SkRect sidebar_rect_{SkRect::MakeEmpty()};
    SkRect splitter_rect_{SkRect::MakeEmpty()};
    SkRect table_frame_rect_{SkRect::MakeEmpty()};
    SkRect table_header_rect_{SkRect::MakeEmpty()};
    SkRect table_body_rect_{SkRect::MakeEmpty()};
    SkRect status_rect_{SkRect::MakeEmpty()};
    SkRect speed_pane_rect_{SkRect::MakeEmpty()};
    std::uint64_t last_speed_limit_bps_{1048576ULL};

    float sidebar_width_{196.0F};
    bool resizing_sidebar_{false};
    float sidebar_resize_start_x_{0.0F};
    float sidebar_resize_start_w_{196.0F};

    std::array<float, kTableColumnCount> col_widths_{};
    ScrollState table_scroll_;
    std::optional<std::size_t> hovered_row_;
    std::optional<std::size_t> hovered_sidebar_;
    std::optional<int> hovered_toolbar_id_;
    std::chrono::steady_clock::time_point tooltip_hover_at_{};

    // Column resize / reorder state
    std::optional<std::size_t> resizing_col_;
    float resize_start_x_{0.0F};
    float resize_start_w_{0.0F};
    std::optional<std::size_t> drag_col_;
    float drag_col_start_x_{0.0F};
    bool drag_col_active_{false};
    float drag_col_curr_x_{0.0F};

    // Context / dropdown menu
    bool context_menu_open_{false};
    std::optional<std::size_t> context_menu_focus_;
    SkRect context_menu_rect_{SkRect::MakeEmpty()};
    std::vector<ContextMenuItem> context_menu_items_;

    // Drop overlay
    bool drag_active_{false};
    std::string drag_hint_;

    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
