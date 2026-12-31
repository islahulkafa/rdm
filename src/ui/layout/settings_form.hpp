#pragma once

#include "base/utf.hpp"
#include "engine/file_naming.hpp"
#include "engine/settings.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace rdm {

enum class Setting {
    Tabs, Theme, Progress, Tray, Concurrent, Connections, Limit, Speed, Revocation, Folder,
    Browse, Categories, AddCategory, EditCategory, DeleteCategory, ChangeFolder, ResetFolder,
    Proxy, Host, Port, Username, Password,
    Reveal, Clipboard, Startup, Register, Accept, Cancel, Apply, None,
};

struct SettingsForm {
    explicit SettingsForm(const AppSettings& settings)
        : saved(settings), theme(settings.theme_mode), mode(settings.proxy.mode),
          progress(settings.show_progress_windows), tray(settings.close_to_tray),
          limited(settings.global_speed_limit_bps != 0), revocation(settings.check_revocation),
          clipboard(settings.clipboard_monitor), startup(settings.start_with_windows),
          concurrent(std::to_string(settings.max_concurrent_downloads), ""),
          connections(std::to_string(settings.default_connections_per_download), ""),
          speed(limited ? std::to_string(settings.global_speed_limit_bps / 1024) : "", "KiB/s"),
          folder(WideToUtf8(settings.default_save_dir.native()).value_or(""), ""),
          host(settings.proxy.host, ""), port(settings.proxy.port ? std::to_string(settings.proxy.port) : "", ""),
          username(settings.proxy.username, ""), password(settings.proxy.password, ""),
          categories(settings.categories) {
        for (auto& category : categories) {
            const auto standard = saved.default_save_dir / Utf8ToWide(category.name).value_or(L"");
            if (category.save_dir == standard) {
                category.save_dir.clear();
            }
        }
    }

    AppSettings saved;
    ThemeMode theme;
    ProxyMode mode;
    bool progress, tray, limited, revocation, clipboard, startup;
    TextInputState concurrent, connections, speed, folder, host, port, username, password;
    // An empty editable path inherits the default folder; Build materializes the destination.
    std::vector<CategoryRule> categories;

    [[nodiscard]] bool Manual() const noexcept {
        return mode == ProxyMode::Http || mode == ProxyMode::Socks5;
    }

    [[nodiscard]] std::filesystem::path Destination(std::size_t index) const {
        const auto& category = categories.at(index);
        if (!category.save_dir.empty()) {
            return category.save_dir;
        }
        return std::filesystem::path(Utf8ToWide(folder.text).value_or(L"")) /
               Utf8ToWide(category.name).value_or(L"");
    }

    void ResetFolder(std::size_t index) { categories.at(index).save_dir.clear(); }

    [[nodiscard]] static std::vector<std::string> ParseExtensionsList(std::string_view raw) {
        constexpr std::string_view separators{",; \t\r\n\v\f"};
        std::vector<std::string> result;
        for (auto first = raw.find_first_not_of(separators); first != std::string_view::npos;
             first = raw.find_first_not_of(separators)) {
            raw.remove_prefix(first);
            const auto end = raw.find_first_of(separators);
            const auto token = raw.substr(0, end);
            const auto start = token.find_first_not_of('.');
            if (start != std::string_view::npos) {
                std::string ext(token.substr(start));
                std::ranges::transform(ext, ext.begin(), [](char ch) {
                    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
                });
                if (!std::ranges::contains(result, ext)) {
                    result.push_back(std::move(ext));
                }
            }
            if (end == std::string_view::npos) {
                break;
            }
            raw.remove_prefix(end);
        }
        return result;
    }

    [[nodiscard]] static std::string FormatExtensionsList(const std::vector<std::string>& exts) {
        std::string result;
        for (const auto& ext : exts) {
            if (!result.empty()) {
                result += ", ";
            }
            result += ext;
        }
        return result;
    }

    [[nodiscard]] static bool IsProtectedCategory(std::string_view name) {
        return CategoryNamesEqual(name, "General");
    }

    [[nodiscard]] bool CanRenameCategory(std::size_t index) const {
        return index < categories.size() && !IsBuiltInCategory(categories.at(index).name);
    }

