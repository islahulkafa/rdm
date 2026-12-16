#include "http/response_parser.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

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

bool ContainsTokenIgnoreCase(std::string_view header_val, std::string_view token) noexcept {
    std::size_t pos = 0;
    while (pos < header_val.size()) {
        const std::size_t comma = header_val.find(',', pos);
        const std::string_view part =
            TrimOws(comma == std::string_view::npos ? header_val.substr(pos)
                                                    : header_val.substr(pos, comma - pos));
        if (EqualsIgnoreCase(part, token)) {
            return true;
        }
        if (comma == std::string_view::npos) {
            break;
        }
        pos = comma + 1;
    }
    return false;
}

Result<std::uint64_t> ParseUint64Strict(std::string_view sv) {
    if (sv.empty()) {
        return MakeError(ErrorCode::ProtocolError, "Empty integer header field");
    }
    for (const char c : sv) {
        if (c < '0' || c > '9') {
            return MakeError(ErrorCode::ProtocolError, "Invalid integer header field");
        }
    }
    std::uint64_t val = 0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return MakeError(ErrorCode::ProtocolError, "Integer header field overflow");
    }
    return val;
}

} // namespace

bool CaseInsensitiveLess::operator()(std::string_view a, std::string_view b) const noexcept {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb;
        }
    }
    return a.size() < b.size();
}

std::string_view HttpResponseHead::Header(std::string_view name) const noexcept {
    const auto it = headers.find(name);
    return it == headers.end() ? std::string_view{} : std::string_view(it->second);
}

void HttpResponseParser::Reset() {
    buffer_.clear();
    head_ = HttpResponseHead{};
    complete_ = false;
}

Result<HttpResponseParser::FeedResult> HttpResponseParser::Feed(std::span<const std::byte> data) {
    if (complete_) {
        return FeedResult{.state = State::HeadersComplete, .consumed = 0};
    }

    const std::size_t old_size = buffer_.size();
    const std::size_t to_append = std::min(data.size(), kMaxHeaderBytes - old_size + 4);
    buffer_.append(reinterpret_cast<const char*>(data.data()), to_append);

    const std::size_t search_from = old_size >= 3 ? old_size - 3 : 0;
    const std::size_t end_pos = buffer_.find("\r\n\r\n", search_from);
    if (end_pos == std::string::npos) {
        if (buffer_.size() > kMaxHeaderBytes) {
            return MakeError(ErrorCode::ProtocolError, "HTTP response headers exceed 64 KiB limit");
        }
        return FeedResult{.state = State::NeedMore, .consumed = data.size()};
    }

    if (end_pos + 4 > kMaxHeaderBytes) {
        return MakeError(ErrorCode::ProtocolError, "HTTP response headers exceed 64 KiB limit");
    }

    const std::size_t consumed = (end_pos + 4) - old_size;
    auto parsed = ParseHeaderBlock(std::string_view(buffer_.data(), end_pos));
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    complete_ = true;
    return FeedResult{.state = State::HeadersComplete, .consumed = consumed};
}

