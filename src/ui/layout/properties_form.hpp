#pragma once

#include "engine/engine.hpp"
#include "http/url.hpp"
#include "ui/layout/widget_state.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rdm {

enum class PropField : std::uint8_t {
    None = 0,
    Url,
    Referer,
    Cookies,
    Checksum,
    Category,
    Priority,
    Speed,
    Connections,
    ConnDown,
    ConnUp,
    VerifyChecksum,
    SaveResume,
    Save,
    Cancel,
};

struct PropertiesForm {
    DownloadRecord saved;
    std::vector<std::string> categories;
    TextInputState url;
    TextInputState referer;
    TextInputState cookies;
    TextInputState checksum;
    TextInputState speed;
    TextInputState connections;
    std::size_t category_index{0};
    std::size_t priority_index{1};
    std::size_t saved_category_index{0};
    std::size_t saved_priority_index{1};

    PropertiesForm(const DownloadRecord& rec, const AppSettings& settings) : saved(rec) {
        for (const auto& rule : settings.categories) {
            if (!rule.name.empty()) {
                categories.push_back(rule.name);
            }
        }
        if (categories.empty()) {
            categories.emplace_back("General");
        }
        if (!rec.category.empty() && !std::ranges::contains(categories, rec.category)) {
            categories.push_back(rec.category);
        }
        for (std::size_t i = 0; i < categories.size(); ++i) {
            if (categories.at(i) == rec.category) {
                category_index = i;
                break;
            }
        }
        saved_category_index = category_index;
        priority_index = static_cast<std::size_t>(rec.priority);
        if (priority_index > 2U) {
            priority_index = 1U;
        }
        saved_priority_index = priority_index;

        url = TextInputState(rec.url, "https://example.com/file.zip");
        referer = TextInputState(rec.referer, "Optional HTTP Referer");
        cookies = TextInputState(rec.cookies, "Optional Cookie header");
        checksum = TextInputState(rec.checksum, "Optional sha256:<hex>, sha1:<hex>, md5:<hex>");
        const std::uint64_t kib = rec.speed_limit_bps / 1024ULL;
        speed = TextInputState(std::to_string(kib), "0 = unlimited");
        const std::uint32_t conns = std::clamp(rec.max_connections, 1U, 32U);
        connections = TextInputState(std::to_string(conns), "1-32");
        for (auto* inp : {&url, &referer, &cookies, &checksum, &speed, &connections}) {
            inp->cursor = 0;
            inp->anchor = 0;
            inp->Blur();
        }
    }

    [[nodiscard]] bool Completed() const noexcept {
        return saved.state == TaskState::Completed;
    }

    [[nodiscard]] bool CanResume() const noexcept {
        return saved.state == TaskState::Paused || saved.state == TaskState::Failed ||
               saved.state == TaskState::Queued;
    }

    [[nodiscard]] static std::optional<std::uint64_t> ParseU64(std::string_view sv) noexcept {
        if (sv.empty()) {
            return std::nullopt;
        }
        std::uint64_t value = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), value);
        if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
            return std::nullopt;
        }
        return value;
    }

    void StepConnections(int delta) {
        if (Completed()) {
            return;
        }
        const int cur = static_cast<int>(ParseU64(connections.text).value_or(saved.max_connections));
        const int next = std::clamp(cur + delta, 1, 32);
        connections.SetText(std::to_string(next));
    }

    [[nodiscard]] PropField Invalid() const {
        if (Completed()) {
            return PropField::None;
        }
        const auto parsed = Url::Parse(url.text);
        if (!parsed.has_value() || (parsed->scheme != "http" && parsed->scheme != "https")) {
            return PropField::Url;
        }
        const auto kib = ParseU64(speed.text);
        constexpr std::uint64_t kMaxKib =
            static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()) / 1024ULL;
        if (!kib.has_value() || *kib > kMaxKib) {
            return PropField::Speed;
        }
        const auto conns = ParseU64(connections.text);
        if (!conns.has_value() || *conns < 1ULL || *conns > 32ULL) {
            return PropField::Connections;
        }
        return PropField::None;
    }

    [[nodiscard]] bool Changed() const noexcept {
        if (category_index != saved_category_index) {
            return true;
        }
        if (Completed()) {
            return false;
        }
        const std::uint64_t saved_kib = saved.speed_limit_bps / 1024ULL;
        return url.text != saved.url || referer.text != saved.referer ||
               cookies.text != saved.cookies || checksum.text != saved.checksum ||
               priority_index != saved_priority_index || speed.text != std::to_string(saved_kib) ||
               connections.text != std::to_string(std::clamp(saved.max_connections, 1U, 32U));
    }

    [[nodiscard]] std::optional<DownloadPropertiesPatch> BuildPatch() const {
        if (Invalid() != PropField::None) {
            return std::nullopt;
        }
        DownloadPropertiesPatch patch;
        patch.category = categories.at(std::min(category_index, categories.size() - 1U));
        if (Completed()) {
            patch.url = saved.url;
            patch.referer = saved.referer;
            patch.cookies = saved.cookies;
            patch.checksum = saved.checksum;
            patch.priority = saved.priority;
            patch.speed_limit_bps = saved.speed_limit_bps;
            patch.max_connections = saved.max_connections;
            return patch;
        }
        patch.url = url.text;
        patch.referer = referer.text;
        patch.cookies = cookies.text;
        patch.checksum = checksum.text;
        patch.priority = static_cast<DownloadPriority>(std::min<std::size_t>(priority_index, 2U));
        const std::uint64_t kib = ParseU64(speed.text).value_or(0ULL);
        patch.speed_limit_bps =
            (kib == saved.speed_limit_bps / 1024ULL) ? saved.speed_limit_bps : (kib * 1024ULL);
        patch.max_connections = static_cast<std::uint32_t>(ParseU64(connections.text).value_or(8ULL));
        return patch;
    }
};

} // namespace rdm
