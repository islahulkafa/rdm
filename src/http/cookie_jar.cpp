#include "http/cookie_jar.hpp"

#include <algorithm>
#include <cctype>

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

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

bool DomainMatches(std::string_view host, std::string_view domain) noexcept {
    if (domain.empty()) {
        return false;
    }
    if (!domain.empty() && domain.front() == '.') {
        domain.remove_prefix(1);
    }
    if (host == domain) {
        return true;
    }
    if (host.size() > domain.size() &&
        host.substr(host.size() - domain.size()) == domain &&
        host[host.size() - domain.size() - 1] == '.') {
        return true;
    }
    return false;
}

} // namespace

void CookieJar::SetUserCookies(std::string cookie_header) {
    user_cookie_header_ = std::move(cookie_header);
}

void CookieJar::AddSetCookie(const Url& origin, std::string_view set_cookie_header) {
    CookieEntry entry;
    entry.domain = origin.ascii_host;

    std::size_t pos = set_cookie_header.find(';');
    const std::string_view nv =
        TrimOws(pos == std::string_view::npos ? set_cookie_header : set_cookie_header.substr(0, pos));
    const std::size_t eq = nv.find('=');
    if (eq == std::string_view::npos || eq == 0) {
        return;
    }
    entry.name = std::string(TrimOws(nv.substr(0, eq)));
    entry.value = std::string(TrimOws(nv.substr(eq + 1)));

    while (pos != std::string_view::npos && pos < set_cookie_header.size()) {
        const std::size_t next = set_cookie_header.find(';', pos + 1);
        const std::string_view attr = TrimOws(
            next == std::string_view::npos ? set_cookie_header.substr(pos + 1)
                                           : set_cookie_header.substr(pos + 1, next - pos - 1));
        pos = next;
        const std::size_t aeq = attr.find('=');
        const std::string key =
            ToLowerAscii(aeq == std::string_view::npos ? attr : TrimOws(attr.substr(0, aeq)));
        const std::string_view aval =
            aeq == std::string_view::npos ? std::string_view{} : TrimOws(attr.substr(aeq + 1));

        if (key == "secure") {
            entry.secure = true;
        } else if (key == "domain" && !aval.empty()) {
            const std::string dom = ToLowerAscii(aval);
            if (DomainMatches(origin.ascii_host, dom)) {
                entry.domain = dom;
            }
        } else if (key == "path" && !aval.empty() && aval.front() == '/') {
            entry.path = std::string(aval);
        }
    }

    for (auto& existing : entries_) {
        if (existing.name == entry.name && existing.domain == entry.domain &&
            existing.path == entry.path) {
            existing = std::move(entry);
            return;
        }
    }
    entries_.push_back(std::move(entry));
}

std::string CookieJar::HeaderFor(const Url& url, bool is_initial_origin) const {
    std::string out;
    if (is_initial_origin && !user_cookie_header_.empty()) {
        out = user_cookie_header_;
    }
    for (const auto& entry : entries_) {
        if (entry.secure && !url.IsHttps()) {
            continue;
        }
        if (!DomainMatches(url.ascii_host, entry.domain)) {
            continue;
        }
        if (url.path.rfind(entry.path, 0) != 0) {
            continue;
        }
        if (!out.empty()) {
            out += "; ";
        }
        out += entry.name + "=" + entry.value;
    }
    return out;
}

} // namespace rdm
