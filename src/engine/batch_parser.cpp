#include "engine/batch_parser.hpp"

#include "http/url.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <optional>
#include <ranges>
#include <set>

namespace rdm {
namespace {

[[nodiscard]] std::string_view Trim(std::string_view sv) noexcept {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

[[nodiscard]] bool StartsWithCaseInsensitive(std::string_view sv,
                                             std::string_view prefix) noexcept {
    if (sv.size() < prefix.size()) {
        return false;
    }
    return std::ranges::equal(sv.substr(0, prefix.size()), prefix, [](char a, char b) noexcept {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    });
}

[[nodiscard]] bool IsHttpUrlValid(std::string_view url) {
    const auto parsed = Url::Parse(url);
    return parsed.has_value() && (parsed->scheme == "http" || parsed->scheme == "https");
}

struct RangeToken {
    std::size_t open_pos{0};
    std::size_t close_pos{0};
    bool is_alpha{false};
    int start_num{0};
    int end_num{0};
    int width{0};
    char start_ch{'a'};
    char end_ch{'a'};
};

[[nodiscard]] std::optional<RangeToken> ParseRangeSpan(std::string_view inner, std::size_t open,
                                                       std::size_t close) noexcept {
    const std::size_t dash = inner.find('-');
    if (dash == std::string_view::npos || dash == 0U || dash + 1U >= inner.size()) {
        return std::nullopt;
    }
    const std::string_view lhs = inner.substr(0, dash);
    const std::string_view rhs = inner.substr(dash + 1U);
    if (lhs.size() == 1U && rhs.size() == 1U &&
        std::isalpha(static_cast<unsigned char>(lhs.front())) != 0 &&
        std::isalpha(static_cast<unsigned char>(rhs.front())) != 0) {
        const bool lhs_upper = std::isupper(static_cast<unsigned char>(lhs.front())) != 0;
        const bool rhs_upper = std::isupper(static_cast<unsigned char>(rhs.front())) != 0;
        if (lhs_upper == rhs_upper && lhs.front() <= rhs.front()) {
            RangeToken tok;
            tok.open_pos = open;
            tok.close_pos = close;
            tok.is_alpha = true;
            tok.start_ch = lhs.front();
            tok.end_ch = rhs.front();
            return tok;
        }
    }
    auto all_digits = [](std::string_view s) noexcept {
        return !s.empty() && std::ranges::all_of(s, [](char ch) noexcept {
                   return std::isdigit(static_cast<unsigned char>(ch)) != 0;
               });
    };
    if (!all_digits(lhs) || !all_digits(rhs)) {
        return std::nullopt;
    }
    int a = 0;
    int b = 0;
    const auto [pa, eca] = std::from_chars(lhs.data(), lhs.data() + lhs.size(), a);
    const auto [pb, ecb] = std::from_chars(rhs.data(), rhs.data() + rhs.size(), b);
    if (eca != std::errc{} || ecb != std::errc{} || pa != lhs.data() + lhs.size() ||
        pb != rhs.data() + rhs.size() || a > b) {
        return std::nullopt;
    }
    RangeToken tok;
    tok.open_pos = open;
    tok.close_pos = close;
    tok.start_num = a;
    tok.end_num = b;
    tok.width = (lhs.size() > 1U && lhs.front() == '0') ? static_cast<int>(lhs.size()) : 0;
    return tok;
}

[[nodiscard]] std::optional<RangeToken> FindFirstRangeToken(std::string_view pattern) noexcept {
    std::size_t pos = 0;
    while (pos < pattern.size()) {
        const std::size_t open = pattern.find('[', pos);
        if (open == std::string_view::npos) {
            return std::nullopt;
        }
        const std::size_t close = pattern.find(']', open + 1U);
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        if (const auto tok = ParseRangeSpan(pattern.substr(open + 1U, close - open - 1U), open, close)) {
            return tok;
        }
        pos = open + 1U;
    }
    return std::nullopt;
}

void ExpandRecursive(std::string_view pattern, std::size_t max_items,
                     std::vector<std::string>& out) {
    if (out.size() >= max_items) {
        return;
    }
    const auto tok = FindFirstRangeToken(pattern);
    if (!tok.has_value()) {
        std::string candidate(pattern);
        if (IsHttpUrlValid(candidate)) {
            out.push_back(std::move(candidate));
        }
        return;
    }
    const std::string_view prefix = pattern.substr(0, tok->open_pos);
    const std::string_view suffix = pattern.substr(tok->close_pos + 1U);
    if (tok->is_alpha) {
        for (char ch = tok->start_ch; ch <= tok->end_ch && out.size() < max_items; ++ch) {
            std::string next;
            next.reserve(prefix.size() + 1U + suffix.size());
            next.append(prefix);
            next.push_back(ch);
            next.append(suffix);
            ExpandRecursive(next, max_items, out);
            if (ch == tok->end_ch) {
                break;
            }
        }
        return;
    }
    for (int v = tok->start_num; v <= tok->end_num && out.size() < max_items; ++v) {
        std::string val = tok->width > 0 ? std::format("{:0{}}", v, tok->width) : std::to_string(v);
        std::string next;
        next.reserve(prefix.size() + val.size() + suffix.size());
        next.append(prefix);
        next.append(val);
        next.append(suffix);
        ExpandRecursive(next, max_items, out);
    }
}

void AppendUniqueEntry(BatchEntry entry, std::size_t max_items, std::set<std::string>& seen,
                       BatchParseResult& res) {
    if (res.entries.size() >= max_items) {
        res.truncated = true;
        return;
    }
    if (seen.insert(entry.url).second) {
        res.entries.push_back(std::move(entry));
    }
}

void ProcessEf2Line(std::string_view line, BatchEntry& current, bool& in_ef2,
                    std::size_t max_items, std::set<std::string>& seen, BatchParseResult& res) {
    if (line == ">") {
        in_ef2 = false;
        if (!current.url.empty() && IsHttpUrlValid(current.url)) {
            AppendUniqueEntry(std::move(current), max_items, seen, res);
        } else {
            ++res.invalid_lines;
        }
        current = BatchEntry{};
        return;
    }
    if (StartsWithCaseInsensitive(line, "referer:")) {
        current.referer = std::string(Trim(line.substr(8U)));
    } else if (StartsWithCaseInsensitive(line, "cookie:")) {
        current.cookies = std::string(Trim(line.substr(7U)));
    } else if (StartsWithCaseInsensitive(line, "filename:")) {
        current.filename = std::string(Trim(line.substr(9U)));
    } else if (current.url.empty() &&
               (StartsWithCaseInsensitive(line, "http://") ||
                StartsWithCaseInsensitive(line, "https://"))) {
        current.url = std::string(line);
    }
}

} // namespace

std::vector<std::string> ExpandWildcardUrl(std::string_view pattern, std::size_t max_items) {
    std::vector<std::string> out;
    if (max_items == 0U) {
        return out;
    }
    const std::string_view trimmed = Trim(pattern);
    if (trimmed.empty()) {
        return out;
    }
    ExpandRecursive(trimmed, max_items, out);
    return out;
}

BatchParseResult ParseBatchText(std::string_view text, std::size_t max_items) {
    BatchParseResult res;
    if (max_items == 0U) {
        return res;
    }
    std::set<std::string> seen;
    bool in_ef2 = false;
    BatchEntry current;

    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        line = Trim(line);
        pos = end + 1U;

        if (line.empty()) {
            continue;
        }
        if (!in_ef2 && line == "<") {
            in_ef2 = true;
            current = BatchEntry{};
            continue;
        }
        if (in_ef2) {
            ProcessEf2Line(line, current, in_ef2, max_items, seen, res);
            continue;
        }
        if (line.front() == '#') {
            continue;
        }
        const std::size_t remaining =
            (res.entries.size() < max_items) ? (max_items - res.entries.size()) : 0U;
        if (remaining == 0U) {
            res.truncated = true;
            break;
        }
        const auto expanded = ExpandWildcardUrl(line, remaining + 1U);
        if (expanded.empty()) {
            ++res.invalid_lines;
            continue;
        }
        for (const auto& u : expanded) {
            BatchEntry entry;
            entry.url = u;
            AppendUniqueEntry(std::move(entry), max_items, seen, res);
        }
    }
    return res;
}

std::string ExportUrlsTxt(std::span<const DownloadRecord> records) {
    std::string out;
    for (const auto& r : records) {
        if (!r.url.empty()) {
            out += r.url;
            out += "\r\n";
        }
    }
    return out;
}

std::string ExportUrlsEf2(std::span<const DownloadRecord> records) {
    std::string out;
    for (const auto& r : records) {
        if (r.url.empty()) {
            continue;
        }
        out += "<\r\n";
        out += r.url;
        out += "\r\n";
        if (!r.referer.empty()) {
            out += "referer: ";
            out += r.referer;
            out += "\r\n";
        }
        if (!r.cookies.empty()) {
            out += "cookie: ";
            out += r.cookies;
            out += "\r\n";
        }
        if (!r.filename.empty()) {
            out += "filename: ";
            out += r.filename;
            out += "\r\n";
        }
        out += ">\r\n";
    }
    return out;
}

} // namespace rdm
