#pragma once

#include "ui/layout/widget_state.hpp"
#include "ui/platform/com_ptr.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <shobjidl.h>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>

namespace rdm {

enum class MouseButton {
    Left,
    Right,
    Middle,
};

enum class CursorShape {
    Arrow,
    Hand,
    IBeam,
    SizeWE,
    SizeNS,
};

struct WindowPlacementState {
    int x{CW_USEDEFAULT};
    int y{CW_USEDEFAULT};
    int width{1120};
    int height{700};
    bool maximized{false};
};

struct Win32WindowOptions {
    bool is_main_window{true};
    bool resizable{true};
    bool minimize_box{true};
    bool maximize_box{true};
    bool start_hidden{false};
    bool dark_title_bar{true};
    HWND owner{nullptr};
};

constexpr std::uint32_t kTrayCmdShow = 40001;
constexpr std::uint32_t kTrayCmdAddUrl = 40002;
constexpr std::uint32_t kTrayCmdPauseAll = 40003;
constexpr std::uint32_t kTrayCmdResumeQueue = 40004;
constexpr std::uint32_t kTrayCmdToggleClipboard = 40005;
constexpr std::uint32_t kTrayCmdExit = 40006;

struct Win32Callbacks {
    std::function<void()> on_paint;
    std::function<void(int width, int height, bool minimized)> on_resize;
    std::function<void(float dpi_scale)> on_dpi_changed;
    std::function<void(float x, float y)> on_mouse_move;
    std::function<void(MouseButton button, bool down, float x, float y, bool ctrl, bool shift)>
        on_mouse_button;
    std::function<void(MouseButton button, float x, float y)> on_mouse_double_click;
    std::function<void(float delta, float x, float y, bool ctrl)> on_mouse_wheel;
    std::function<void()> on_mouse_leave;
    std::function<void()> on_capture_lost;
    std::function<void(std::uint32_t vk, bool down, bool ctrl, bool shift, bool alt)> on_key;
    std::function<void(std::uint32_t codepoint)> on_char;
    std::function<void()> on_cursor_tick;
    std::function<void()> on_animation_tick;
    std::function<void(std::vector<std::filesystem::path> files)> on_drop_files;
    std::function<void(std::string url_text)> on_drop_text;
    std::function<void(bool active, std::string hint)> on_drag_state;
    std::function<void(std::uint32_t cmd)> on_tray_command;
    std::function<void()> on_tray_activate;
    std::function<void()> on_clipboard_update;
    std::function<void()> on_system_settings_changed;
    std::function<void()> on_wake;
    std::function<bool()> on_close_requested;
    std::function<void()> on_destroyed;
};

class Win32Window {
public:
    Win32Window();
    ~Win32Window() noexcept;

    Win32Window(const Win32Window&) = delete;
    Win32Window& operator=(const Win32Window&) = delete;

    [[nodiscard]] bool Create(const std::wstring& title, int width, int height,
                              Win32Callbacks callbacks, Win32WindowOptions options = {});
    void Destroy() noexcept;

    static int RunMessageLoop();
    static void PumpPendingMessages() noexcept;

    void RequestRedraw() noexcept;
    void PostWake() noexcept;
    void ScheduleHoverTimer(std::uint32_t delay_ms) noexcept;
    void CancelHoverTimer() noexcept;
    // A zero interval stops the timer.
    void ResetCursorTimer(std::uint32_t interval_ms) noexcept;
    void SetAnimationActive(bool active) noexcept;
    [[nodiscard]] static bool SystemAnimationsEnabled() noexcept;
    void SetDarkTitleBar(bool dark) noexcept;
    void SetWindowTitle(const std::wstring& title) noexcept;
    void SetCursorShape(CursorShape shape) noexcept;
    void ResizeClient(int logical_width, int logical_height) noexcept;

    [[nodiscard]] WindowPlacementState GetPlacementState() const noexcept;
    void RestorePlacementState(const WindowPlacementState& state) noexcept;

    void MinimizeToTray() noexcept;
    void ShowAndRestore() noexcept;
    void ShowWindowNormal() noexcept;
    void HideWindow() noexcept;
    void SetTrayClipboardChecked(bool checked) noexcept { tray_clipboard_checked_ = checked; }
    void SetTaskbarProgress(TaskbarProgressMode mode, std::uint64_t completed,
                            std::uint64_t total) noexcept;
    void ShowTrayBalloon(const std::wstring& title, const std::wstring& message) noexcept;
    void RequestQuit() noexcept;

    [[nodiscard]] bool SetClipboardWatcherEnabled(bool enabled) noexcept;
    [[nodiscard]] static std::string GetClipboardText(HWND owner);
    static bool SetClipboardText(HWND owner, std::string_view utf8);

    [[nodiscard]] static std::optional<std::filesystem::path>
    BrowseFolderDialog(HWND owner, const wchar_t* title = L"Select Download Folder");
    [[nodiscard]] static std::optional<std::filesystem::path>
    BrowseFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter_name,
                     const wchar_t* filter_spec);
    [[nodiscard]] static std::optional<std::filesystem::path>
    SaveFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter_name,
                   const wchar_t* filter_spec, const wchar_t* default_ext,
                   const std::wstring& default_name);

    [[nodiscard]] HWND Hwnd() const noexcept { return hwnd_; }
    [[nodiscard]] int ClientWidth() const noexcept { return client_width_; }
    [[nodiscard]] int ClientHeight() const noexcept { return client_height_; }
    [[nodiscard]] float DpiScale() const noexcept { return dpi_scale_; }
    [[nodiscard]] bool IsMinimized() const noexcept { return minimized_; }
    [[nodiscard]] bool IsVisible() const noexcept {
        return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE && !minimized_;
    }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void AddTrayIcon() noexcept;
    void RemoveTrayIcon() noexcept;
    void ShowTrayContextMenu() noexcept;

    HWND hwnd_{nullptr};
    Win32Callbacks callbacks_;
    int client_width_{1};
    int client_height_{1};
    float dpi_scale_{1.0F};
    CursorShape cursor_shape_{CursorShape::Arrow};
    bool minimized_{false};
    bool restore_maximized_{false};
    bool is_main_window_{true};
    bool anim_timer_active_{false};
    bool tray_added_{false};
    bool tray_clipboard_checked_{true};
    bool com_initialized_{false};
    UINT taskbar_btn_created_msg_{0};
    UINT taskbar_created_msg_{0};
    ComPtr<ITaskbarList3> taskbar_list_;
    TaskbarProgressSummary progress_{};
    bool watching_clipboard_{false};
    bool tracking_mouse_leave_{false};
    IDropTarget* drop_target_{nullptr};
    mutable WindowPlacementState last_placement_{};
    mutable bool has_last_placement_{false};
    std::atomic<bool> wake_pending_{false};
};

} // namespace rdm
