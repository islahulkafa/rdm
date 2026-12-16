#include "ui/layout/ui_state.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <fstream>

#include "base/json.hpp"
#include "engine/file_naming.hpp"

namespace rdm {

std::string EncodeUiState(const UiState& state) {
    JsonObject root;
    root["version"] = std::int64_t{1};
    root["has_window_rect"] = state.has_window_rect;
    root["window_x"] = static_cast<std::int64_t>(state.window_x);
    root["window_y"] = static_cast<std::int64_t>(state.window_y);
    root["window_w"] = static_cast<std::int64_t>(state.window_w);
    root["window_h"] = static_cast<std::int64_t>(state.window_h);
    root["window_maximized"] = state.window_maximized;
    root["sidebar_visible"] = state.sidebar_visible;
    root["sort_column"] = static_cast<std::int64_t>(state.sort_column);
    root["sort_ascending"] = state.sort_ascending;

    JsonArray widths;
    for (float w : state.custom_col_widths) {
        widths.emplace_back(static_cast<std::int64_t>(std::llround(std::max(0.0F, w))));
    }
    root["custom_col_widths"] = std::move(widths);

    JsonArray vis;
    for (bool v : state.visible_cols) {
        vis.emplace_back(v);
    }
    root["visible_cols"] = std::move(vis);

    JsonArray ord;
    for (std::size_t c : state.column_order) {
        ord.emplace_back(static_cast<std::int64_t>(c));
    }
    root["column_order"] = std::move(ord);

    return JsonValue(std::move(root)).Dump(2);
}

Result<UiState> DecodeUiState(std::string_view json_text) {
    auto parsed = JsonValue::Parse(json_text);
    if (!parsed.has_value() || !parsed->IsObject()) {
        return MakeError(ErrorCode::ParseError, "UI state is not a JSON object");
    }

    UiState s;
    if (const auto* v = parsed->Find("has_window_rect"); v != nullptr && v->IsBool()) {
        s.has_window_rect = v->AsBool();
    }
    if (const auto* v = parsed->Find("window_x"); v != nullptr && v->IsInt()) {
        s.window_x = static_cast<int>(std::clamp<std::int64_t>(v->AsInt(), -32000, 32000));
    }
    if (const auto* v = parsed->Find("window_y"); v != nullptr && v->IsInt()) {
        s.window_y = static_cast<int>(std::clamp<std::int64_t>(v->AsInt(), -32000, 32000));
    }
    if (const auto* v = parsed->Find("window_w"); v != nullptr && v->IsInt()) {
        s.window_w = static_cast<int>(std::clamp<std::int64_t>(v->AsInt(), 640, 16000));
    }
    if (const auto* v = parsed->Find("window_h"); v != nullptr && v->IsInt()) {
        s.window_h = static_cast<int>(std::clamp<std::int64_t>(v->AsInt(), 420, 16000));
    }
    if (const auto* v = parsed->Find("window_maximized"); v != nullptr && v->IsBool()) {
        s.window_maximized = v->AsBool();
    }
    if (const auto* v = parsed->Find("sidebar_visible"); v != nullptr && v->IsBool()) {
        s.sidebar_visible = v->AsBool();
    }
    if (const auto* v = parsed->Find("sort_column"); v != nullptr && v->IsInt()) {
        s.sort_column = static_cast<std::size_t>(
            std::clamp<std::int64_t>(v->AsInt(), 0, kTableColumnCount - 1U));
    }
    if (const auto* v = parsed->Find("sort_ascending"); v != nullptr && v->IsBool()) {
        s.sort_ascending = v->AsBool();
    }
    if (const auto* v = parsed->Find("custom_col_widths"); v != nullptr && v->IsArray()) {
        const auto& arr = v->AsArray();
        const std::size_t n = std::min(arr.size(), s.custom_col_widths.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (arr[i].IsInt()) {
                s.custom_col_widths[i] =
                    static_cast<float>(std::clamp<std::int64_t>(arr[i].AsInt(), 0, 4000));
            }
        }
    }
    if (const auto* v = parsed->Find("visible_cols"); v != nullptr && v->IsArray()) {
        const auto& arr = v->AsArray();
        const std::size_t n = std::min(arr.size(), s.visible_cols.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (arr[i].IsBool()) {
                s.visible_cols[i] = arr[i].AsBool();
            }
        }
    }
    if (const auto* v = parsed->Find("column_order"); v != nullptr && v->IsArray()) {
        std::vector<std::size_t> raw;
        for (const auto& elem : v->AsArray()) {
            if (elem.IsInt() && elem.AsInt() >= 0 &&
                elem.AsInt() < static_cast<std::int64_t>(kTableColumnCount)) {
                raw.push_back(static_cast<std::size_t>(elem.AsInt()));
            }
        }
        s.column_order = NormalizeColumnOrder(raw);
    }
    s.visible_cols[kTableNameColumn] = true;
    return s;
}

Result<UiState> LoadUiState(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return MakeError(ErrorCode::NotFound, "UI state file not found");
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return MakeError(ErrorCode::IoError, "Failed to open UI state file");
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return DecodeUiState(raw);
}

Result<void> SaveUiStateAtomic(const std::filesystem::path& path, const UiState& state) {
    const std::string data = EncodeUiState(state);
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    const auto ext_tmp = ToExtendedLengthPath(tmp);
    const auto ext_dst = ToExtendedLengthPath(path);

    HANDLE h = CreateFileW(ext_tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "Failed to open UI state tmp",
                         static_cast<int>(GetLastError()));
    }
    DWORD written = 0;
    if (!data.empty() &&
        !WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr)) {
        CloseHandle(h);
        return MakeError(ErrorCode::IoError, "Failed writing UI state tmp");
    }
    FlushFileBuffers(h);
    CloseHandle(h);

    if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return MakeError(ErrorCode::IoError, "Failed replacing UI state file",
                         static_cast<int>(GetLastError()));
    }
    return {};
}

} // namespace rdm
