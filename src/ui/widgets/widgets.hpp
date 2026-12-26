#pragma once

#include "ui/layout/animation.hpp"
#include "ui/layout/complete_summary.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/icons.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rdm {

enum class TextAlign {
    Left,
    Center,
    Right,
};

struct ContextMenuItem {
    std::string label;
    std::optional<IconId> icon;
    std::uint32_t command_id{0};
    bool is_separator{false};
    bool destructive{false};
    bool checkable{false};
    bool checked{false};
    AnimatedFloat check_anim{0.0F, 0.0F, 18.0F};
    SkRect rect{SkRect::MakeEmpty()};
};

[[nodiscard]] inline SkColor ToSkColor(ColorRgba c) noexcept {
    return SkColorSetARGB(c.a, c.r, c.g, c.b);
}

[[nodiscard]] inline SkColor ToSkColor(ColorRgba c, std::uint8_t alpha) noexcept {
    return SkColorSetARGB(alpha, c.r, c.g, c.b);
}

[[nodiscard]] inline SkRect ToSkRect(UiRect r) noexcept {
    return SkRect::MakeXYWH(r.x, r.y, r.w, r.h);
}

[[nodiscard]] inline UiRect FromSkRect(SkRect r) noexcept {
    return UiRect{r.x(), r.y(), r.width(), r.height()};
}

[[nodiscard]] inline SkRect SearchInputClearRect(SkRect rect) noexcept {
    const float sz = 16.0F;
    return SkRect::MakeXYWH(rect.right() - sz - 5.0F, rect.centerY() - sz * 0.5F, sz, sz);
}

enum class VerticalAlign : std::uint8_t { Top = 0, Center = 1 };

[[nodiscard]] std::string EllipsizeText(std::string_view text, const SkFont& font,
                                        float max_width);

[[nodiscard]] std::vector<std::string> WrapText(std::string_view text, const SkFont& font,
                                                float max_width);

void DrawTextBox(SkCanvas* canvas, std::string_view text, const SkFont& font, ColorRgba color,
                 SkRect rect, TextAlign align = TextAlign::Left, bool ellipsize = true);

float DrawWrappedTextBox(SkCanvas* canvas, std::string_view text, const SkFont& font,
                         ColorRgba color, SkRect rect, TextAlign align = TextAlign::Left,
                         VerticalAlign v_align = VerticalAlign::Top, float line_height = 0.0F);

void DrawFocusRing(SkCanvas* canvas, SkRect rect, const ThemePalette& palette,
                   float inset = 2.5F, float radius = 2.0F);

void DrawToolbarButton(SkCanvas* canvas, SkRect rect, std::string_view label, const SkFont& font,
                       const ThemePalette& palette, bool hovered, bool active, bool enabled,
                       bool primary = false, bool destructive = false);

void DrawIconButton(SkCanvas* canvas, SkRect rect, IconId icon, const ThemePalette& palette,
                    bool hovered, bool active, bool enabled, bool primary = false,
                    float hover_t = -1.0F,
                    std::optional<ColorRgba> icon_color = std::nullopt);

void DrawIdmToolbarButton(SkCanvas* canvas, SkRect rect, IconId icon, std::string_view label,
                          const SkFont& font, const ThemePalette& palette, ColorRgba icon_color,
                          bool hovered, bool active, bool enabled);

void DrawGroupBox(SkCanvas* canvas, SkRect rect, std::string_view title, const SkFont& font,
                  const ThemePalette& palette);

void DrawClassicTabButton(SkCanvas* canvas, SkRect rect, std::string_view label, IconId icon,
                          ColorRgba icon_color, const SkFont& font, const ThemePalette& palette,
                          bool active, bool hovered, bool bottom_attached = false);

void DrawTooltip(SkCanvas* canvas, SkRect anchor_rect, float window_w, float window_h,
                 std::string_view text, const SkFont& font, const ThemePalette& palette,
                 float opacity = 1.0F);

void DrawDropdownTrigger(SkCanvas* canvas, SkRect rect, std::string_view selected_label,
                         const SkFont& font, const ThemePalette& palette, bool hovered, bool open,
                         bool enabled = true);

