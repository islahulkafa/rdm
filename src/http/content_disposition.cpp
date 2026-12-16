#include "http/content_disposition.hpp"

#include <cctype>

#include "http/url.hpp"

namespace rdm {

namespace {

std::string_view TrimOws(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string StripDirectories(std::string_view name) {
    const std::size_t pos = name.find_last_of("/\\");
    if (pos != std::string_view::npos) {
        name = name.substr(pos + 1);
    }
    return std::string(name);
}

std::string DecodeRfc5987(std::string_view ext_val) {
    const std::size_t q1 = ext_val.find('\'');
    if (q1 == std::string_view::npos) {
        return PercentDecode(ext_val);
    }
    const std::size_t q2 = ext_val.find('\'', q1 + 1);
    if (q2 == std::string_view::npos) {
        return PercentDecode(ext_val.substr(q1 + 1));
    }
    return PercentDecode(ext_val.substr(q2 + 1));
}

} // namespace

std::optional<std::string> ParseContentDisposition(std::string_view header_value) {
    std::optional<std::string> plain_name;
    std::optional<std::string> ext_name;

    std::size_t pos = 0;
    while (pos < header_value.size()) {
        // Parse semicolon-separated segments respecting quotes.
        bool in_quotes = false;
        std::size_t end = pos;
        while (end < header_value.size()) {
            const char c = header_value[end];
            if (c == '"' && (end == pos || header_value[end - 1] != '\\')) {
                in_quotes = !in_quotes;
            } else if (c == ';' && !in_quotes) {
                break;
            }
            ++end;
        }

        const std::string_view part = TrimOws(header_value.substr(pos, end - pos));
        pos = end < header_value.size() ? end + 1 : end;

        const std::size_t eq = part.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        const std::string_view key = TrimOws(part.substr(0, eq));
        std::string_view val = TrimOws(part.substr(eq + 1));

        if (EqualsIgnoreCase(key, "filename*")) {
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            std::string cleaned = StripDirectories(DecodeRfc5987(val));
            if (!cleaned.empty()) {
                ext_name = std::move(cleaned);
            }
        } else if (EqualsIgnoreCase(key, "filename")) {
            std::string unquoted;
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
                for (std::size_t i = 0; i < val.size(); ++i) {
                    if (val[i] == '\\' && i + 1 < val.size()) {
                        unquoted.push_back(val[++i]);
                    } else {
                        unquoted.push_back(val[i]);
                    }
                }
            } else {
                unquoted = std::string(val);
            }
            std::string cleaned = StripDirectories(unquoted);
            if (!cleaned.empty()) {
                plain_name = std::move(cleaned);
            }
        }
    }

    if (ext_name.has_value()) {
        return ext_name;
    }
    return plain_name;
}

} // namespace rdm
