#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace rdm {

struct VisibleRows {
    std::size_t first{0};
    std::size_t last_exclusive{0};
    float first_row_y{0.0F};
};

[[nodiscard]] inline VisibleRows ComputeVisibleRows(std::size_t total_rows, float row_height,
                                                    float scroll_y,
                                                    float viewport_height) noexcept {
    if (total_rows == 0U || row_height <= 0.0F || viewport_height <= 0.0F) {
        return {};
    }
    const float clamped_scroll = std::max(0.0F, scroll_y);
    const auto first = static_cast<std::size_t>(std::floor(clamped_scroll / row_height));
    if (first >= total_rows) {
        return {};
    }
    const float first_y = static_cast<float>(first) * row_height - clamped_scroll;
    const auto visible_count =
        static_cast<std::size_t>(std::ceil((viewport_height - first_y) / row_height));
    const std::size_t last = std::min(total_rows, first + visible_count);
    return VisibleRows{first, last, first_y};
}

// 8 IDM-style columns: File Name, Q, Size, Status, Time left, Transfer rate, Last Try Date, Save to
inline constexpr std::size_t kTableColumnCount = 8U;
inline constexpr std::size_t kTableNameColumn = 0U;
inline constexpr std::array<bool, kTableColumnCount> kDefaultVisibleColumns{
    true, true, true, true, true, true, true, true};
inline constexpr std::array<std::size_t, kTableColumnCount> kDefaultColumnOrder{0, 1, 2, 3,
                                                                                4, 5, 6, 7};
inline constexpr std::array<float, kTableColumnCount> kMinTableColumnWidths{
    140.0F, 34.0F, 64.0F, 76.0F, 66.0F, 78.0F, 96.0F, 110.0F};

[[nodiscard]] inline std::array<std::size_t, kTableColumnCount>
NormalizeColumnOrder(std::span<const std::size_t> raw) noexcept {
    std::array<std::size_t, kTableColumnCount> out{};
    std::array<bool, kTableColumnCount> seen{};
    std::size_t pos = 0U;
    for (std::size_t col : raw) {
        if (col < kTableColumnCount && !seen[col]) {
            seen[col] = true;
            out[pos++] = col;
        }
    }
    for (std::size_t col = 0U; col < kTableColumnCount; ++col) {
        if (!seen[col]) {
            out[pos++] = col;
        }
    }
    return out;
}

[[nodiscard]] inline std::optional<std::size_t>
HitTestColumnHeaderOrdered(float local_x,
                           std::span<const float, kTableColumnCount> col_widths,
                           std::span<const std::size_t, kTableColumnCount> col_order) noexcept {
    if (local_x < 0.0F) {
        return std::nullopt;
    }
    float x = 0.0F;
    for (std::size_t col : col_order) {
        if (col >= kTableColumnCount || col_widths[col] <= 0.0F) {
            continue;
        }
        if (local_x >= x && local_x < x + col_widths[col]) {
            return col;
        }
        x += col_widths[col];
    }
    return std::nullopt;
}

[[nodiscard]] inline std::optional<std::size_t>
HitTestColumnDividerOrdered(float local_x,
                            std::span<const float, kTableColumnCount> col_widths,
                            std::span<const std::size_t, kTableColumnCount> col_order,
                            float tolerance = 4.0F) noexcept {
    std::optional<std::size_t> last_visible;
    for (std::size_t col : col_order) {
        if (col < kTableColumnCount && col_widths[col] > 0.0F) {
            last_visible = col;
        }
    }
    if (!last_visible.has_value()) {
        return std::nullopt;
    }
    float x = 0.0F;
    for (std::size_t col : col_order) {
        if (col >= kTableColumnCount || col_widths[col] <= 0.0F) {
            continue;
        }
        x += col_widths[col];
        if (col != *last_visible && std::abs(local_x - x) <= tolerance) {
            return col;
        }
    }
    return std::nullopt;
}

struct ColumnDropTarget {
    std::size_t visual_slot{0};
    float indicator_x{0.0F};
};