void DrawDropdownPopup(SkCanvas* canvas, const DropdownState& state, float mouse_x, float mouse_y,
                       const SkFont& font, const ThemePalette& palette);

[[nodiscard]] SkRect TextInputInnerRect(SkRect rect, const TextInputState& input,
                                          bool leading_search_icon, bool enabled) noexcept;
[[nodiscard]] std::size_t HitTestTextInputByte(std::string_view text, const SkFont& font,
                                               float local_x) noexcept;
bool HandleTextInputMouseDown(TextInputState& input, SkRect rect, const SkFont& font, float x,
                              float y, bool leading_search_icon, bool enabled, bool shift) noexcept;
bool HandleTextInputMouseMove(TextInputState& input, SkRect rect, const SkFont& font, float x,
                              bool leading_search_icon, bool enabled) noexcept;

void DrawSearchInput(SkCanvas* canvas, SkRect rect, TextInputState& input, const SkFont& font,
                     const ThemePalette& palette, bool show_cursor, bool leading_search_icon = true,
                     bool enabled = true, bool clear_hovered = false);

float DrawKeycap(SkCanvas* canvas, float x, float y, std::string_view label, const SkFont& font,
                 const ThemePalette& palette);

void DrawDialogFooter(SkCanvas* canvas, SkRect content, float footer_y,
                      const ThemePalette& palette);

void DrawClassicDialogFooter(SkCanvas* canvas, float win_w, float win_h,
                             const ThemePalette& palette, std::string_view error_text,
                             const SkFont* error_font, float error_max_x = 0.0F);

void DrawInsetListFrame(SkCanvas* canvas, SkRect rect, const ThemePalette& palette);

struct TabIndicatorSpan {
    float x{0.0F};
    float width{0.0F};
};

void DrawTabBar(SkCanvas* canvas, SkRect rect, std::span<const std::string_view> labels,
                std::size_t active_tab, std::optional<std::size_t> hovered_tab, const SkFont& font,
                const ThemePalette& palette,
                std::optional<TabIndicatorSpan> active_indicator = std::nullopt,
                std::span<const float> hover_alphas = {});

[[nodiscard]] TabIndicatorSpan TabBarActiveIndicator(SkRect rect,
                                                     std::span<const std::string_view> labels,
                                                     std::size_t active_tab, const SkFont& font);
[[nodiscard]] std::optional<std::size_t> HitTestTabBar(SkRect rect, std::size_t tab_count, float x,
                                                       float y) noexcept;

void DrawCheckbox(SkCanvas* canvas, SkRect rect, bool checked, std::string_view label,
                  const SkFont& font, const ThemePalette& palette, float check_t = -1.0F,
                  bool indeterminate = false);

void DrawProgressBar(SkCanvas* canvas, SkRect rect, double progress, ColorRgba fill_color,
                     const SkFont& font, const ThemePalette& palette, bool show_label = true);

void DrawSplitHandle(SkCanvas* canvas, SkRect rect, bool hovered_or_dragging,
                     const ThemePalette& palette);

void DrawScrollbar(SkCanvas* canvas, SkRect container_rect, const ScrollState& scroll,
                   float mouse_x, float mouse_y, const ThemePalette& palette);

void LayoutContextMenu(std::vector<ContextMenuItem>& items, SkRect& out_menu_rect, float anchor_x,
                       float anchor_y, float viewport_w, float viewport_h, const SkFont& font,
                       float min_width = 160.0F);

void DrawContextMenu(SkCanvas* canvas, SkRect menu_rect, std::span<const ContextMenuItem> items,
                     float mouse_x, float mouse_y, const SkFont& font, const ThemePalette& palette,
                     float reveal_t = 1.0F);

void DrawTreeViewBranches(SkCanvas* canvas, float base_x, float row_y, float row_h,
                          std::uint16_t depth, std::uint32_t branch_mask, bool is_last_sibling,
                          bool is_folder, bool expanded, const ThemePalette& palette);

void DrawRdmLogo(SkCanvas* canvas, SkRect rect, const ThemePalette& palette);

void DrawFileBadge(SkCanvas* canvas, float cx, float top_y, const FileBadgeVisual& vis,
                   const SkFont& font, const ThemePalette& palette,
                   bool show_completed_check = false);

} // namespace rdm