Result<void> HttpResponseParser::ParseHeaderBlock(std::string_view block) {
    const std::size_t first_crlf = block.find("\r\n");
    const std::string_view status_line =
        first_crlf == std::string_view::npos ? block : block.substr(0, first_crlf);

    if (status_line.rfind("HTTP/1.", 0) != 0 || status_line.size() < 12 ||
        (status_line[7] != '0' && status_line[7] != '1') || status_line[8] != ' ') {
        return MakeError(ErrorCode::ProtocolError, "Malformed HTTP status line");
    }
    int status = 0;
    const auto [ptr, ec] = std::from_chars(status_line.data() + 9, status_line.data() + 12, status);
    if (ec != std::errc{} || ptr != status_line.data() + 12 || status < 100 || status > 599) {
        return MakeError(ErrorCode::ProtocolError, "Invalid HTTP status code");
    }
    if (status_line.size() > 12 && status_line[12] != ' ') {
        return MakeError(ErrorCode::ProtocolError, "Malformed HTTP status code delimiter");
    }

    head_.status_code = status;
    head_.reason = status_line.size() > 13 ? std::string(status_line.substr(13)) : std::string{};
    head_.connection_close = (status_line[7] == '0');

    if (first_crlf == std::string_view::npos) {
        return {};
    }

    std::size_t pos = first_crlf + 2;
    std::size_t count = 0;
    while (pos < block.size()) {
        const std::size_t next = block.find("\r\n", pos);
        const std::string_view line =
            next == std::string_view::npos ? block.substr(pos) : block.substr(pos, next - pos);
        pos = next == std::string_view::npos ? block.size() : next + 2;

        if (++count > kMaxHeaderCount) {
            return MakeError(ErrorCode::ProtocolError, "Too many HTTP response headers");
        }
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            return MakeError(ErrorCode::ProtocolError, "Malformed HTTP header line");
        }
        const std::string_view name = line.substr(0, colon);
        if (name.find(' ') != std::string_view::npos || name.find('\t') != std::string_view::npos) {
            return MakeError(ErrorCode::ProtocolError, "Whitespace in HTTP header name");
        }
        const std::string_view val = TrimOws(line.substr(colon + 1));

        if (EqualsIgnoreCase(name, "Content-Length")) {
            auto len = ParseUint64Strict(val);
            if (!len.has_value()) {
                return std::unexpected(len.error());
            }
            if (head_.content_length.has_value() && *head_.content_length != *len) {
                return MakeError(ErrorCode::ProtocolError, "Conflicting Content-Length headers");
            }
            head_.content_length = *len;
        } else if (EqualsIgnoreCase(name, "Transfer-Encoding")) {
            if (ContainsTokenIgnoreCase(val, "chunked")) {
                head_.chunked = true;
            }
        } else if (EqualsIgnoreCase(name, "Connection")) {
            if (ContainsTokenIgnoreCase(val, "close")) {
                head_.connection_close = true;
            } else if (ContainsTokenIgnoreCase(val, "keep-alive")) {
                head_.connection_close = false;
            }
        }

        auto [it, inserted] = head_.headers.emplace(std::string(name), std::string(val));
        if (!inserted) {
            it->second.append(", ");
            it->second.append(val);
        }
    }

    if (head_.chunked && head_.content_length.has_value()) {
        return MakeError(ErrorCode::ProtocolError,
                         "Conflicting Transfer-Encoding: chunked and Content-Length");
    }

    const std::string_view cr_hdr = head_.Header("Content-Range");
    if (!cr_hdr.empty()) {
        auto cr = ParseContentRange(cr_hdr);
        if (!cr.has_value()) {
            return std::unexpected(cr.error());
        }
        head_.content_range = *cr;
    }

    return {};
}

Result<ContentRangeInfo> ParseContentRange(std::string_view value) {
    value = TrimOws(value);
    if (value.size() < 6 || !EqualsIgnoreCase(value.substr(0, 6), "bytes ")) {
        return MakeError(ErrorCode::ProtocolError, "Unsupported Content-Range unit");
    }
    value.remove_prefix(6);
    value = TrimOws(value);

    const std::size_t slash = value.find('/');
    if (slash == std::string_view::npos) {
        return MakeError(ErrorCode::ProtocolError, "Malformed Content-Range header");
    }
    const std::string_view range_part = TrimOws(value.substr(0, slash));
    const std::string_view total_part = TrimOws(value.substr(slash + 1));

    ContentRangeInfo info;
    if (total_part != "*") {
        auto total = ParseUint64Strict(total_part);
        if (!total.has_value()) {
            return std::unexpected(total.error());
        }
        info.total = *total;
    }

    if (range_part == "*") {
        info.is_unsatisfiable = true;
        return info;
    }

    const std::size_t dash = range_part.find('-');
    if (dash == std::string_view::npos) {
        return MakeError(ErrorCode::ProtocolError, "Malformed Content-Range byte span");
    }
    auto start = ParseUint64Strict(range_part.substr(0, dash));
    auto last = ParseUint64Strict(range_part.substr(dash + 1));
    if (!start.has_value() || !last.has_value() || *last < *start) {
        return MakeError(ErrorCode::ProtocolError, "Invalid Content-Range bounds");
    }
    info.begin = *start;
    info.end = *last + 1ULL;
    if (info.total.has_value() && info.end > *info.total) {
        return MakeError(ErrorCode::ProtocolError, "Content-Range exceeds total size");
    }
    return info;
}

std::optional<std::uint32_t> ParseRetryAfterSeconds(std::string_view value) noexcept {
    value = TrimOws(value);
    if (value.empty()) {
        return std::nullopt;
    }
    std::uint32_t sec = 0;
    const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), sec);
    if (ec == std::errc{} && ptr == value.data() + value.size()) {
        return sec;
    }
    return std::nullopt;
}

} // namespace rdm
