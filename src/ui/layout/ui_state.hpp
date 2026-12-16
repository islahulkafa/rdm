#pragma once

#include <array>
#include <cstddef>
#include <filesystem>

#include "base/result.hpp"
#include "ui/layout/table_model.hpp"

namespace rdm {

struct UiState {
    bool has_window_rect{false};
    int window_x{0};
    int window_y{0};
    int window_w{1160};
    int window_h{680};
    bool window_maximized{false};
    bool sidebar_visible{true};
    std::size_t sort_column{0};
    bool sort_ascending{true};
    std::array<float, kTableColumnCount> custom_col_widths{};
    std::array<bool, kTableColumnCount> visible_cols{kDefaultVisibleColumns};
    std::array<std::size_t, kTableColumnCount> column_order{kDefaultColumnOrder};
};

[[nodiscard]] std::string EncodeUiState(const UiState& state);
[[nodiscard]] Result<UiState> DecodeUiState(std::string_view json_text);
[[nodiscard]] Result<UiState> LoadUiState(const std::filesystem::path& path);
[[nodiscard]] Result<void> SaveUiStateAtomic(const std::filesystem::path& path,
                                             const UiState& state);

} // namespace rdm