    [[nodiscard]] std::string_view ValidateCategory(
        std::optional<std::size_t> index, std::string_view name,
        const std::vector<std::string>& extensions, const std::filesystem::path& custom_dir) const {
        const auto* existing = index ? &categories.at(*index) : nullptr;
        if (existing == nullptr || (CanRenameCategory(*index) && name != existing->name)) {
            if (const auto error = ValidateCategoryName(TrimCategoryName(name), existing); !error.empty()) {
                return error;
            }
        }
        if ((existing == nullptr || extensions != existing->extensions) &&
            std::ranges::any_of(extensions, [](std::string_view ext) {
                return ext.find_first_of("/\\*?:<>|\".,; \t\r\n\v\f") != std::string_view::npos ||
                       std::ranges::any_of(ext, [](unsigned char ch) { return ch < 0x20U; });
            })) {
            return "Use single file extensions without wildcards or path characters.";
        }
        if ((existing == nullptr || custom_dir != existing->save_dir) &&
            !ValidCategoryFolder(custom_dir)) {
            return "Enter an absolute drive or network folder, or leave it blank.";
        }
        return {};
    }

    bool AddCategory(std::string name, std::vector<std::string> extensions,
                     std::filesystem::path custom_dir) {
        if (!ValidateCategory(std::nullopt, name, extensions, custom_dir).empty()) {
            return false;
        }
        categories.push_back({std::string(TrimCategoryName(name)), std::move(custom_dir),
                              std::move(extensions)});
        return true;
    }

    bool UpdateCategory(std::size_t index, std::string name, std::vector<std::string> extensions,
                        std::filesystem::path custom_dir) {
        if (index >= categories.size() || !ValidateCategory(index, name, extensions, custom_dir).empty()) {
            return false;
        }
        auto& category = categories.at(index);
        if (CanRenameCategory(index) && name != category.name) {
            category.name = TrimCategoryName(name);
        }
        category.save_dir = std::move(custom_dir);
        category.extensions = std::move(extensions);
        return true;
    }

    bool DeleteCategory(std::size_t index) {
        if (!CanRenameCategory(index)) {
            return false;
        }
        categories.erase(categories.begin() + static_cast<std::ptrdiff_t>(index));
        return true;
    }

    void Step(Setting field, int delta) {
        auto& input = field == Setting::Concurrent ? concurrent : connections;
        const int maximum = field == Setting::Concurrent ? 16 : 32;
        const auto number = std::min(Number(input), static_cast<std::uint64_t>(maximum + 1));
        input.SetText(std::to_string(std::clamp(static_cast<int>(number) + delta, 1, maximum)));
        input.SelectAll();
    }

