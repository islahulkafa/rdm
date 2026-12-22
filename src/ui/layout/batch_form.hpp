#pragma once

#include "base/utf.hpp"
#include "engine/batch_parser.hpp"
#include "engine/engine.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace rdm {

struct BatchForm {
    struct Item {
        BatchEntry entry;
        std::string display_name;
        bool selected{true};
    };

    AppSettings settings;
    std::vector<std::string> category_options;
    std::size_t category_index{0};
    bool custom_dir{false};
    TextInputState pattern_input;
    TextInputState save_dir_input;
    std::vector<Item> items;
    std::size_t invalid_lines{0};
    bool truncated{false};

    explicit BatchForm(AppSettings cfg) : settings(std::move(cfg)) {
        category_options.emplace_back("Auto");
        for (const auto& rule : settings.categories) {
            if (!rule.name.empty()) {
                category_options.push_back(rule.name);
            }
        }
        pattern_input = TextInputState("", "https://example.com/file[01-10].zip");
        pattern_input.Blur();
        save_dir_input = TextInputState(
            WideToUtf8(settings.default_save_dir.wstring()).value_or(""), "");
        save_dir_input.cursor = 0;
        save_dir_input.anchor = 0;
        save_dir_input.Blur();
    }

    [[nodiscard]] static std::string DeriveDisplayName(const BatchEntry& entry) {
        if (!entry.filename.empty()) {
            return entry.filename;
        }
        std::string_view path = entry.url;
        if (const std::size_t q = path.find_first_of("?#"); q != std::string_view::npos) {
            path = path.substr(0, q);
        }
        if (const std::size_t slash = path.rfind('/');
            slash != std::string_view::npos && slash + 1U < path.size()) {
            return std::string(path.substr(slash + 1U));
        }
        return entry.url;
    }

    void LoadText(std::string_view text) {
        auto parsed = ParseBatchText(text);
        items.clear();
        items.reserve(parsed.entries.size());
        for (auto& e : parsed.entries) {
            std::string name = DeriveDisplayName(e);
            items.push_back(Item{
                .entry = std::move(e),
                .display_name = std::move(name),
                .selected = true,
            });
        }
        invalid_lines = parsed.invalid_lines;
        truncated = parsed.truncated;
    }

    void ExpandPattern() { LoadText(pattern_input.text); }

    void SelectAll() noexcept {
        for (auto& it : items) {
            it.selected = true;
        }
    }

    void ClearSelection() noexcept {
        for (auto& it : items) {
            it.selected = false;
        }
    }

    void Toggle(std::size_t index) noexcept {
        if (index < items.size()) {
            items.at(index).selected = !items.at(index).selected;
        }
    }

    [[nodiscard]] std::size_t SelectedCount() const noexcept {
        std::size_t n = 0;
        for (const auto& it : items) {
            if (it.selected) {
                ++n;
            }
        }
        return n;
    }

    void SelectCategory(std::size_t idx) {
        if (idx >= category_options.size()) {
            return;
        }
        category_index = idx;
        if (!custom_dir) {
            const std::string& cat = category_options.at(category_index);
            const auto dir = (cat == "Auto") ? settings.default_save_dir
                                             : settings.SaveDirForCategory(cat);
            save_dir_input.SetText(WideToUtf8(dir.wstring()).value_or(""));
            save_dir_input.cursor = 0;
            save_dir_input.anchor = 0;
        }
    }

    void SetCustomSaveDir(const std::filesystem::path& dir) {
        custom_dir = true;
        save_dir_input.SetText(WideToUtf8(dir.wstring()).value_or(""));
        save_dir_input.cursor = 0;
        save_dir_input.anchor = 0;
    }

    [[nodiscard]] std::vector<AddDownloadRequest> BuildRequests(bool start_immediately) const {
        std::vector<AddDownloadRequest> out;
        const std::string& cat = category_options.at(
            std::min(category_index, category_options.size() - 1U));
        const std::filesystem::path custom =
            custom_dir ? std::filesystem::path(Utf8ToWide(save_dir_input.text).value_or(L""))
                       : std::filesystem::path{};

        for (const auto& it : items) {
            if (!it.selected) {
                continue;
            }
            AddDownloadRequest req;
            req.url = it.entry.url;
            req.filename = it.entry.filename;
            req.referer = it.entry.referer;
            req.cookies = it.entry.cookies;
            if (cat != "Auto") {
                req.category = cat;
            }
            if (!custom.empty()) {
                req.save_dir = custom;
            }
            req.start_immediately = start_immediately;
            out.push_back(std::move(req));
        }
        return out;
    }
};

} // namespace rdm
