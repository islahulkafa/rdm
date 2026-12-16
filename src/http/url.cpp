#include "http/url.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winnls.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <vector>

#include "base/utf.hpp"

namespace rdm {

namespace {

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool IsAllAscii(std::string_view s) noexcept {
    for (const unsigned char c : s) {
        if (c >= 0x80U) {
            return false;
        }
    }
    return true;
}

Result<std::string> HostToAsciiPunycode(std::string_view host, bool is_ipv6) {
    if (is_ipv6 || IsAllAscii(host)) {
        return ToLowerAscii(host);
    }
    auto wide = Utf8ToWide(host);
    if (!wide.has_value()) {
        return std::unexpected(wide.error());
    }
    const int needed = IdnToAscii(0, wide->data(), static_cast<int>(wide->size()), nullptr, 0);
    if (needed <= 0) {
        return MakeError(ErrorCode::ParseError, "IDN host conversion failed",
                         static_cast<int>(GetLastError()));
    }
    std::wstring out_w(static_cast<std::size_t>(needed), L'\0');
    const int written = IdnToAscii(0, wide->data(), static_cast<int>(wide->size()), out_w.data(),
                                   needed);
    if (written != needed) {
        return MakeError(ErrorCode::ParseError, "IDN host conversion failed",
                         static_cast<int>(GetLastError()));
    }
    auto utf8 = WideToUtf8(out_w);
    if (!utf8.has_value()) {
        return std::unexpected(utf8.error());
    }
    return ToLowerAscii(*utf8);
}

int HexVal(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

std::string NormalizeDotSegments(std::string_view path) {
    std::vector<std::string_view> stack;
    std::size_t pos = 0;
    const bool trailing_slash = !path.empty() && path.back() == '/';
    while (pos < path.size()) {
        if (path[pos] == '/') {
            ++pos;
            continue;
        }
        const std::size_t next = path.find('/', pos);
        const std::string_view seg =
            (next == std::string_view::npos) ? path.substr(pos) : path.substr(pos, next - pos);
        pos = (next == std::string_view::npos) ? path.size() : next + 1;
        if (seg == ".") {
            continue;
        }
        if (seg == "..") {
            if (!stack.empty()) {
                stack.pop_back();
            }
            continue;
        }
        stack.push_back(seg);
    }
    if (stack.empty()) {
        return "/";
    }
    std::string out;
    for (const auto seg : stack) {
        out.push_back('/');
        out.append(seg);
    }
    if (trailing_slash) {
        out.push_back('/');
    }
    return out;
}

} // namespace

std::string PercentDecode(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            const int hi = HexVal(input[i + 1]);
            const int lo = HexVal(input[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

Result<Url> Url::Parse(std::string_view raw) {
    while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t')) {
        raw.remove_prefix(1);
    }
    while (!raw.empty() && (raw.back() == ' ' || raw.back() == '\t')) {
        raw.remove_suffix(1);
    }
    for (const unsigned char uc : raw) {
        if (uc < 0x20U || uc == 0x7FU) {
            return MakeError(ErrorCode::ParseError, "URL contains control characters");
        }
    }

    const std::size_t scheme_sep = raw.find("://");
    if (scheme_sep == std::string_view::npos || scheme_sep == 0) {
        return MakeError(ErrorCode::ParseError, "Missing URL scheme");
    }

    Url out;
    out.scheme = ToLowerAscii(raw.substr(0, scheme_sep));
    if (out.scheme != "http" && out.scheme != "https") {
        return MakeError(ErrorCode::InvalidArgument, "Unsupported URL scheme: " + out.scheme);
    }

    std::string_view rest = raw.substr(scheme_sep + 3);
    const std::size_t frag_pos = rest.find('#');
    if (frag_pos != std::string_view::npos) {
        out.fragment = std::string(rest.substr(frag_pos + 1));
        rest = rest.substr(0, frag_pos);
    }

    const std::size_t path_pos = rest.find_first_of("/?");
    const std::string_view authority =
        (path_pos == std::string_view::npos) ? rest : rest.substr(0, path_pos);
    const std::string_view path_and_query =
        (path_pos == std::string_view::npos) ? std::string_view{} : rest.substr(path_pos);

    if (authority.empty()) {
        return MakeError(ErrorCode::ParseError, "Empty URL authority");
    }

    std::string_view hostport = authority;
    const std::size_t at_pos = authority.rfind('@');
    if (at_pos != std::string_view::npos) {
        const std::string_view userinfo = authority.substr(0, at_pos);
        hostport = authority.substr(at_pos + 1);
        const std::size_t colon = userinfo.find(':');
        if (colon == std::string_view::npos) {
            out.username = PercentDecode(userinfo);
        } else {
            out.username = PercentDecode(userinfo.substr(0, colon));
            out.password = PercentDecode(userinfo.substr(colon + 1));
        }
    }

    if (hostport.empty()) {
        return MakeError(ErrorCode::ParseError, "Empty URL host");
    }

    std::string_view host_sv;
    std::string_view port_sv;
    if (hostport.front() == '[') {
        const std::size_t close_bracket = hostport.find(']');
        if (close_bracket == std::string_view::npos) {
            return MakeError(ErrorCode::ParseError, "Unterminated IPv6 literal");
        }
        out.is_ipv6_literal = true;
        host_sv = hostport.substr(1, close_bracket - 1);
        const std::string_view after = hostport.substr(close_bracket + 1);
        if (!after.empty()) {
            if (after.front() != ':') {
                return MakeError(ErrorCode::ParseError, "Invalid characters after IPv6 literal");
            }
            port_sv = after.substr(1);
        }
    } else {
        const std::size_t colon = hostport.rfind(':');
        if (colon != std::string_view::npos) {
            host_sv = hostport.substr(0, colon);
            port_sv = hostport.substr(colon + 1);
        } else {
            host_sv = hostport;
        }
    }

    if (host_sv.empty()) {
        return MakeError(ErrorCode::ParseError, "Empty URL host");
    }
    out.host = ToLowerAscii(host_sv);
    auto ascii = HostToAsciiPunycode(host_sv, out.is_ipv6_literal);
    if (!ascii.has_value()) {
        return std::unexpected(ascii.error());
    }
    out.ascii_host = std::move(*ascii);

    if (!port_sv.empty()) {
        std::uint32_t parsed_port = 0;
        const auto [ptr, ec] =
            std::from_chars(port_sv.data(), port_sv.data() + port_sv.size(), parsed_port);
        if (ec != std::errc{} || ptr != port_sv.data() + port_sv.size() || parsed_port == 0 ||
            parsed_port > 65535) {
            return MakeError(ErrorCode::OutOfRange, "Invalid URL port");
        }
        out.port = static_cast<std::uint16_t>(parsed_port);
        out.has_explicit_port = true;
    } else {
        out.port = out.EffectivePort();
    }

    if (!path_and_query.empty()) {
        const std::size_t q_pos = path_and_query.find('?');
        if (q_pos == std::string_view::npos) {
            out.path = std::string(path_and_query);
        } else {
            out.path = q_pos == 0 ? "/" : std::string(path_and_query.substr(0, q_pos));
            out.query = std::string(path_and_query.substr(q_pos + 1));
        }
    }
    if (out.path.empty()) {
        out.path = "/";
    }

    return out;
}

std::string Url::HostHeader() const {
    const std::string formatted_host =
        is_ipv6_literal ? std::format("[{}]", ascii_host) : ascii_host;
    const std::uint16_t default_port = IsHttps() ? 443 : 80;
    if (EffectivePort() == default_port && !has_explicit_port) {
        return formatted_host;
    }
    if (EffectivePort() == default_port) {
        return formatted_host;
    }
    return std::format("{}:{}", formatted_host, EffectivePort());
}

std::string Url::RequestTarget() const {
    if (query.empty()) {
        return path;
    }
    return std::format("{}?{}", path, query);
}

std::string Url::Origin() const {
    return std::format("{}://{}", scheme, HostHeader());
}

std::string Url::Canonical() const {
    return Origin() + RequestTarget();
}

std::string Url::SuggestedFilename() const {
    const std::size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash + 1 >= path.size()) {
        return "download";
    }
    const std::string decoded = PercentDecode(std::string_view(path).substr(slash + 1));
    return decoded.empty() ? "download" : decoded;
}

bool Url::SameOrigin(const Url& other) const noexcept {
    return scheme == other.scheme && ascii_host == other.ascii_host &&
           EffectivePort() == other.EffectivePort();
}

Result<Url> Url::Resolve(std::string_view reference) const {
    if (reference.find("://") != std::string_view::npos) {
        return Parse(reference);
    }
    if (reference.rfind("//", 0) == 0) {
        return Parse(std::format("{}:{}", scheme, reference));
    }

    std::string_view ref = reference;
    std::string new_frag;
    const std::size_t hash = ref.find('#');
    if (hash != std::string_view::npos) {
        new_frag = std::string(ref.substr(hash + 1));
        ref = ref.substr(0, hash);
    }

    Url next = *this;
    next.fragment = std::move(new_frag);

    if (ref.empty()) {
        return next;
    }
    if (ref.front() == '?') {
        next.query = std::string(ref.substr(1));
        return next;
    }

    std::string_view ref_path = ref;
    std::string new_query;
    const std::size_t q = ref.find('?');
    if (q != std::string_view::npos) {
        ref_path = ref.substr(0, q);
        new_query = std::string(ref.substr(q + 1));
    }

    std::string combined;
    if (!ref_path.empty() && ref_path.front() == '/') {
        combined = std::string(ref_path);
    } else {
        const std::size_t last_slash = path.rfind('/');
        const std::string_view dir =
            (last_slash == std::string::npos) ? std::string_view("/") : std::string_view(path).substr(0, last_slash + 1);
        combined = std::string(dir) + std::string(ref_path);
    }
    next.path = NormalizeDotSegments(combined);
    next.query = std::move(new_query);
    return next;
}

} // namespace rdm
