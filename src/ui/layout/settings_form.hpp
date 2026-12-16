#pragma once

#include "base/utf.hpp"
#include "engine/settings.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <charconv>
#include <limits>

namespace rdm {

enum class Setting {
    Tabs, Theme, Progress, Tray, Concurrent, Connections, Limit, Speed, Revocation, Folder,
    Browse, Categories, ChangeFolder, ResetFolder, Proxy, Host, Port, Username, Password,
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
          username(settings.proxy.username, ""), password(settings.proxy.password, "") {
        for (const auto& category : saved.categories) {
            const auto standard = saved.default_save_dir / Utf8ToWide(category.name).value_or(L"");
            overrides.push_back(category.save_dir == standard ? std::filesystem::path{} : category.save_dir);
        }
    }

    AppSettings saved;
    ThemeMode theme;
    ProxyMode mode;
    bool progress, tray, limited, revocation, clipboard, startup;
    TextInputState concurrent, connections, speed, folder, host, port, username, password;
    std::vector<std::filesystem::path> overrides;

    [[nodiscard]] bool Manual() const noexcept {
        return mode == ProxyMode::Http || mode == ProxyMode::Socks5;
    }

    [[nodiscard]] std::filesystem::path Destination(std::size_t index) const {
        if (!overrides.at(index).empty()) {
            return overrides.at(index);
        }
        return std::filesystem::path(Utf8ToWide(folder.text).value_or(L"")) /
               Utf8ToWide(saved.categories.at(index).name).value_or(L"");
    }

    void ResetFolder(std::size_t index) { overrides.at(index).clear(); }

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
        for (std::size_t i = 0; i < overrides.size(); ++i) {
            if (Destination(i) != saved.categories.at(i).save_dir) {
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
        next.categories = saved.categories;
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
