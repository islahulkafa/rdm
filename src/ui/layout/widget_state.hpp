#pragma once

#include "ui/layout/yoga_node.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rdm {

struct TextInputState {
    struct UndoSnapshot {
        std::string text;
        std::size_t cursor{0};
        std::size_t anchor{0};
    };

    enum class EditGroup : std::uint8_t { None, Insert, Delete, Replace };

    TextInputState() = default;
    TextInputState(std::string initial_text, std::string initial_placeholder)
        : text(std::move(initial_text)), placeholder(std::move(initial_placeholder)) {
        cursor = text.size();
        anchor = cursor;
    }

    std::string text;
    std::string placeholder;
    std::size_t cursor{0};
    std::size_t anchor{0};
    bool focused{false};
    float scroll_x{0.0F};
    bool mouse_selecting{false};
    std::chrono::steady_clock::time_point last_click_at{};
    float last_click_x{0.0F};
    float last_click_y{0.0F};
    std::uint8_t click_streak{0};
    std::vector<UndoSnapshot> undo_stack;
    std::vector<UndoSnapshot> redo_stack;
    EditGroup last_edit_group{EditGroup::None};

    void SetText(std::string value);
    void Focus(bool select_all = false) noexcept;
    void Blur() noexcept;

    [[nodiscard]] bool HasSelection() const noexcept { return cursor != anchor; }
    [[nodiscard]] std::pair<std::size_t, std::size_t> SelectionRange() const noexcept;
    [[nodiscard]] std::string_view SelectedText() const noexcept;

    void SelectAll() noexcept;
    void SelectWordAt(std::size_t byte_pos) noexcept;
    void DeleteSelection();
    void InsertText(std::string_view utf8);
    void InsertChar(std::uint32_t codepoint);
    void Backspace();
    void DeleteForward();
    void DeleteWordBackward();
    void DeleteWordForward();
    void MoveLeft(bool extend_selection) noexcept;
    void MoveRight(bool extend_selection) noexcept;
    void MoveWordLeft(bool extend_selection) noexcept;
    void MoveWordRight(bool extend_selection) noexcept;
    void MoveHome(bool extend_selection) noexcept;
    void MoveEnd(bool extend_selection) noexcept;

    bool Undo();
    bool Redo();
    [[nodiscard]] bool CanUndo() const noexcept { return !undo_stack.empty(); }
    [[nodiscard]] bool CanRedo() const noexcept { return !redo_stack.empty(); }
    void ClearHistory() noexcept;
    void EnsureCursorVisible(float cursor_px, float viewport_w, float margin = 6.0F) noexcept;
    std::uint8_t RegisterClick(float x, float y) noexcept;

private:
    void RecordUndo(EditGroup group);
};

struct TextInputKeyCallbacks {
    std::function<std::string()> get_clipboard;
    std::function<void(std::string_view)> set_clipboard;
};

[[nodiscard]] bool HandleTextInputKey(TextInputState& input, std::uint32_t vk, bool ctrl,
                                      bool shift, const TextInputKeyCallbacks& cb = {},
                                      bool* out_modified = nullptr);

struct ScrollState {
    float offset_y{0.0F};
    float target_offset_y{0.0F};
    float content_height{0.0F};
    float viewport_height{0.0F};
    bool scrollbar_dragging{false};
    float scrollbar_drag_offset{0.0F};

    void SetBounds(float content_h, float viewport_h) noexcept;
    void ScrollBy(float delta_y) noexcept;
    void SmoothScrollBy(float delta_y, bool animate) noexcept;
    void ScrollToSmooth(float y, bool animate) noexcept;
    bool StepAnimation(float dt_sec, bool animate) noexcept;
    void Clamp() noexcept;
    [[nodiscard]] bool IsAnimating() const noexcept;
    [[nodiscard]] float MaxScroll() const noexcept;
    [[nodiscard]] float ScrollbarInset(float width = 12.0F) const noexcept {
        return MaxScroll() > 0.0F ? width : 0.0F;
    }
    [[nodiscard]] UiRect ScrollbarThumbRect(UiRect track) const noexcept;
    [[nodiscard]] static UiRect ScrollbarTrackRect(UiRect container, float width = 10.0F,
                                                   float margin = 2.0F) noexcept;
    bool BeginScrollbarDrag(UiRect track, float x, float y) noexcept;
    bool UpdateScrollbarDrag(UiRect track, float y) noexcept;
    void EndScrollbarDrag() noexcept { scrollbar_dragging = false; }
};

struct SplitPaneState {
    float bottom_height{220.0F};
    float min_bottom_height{110.0F};
    float max_bottom_height{480.0F};
    bool dragging{false};
    float drag_start_y{0.0F};
    float drag_start_height{220.0F};

    void BeginDrag(float pointer_y) noexcept;
    void UpdateDrag(float pointer_y, float total_available_height) noexcept;
    void EndDrag() noexcept;
};

struct TooltipZone {
    UiRect rect{};
    std::string text;
};

struct DropdownState {
    bool open{false};
    int id{0};
    std::size_t selected_index{0};
    std::vector<std::string> options;
    UiRect trigger_rect{};
    UiRect popup_rect{};
    std::vector<UiRect> item_rects;

    void Close() noexcept;
    [[nodiscard]] std::optional<std::size_t> HitTestItem(float x, float y) const noexcept;
};

void LayoutDropdownPopup(DropdownState& state, UiRect trigger, float window_w, float window_h,
                         float item_h = 24.0F, float min_w = 0.0F) noexcept;

struct DialogMetrics {
    static constexpr float kMargin = 12.0F;
    static constexpr float kFooterH = 44.0F;
    static constexpr float kInputH = 26.0F;
    static constexpr float kButtonH = 28.0F;
    static constexpr float kGroupPad = 12.0F;
    static constexpr float kGroupTopOffset = 22.0F;
    static constexpr float kRowGap = 8.0F;
    static constexpr float kSectionGap = 10.0F;
};

[[nodiscard]] UiRect ComputeDialogBodyRect(float win_w, float win_h) noexcept;
[[nodiscard]] std::pair<UiRect, UiRect> ComputeDialogFooterButtons(float win_w, float win_h,
                                                                   float primary_w = 92.0F,
                                                                   float cancel_w = 88.0F) noexcept;
bool CycleTextInputFocus(std::span<TextInputState* const> inputs, bool reverse) noexcept;

[[nodiscard]] std::string FormatBytes(std::uint64_t bytes);
[[nodiscard]] std::string FormatSpeed(std::uint64_t bytes_per_sec);
[[nodiscard]] std::string FormatEta(std::uint64_t seconds);
[[nodiscard]] UiRect ComputeSearchClearRect(UiRect search_rect) noexcept;

enum class TaskbarProgressMode : std::uint8_t { None = 0, Normal = 1, Paused = 2, Error = 3 };

struct TaskbarDownloadInput {
    bool is_downloading{false};
    bool is_paused{false};
    bool is_error{false};
    bool is_complete{false};
    std::uint64_t downloaded_bytes{0};
    std::uint64_t total_bytes{0};
};

struct TaskbarProgressSummary {
    TaskbarProgressMode mode{TaskbarProgressMode::None};
    std::uint64_t completed{0};
    std::uint64_t total{0};

    [[nodiscard]] bool operator==(const TaskbarProgressSummary&) const = default;
};

[[nodiscard]] TaskbarProgressSummary
ComputeTaskbarProgress(std::span<const TaskbarDownloadInput> items) noexcept;

} // namespace rdm
