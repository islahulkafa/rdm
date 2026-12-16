#include "http/request.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace rdm {

namespace {

bool ContainsCrOrLf(std::string_view sv) noexcept {
    return sv.find('\r') != std::string_view::npos || sv.find('\n') != std::string_view::npos;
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

} // namespace

std::string HttpRequest::Serialize() const {
    const std::string target = use_proxy_absolute_uri ? url.Canonical() : url.RequestTarget();
    std::string out = std::format("{} {} HTTP/1.1\r\n", method, target);
    out += std::format("Host: {}\r\n", url.HostHeader());
    if (!user_agent.empty() && !ContainsCrOrLf(user_agent)) {
        out += std::format("User-Agent: {}\r\n", user_agent);
    }
    out += "Accept: */*\r\n";
    out += "Accept-Encoding: identity\r\n";
    if (range.has_value() && range->end > range->begin) {
        out += std::format("Range: bytes={}-{}\r\n", range->begin, range->end - 1ULL);
    } else if (range.has_value()) {
        out += std::format("Range: bytes={}-\r\n", range->begin);
    }
    if (!if_range.empty() && !ContainsCrOrLf(if_range)) {
        out += std::format("If-Range: {}\r\n", if_range);
    }
    if (!authorization.empty() && !ContainsCrOrLf(authorization)) {
        out += std::format("Authorization: {}\r\n", authorization);
    }
    if (!proxy_authorization.empty() && !ContainsCrOrLf(proxy_authorization)) {
        out += std::format("Proxy-Authorization: {}\r\n", proxy_authorization);
    }
    if (!referer.empty() && !ContainsCrOrLf(referer)) {
        out += std::format("Referer: {}\r\n", referer);
    }
    if (!cookie.empty() && !ContainsCrOrLf(cookie)) {
        out += std::format("Cookie: {}\r\n", cookie);
    }
    for (const auto& [name, val] : extra_headers) {
        if (name.empty() || ContainsCrOrLf(name) || ContainsCrOrLf(val)) {
            continue;
        }
        if (EqualsIgnoreCase(name, "Host") || EqualsIgnoreCase(name, "Range") ||
            EqualsIgnoreCase(name, "Accept-Encoding") || EqualsIgnoreCase(name, "Connection")) {
            continue;
        }
        out += std::format("{}: {}\r\n", name, val);
    }
    out += keep_alive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    out += "\r\n";
    return out;
}

} // namespace rdm