[[nodiscard]] inline ColumnDropTarget
ComputeColumnDropTarget(float local_x,
                        std::span<const float, kTableColumnCount> col_widths,
                        std::span<const std::size_t, kTableColumnCount> col_order) noexcept {
    float x = 0.0F;
    std::size_t slot = 0U;
    for (std::size_t i = 0U; i < kTableColumnCount; ++i) {
        const std::size_t col = col_order[i];
        if (col >= kTableColumnCount || col_widths[col] <= 0.0F) {
            continue;
        }
        const float mid = x + col_widths[col] * 0.5F;
        if (local_x < mid) {
            return ColumnDropTarget{i, x};
        }
        x += col_widths[col];
        slot = i + 1U;
    }
    return ColumnDropTarget{slot, x};
}

inline void ReorderColumn(std::array<std::size_t, kTableColumnCount>& col_order,
                          std::size_t dragged_logical_col,
                          std::size_t target_visual_slot) noexcept {
    std::size_t src = kTableColumnCount;
    for (std::size_t i = 0U; i < kTableColumnCount; ++i) {
        if (col_order[i] == dragged_logical_col) {
            src = i;
            break;
        }
    }
    if (src >= kTableColumnCount) {
        return;
    }
    std::size_t dst = std::min(target_visual_slot, kTableColumnCount);
    if (dst == src || dst == src + 1U) {
        return;
    }
    if (dst > src) {
        --dst;
    }
    if (src < dst) {
        for (std::size_t i = src; i < dst; ++i) {
            col_order[i] = col_order[i + 1U];
        }
    } else {
        for (std::size_t i = src; i > dst; --i) {
            col_order[i] = col_order[i - 1U];
        }
    }
    col_order[dst] = dragged_logical_col;
}

[[nodiscard]] inline std::array<float, kTableColumnCount>
ComputeTableColumnWidths(float available_width,
                         std::span<const float, kTableColumnCount> custom_widths,
                         std::span<const bool, kTableColumnCount> visible_cols) noexcept {
    std::array<float, kTableColumnCount> cols{246.0F, 38.0F, 84.0F, 104.0F,
                                              82.0F,  98.0F, 124.0F, 180.0F};
    if (available_width <= 0.0F) {
        cols.fill(0.0F);
        return cols;
    }

    std::array<bool, kTableColumnCount> vis{};
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        vis[i] = visible_cols[i];
    }
    vis[kTableNameColumn] = true;

    bool has_custom = false;
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        if (!vis[i]) {
            cols[i] = 0.0F;
        } else if (custom_widths[i] > 0.0F) {
            has_custom = true;
            cols[i] = std::max(kMinTableColumnWidths[i], custom_widths[i]);
        }
    }

    if (has_custom) {
        float sum = 0.0F;
        for (float w : cols) {
            sum += w;
        }
        if (sum > available_width && sum > 0.0F) {
            const float scale = available_width / sum;
            for (float& w : cols) {
                w *= scale;
            }
        }
        return cols;
    }

    float secondary_sum = 0.0F;
    for (std::size_t i = 0; i < cols.size(); ++i) {
        if (i != kTableNameColumn) {
            secondary_sum += cols[i];
        }
    }

    constexpr float kMinNameWidth = 150.0F;
    constexpr float kMaxNameWidth = 320.0F;
    if (available_width >= kMinNameWidth + secondary_sum) {
        const float extra = available_width - secondary_sum;
        cols[kTableNameColumn] = std::min(kMaxNameWidth, extra);
        if (extra > kMaxNameWidth) {
            const float fixed_q = cols[1];
            const float flex_sum = secondary_sum - fixed_q;
            if (flex_sum > 0.0F) {
                const float scale = (available_width - cols[kTableNameColumn] - fixed_q) / flex_sum;
                for (std::size_t i = 0; i < cols.size(); ++i) {
                    if (i != kTableNameColumn && i != 1U) {
                        cols[i] *= scale;
                    }
                }
            }
        }
        return cols;
    }

    constexpr std::array<std::size_t, 5> kDropOrder{7, 6, 4, 5, 1};
    for (std::size_t drop_idx : kDropOrder) {
        if (available_width < kMinNameWidth + secondary_sum && cols[drop_idx] > 0.0F) {
            secondary_sum -= cols[drop_idx];
            cols[drop_idx] = 0.0F;
        }
    }

    if (available_width >= kMinNameWidth + secondary_sum) {
        cols[kTableNameColumn] = available_width - secondary_sum;
        return cols;
    }

    const float target_name = std::min(kMinNameWidth, available_width * 0.36F);
    const float rem = std::max(0.0F, available_width - target_name);
    const float scale = secondary_sum > 0.0F ? (rem / secondary_sum) : 0.0F;
    cols[kTableNameColumn] = target_name;
    for (std::size_t i = 0; i < cols.size(); ++i) {
        if (i != kTableNameColumn) {
            cols[i] *= scale;
        }
    }
    return cols;
}