    [[nodiscard]] Setting Invalid() const {
        using enum Setting;
        if (Number(concurrent) == 0 || Number(concurrent) > 16) {
            return Concurrent;
        }
        if (Number(connections) == 0 || Number(connections) > 32) {
            return Connections;
        }
        if (limited && !UnchangedSpeed() && (Number(speed) == 0 || Number(speed) >
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) / 1024)) {
            return Speed;
        }
        if (folder.text.find_first_not_of(" \t") == std::string::npos || !Utf8ToWide(folder.text)) {
            return Folder;
        }
        if (Manual() && host.text.find_first_not_of(" \t") == std::string::npos) {
            return Host;
        }
        if (Manual() && (Number(port) == 0 || Number(port) > 65535)) {
            return Port;
        }
        return None;
    }

    [[nodiscard]] bool Changed() const {
        if (theme != saved.theme_mode || mode != saved.proxy.mode || progress != saved.show_progress_windows ||
            tray != saved.close_to_tray || revocation != saved.check_revocation ||
            clipboard != saved.clipboard_monitor || startup != saved.start_with_windows || !UnchangedSpeed() ||
            concurrent.text != std::to_string(saved.max_concurrent_downloads) ||
            connections.text != std::to_string(saved.default_connections_per_download) ||
            folder.text != WideToUtf8(saved.default_save_dir.native()).value_or("")) {
            return true;
        }
        if (Manual() && (host.text != saved.proxy.host || port.text != std::to_string(saved.proxy.port) ||
                         username.text != saved.proxy.username || password.text != saved.proxy.password)) {
            return true;
        }
        if (categories.size() != saved.categories.size()) {
            return true;
        }
        for (std::size_t i = 0; i < categories.size(); ++i) {
            const auto& previous = saved.categories.at(i);
            const auto& current = categories.at(i);
            if (current.name != previous.name || current.extensions != previous.extensions ||
                Destination(i) != previous.save_dir) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::optional<AppSettings> Build(AppSettings next) const {
        if (Invalid() != Setting::None) {
            return std::nullopt;
        }
        next.theme_mode = theme;
        next.show_progress_windows = progress;
        next.close_to_tray = tray;
        next.max_concurrent_downloads = static_cast<std::uint32_t>(Number(concurrent));
        next.default_connections_per_download = static_cast<std::uint32_t>(Number(connections));
        if (!UnchangedSpeed()) {
            next.global_speed_limit_bps = limited ? Number(speed) * 1024 : 0;
        }
        next.check_revocation = revocation;
        next.default_save_dir = Utf8ToWide(folder.text).value();
        next.categories = categories;
        for (std::size_t i = 0; i < next.categories.size(); ++i) {
            next.categories.at(i).save_dir = Destination(i);
        }
        next.proxy.mode = mode;
        if (Manual()) {
            next.proxy.host = host.text;
            next.proxy.port = static_cast<std::uint16_t>(Number(port));
            next.proxy.username = username.text;
            next.proxy.password = password.text;
        }
        if (clipboard != saved.clipboard_monitor) {
            next.clipboard_monitor = clipboard;
        }
        next.start_with_windows = startup;
        return next;
    }

private:
    [[nodiscard]] static std::string_view TrimCategoryName(std::string_view name) {
        constexpr std::string_view spaces{" \t\r\n\v\f"};
        const auto begin = name.find_first_not_of(spaces);
        return begin == std::string_view::npos
                   ? std::string_view{}
                   : name.substr(begin, name.find_last_not_of(spaces) - begin + 1);
    }

    [[nodiscard]] static bool IsBuiltInCategory(std::string_view name) {
        static const auto defaults = AppSettings::Defaults({});
        return IsProtectedCategory(name) ||
               std::ranges::any_of(defaults.categories, [&](const CategoryRule& rule) {
                   return CategoryNamesEqual(rule.name, name);
               });
    }

    [[nodiscard]] std::string_view ValidateCategoryName(std::string_view name,
                                                        const CategoryRule* existing) const {
        if (name.empty()) {
            return "Enter a category name.";
        }
        if (!Utf8ToWide(name) || SanitizeFilename(name) != name) {
            return "Use a valid Windows folder name for the category.";
        }
        if (IsBuiltInCategory(name) || std::ranges::any_of(categories, [&](const CategoryRule& category) {
                return &category != existing && CategoryNamesEqual(category.name, name);
            })) {
            return "That category name is already in use or reserved.";
        }
        return {};
    }

    [[nodiscard]] static bool ValidCategoryFolder(const std::filesystem::path& folder) {
        if (folder.empty()) {
            return true;
        }
        const auto path = folder.generic_wstring();
        std::wstring_view tail(path);
        if (tail.starts_with(L"//")) {
            tail.remove_prefix(2);
            const auto share = tail.find(L'/');
            if (share == 0 || share == std::wstring_view::npos || share + 1 == tail.size() ||
                tail.at(share + 1) == L'/') {
                return false;
            }
        } else {
            if (tail.size() < 3 || tail.at(1) != L':' || tail.at(2) != L'/' ||
                !((tail.front() >= L'A' && tail.front() <= L'Z') ||
                  (tail.front() >= L'a' && tail.front() <= L'z'))) {
                return false;
            }
            tail.remove_prefix(3);
        }
        return tail.find_first_of(L"<>\"|?*:") == std::wstring_view::npos &&
               std::ranges::none_of(tail, [](wchar_t ch) { return ch < L' '; });
    }

    [[nodiscard]] bool UnchangedSpeed() const {
        return limited == (saved.global_speed_limit_bps != 0) &&
               (!limited || speed.text == std::to_string(saved.global_speed_limit_bps / 1024));
    }

    [[nodiscard]] static std::uint64_t Number(const TextInputState& input) noexcept {
        std::uint64_t value{};
        const auto* end = input.text.data() + input.text.size();
        const auto [ptr, ec] = std::from_chars(input.text.data(), end, value);
        return ec == std::errc{} && ptr == end ? value : 0;
    }
};

} // namespace rdm