[[nodiscard]] inline std::array<float, kTableColumnCount>
ComputeTableColumnWidths(float available_width) noexcept {
    static constexpr std::array<float, kTableColumnCount> kNoCustom{};
    return ComputeTableColumnWidths(available_width, kNoCustom, kDefaultVisibleColumns);
}

inline void ResizeTableColumnOrdered(std::array<float, kTableColumnCount>& custom_widths,
                                     std::span<const float, kTableColumnCount> current_widths,
                                     std::span<const std::size_t, kTableColumnCount> col_order,
                                     std::size_t col, float new_width,
                                     float available_width) noexcept {
    if (col >= kTableColumnCount || current_widths[col] <= 0.0F) {
        return;
    }
    for (std::size_t i = 0; i < kTableColumnCount; ++i) {
        if (custom_widths[i] <= 0.0F && current_widths[i] > 0.0F) {
            custom_widths[i] = current_widths[i];
        }
    }
    std::optional<std::size_t> next_col;
    bool found_self = false;
    for (std::size_t ord : col_order) {
        if (ord == col) {
            found_self = true;
            continue;
        }
        if (found_self && ord < kTableColumnCount && current_widths[ord] > 0.0F) {
            next_col = ord;
            break;
        }
    }
    const float min_w = kMinTableColumnWidths[col];
    if (next_col.has_value()) {
        const float pair_total = current_widths[col] + current_widths[*next_col];
        const float max_w = std::max(min_w, pair_total - kMinTableColumnWidths[*next_col]);
        const float clamped = std::clamp(new_width, min_w, max_w);
        custom_widths[col] = clamped;
        custom_widths[*next_col] = pair_total - clamped;
        return;
    }
    const float max_w = std::max(min_w, available_width - 120.0F);
    custom_widths[col] = std::clamp(new_width, min_w, max_w);
}

enum class RowNavKey : std::uint8_t { Up = 0, Down = 1, PageUp = 2, PageDown = 3, Home = 4, End = 5 };

[[nodiscard]] inline std::optional<std::size_t>
ComputeNextRowIndex(std::optional<std::size_t> current, std::size_t row_count,
                    std::size_t page_rows, RowNavKey key) noexcept {
    if (row_count == 0U) {
        return std::nullopt;
    }
    const std::size_t last = row_count - 1U;
    if (!current.has_value()) {
        return (key == RowNavKey::Up || key == RowNavKey::End) ? last : 0U;
    }
    const std::size_t cur = std::min(*current, last);
    const std::size_t step = std::max<std::size_t>(1U, page_rows);
    switch (key) {
    case RowNavKey::Up:
        return cur > 0U ? cur - 1U : 0U;
    case RowNavKey::Down:
        return std::min(last, cur + 1U);
    case RowNavKey::PageUp:
        return cur > step ? cur - step : 0U;
    case RowNavKey::PageDown:
        return (last - cur > step) ? (cur + step) : last;
    case RowNavKey::Home:
        return 0U;
    case RowNavKey::End:
        return last;
    }
    return cur;
}

[[nodiscard]] inline float ScrollOffsetForRow(std::size_t row_index, float row_height,
                                              float current_scroll_y,
                                              float viewport_height) noexcept {
    if (row_height <= 0.0F || viewport_height <= 0.0F) {
        return std::max(0.0F, current_scroll_y);
    }
    const float row_top = static_cast<float>(row_index) * row_height;
    const float row_bottom = row_top + row_height;
    const float scroll = std::max(0.0F, current_scroll_y);
    if (row_top < scroll) {
        return row_top;
    }
    if (row_bottom > scroll + viewport_height) {
        return std::max(0.0F, row_bottom - viewport_height);
    }
    return scroll;
}

} // namespace rdm
