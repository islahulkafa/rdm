#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "http/url.hpp"

namespace rdm {

struct CookieEntry {
    std::string name;
    std::string value;
    std::string domain;
    std::string path{"/"};
    bool secure{false};
};

class CookieJar {
public:
    void SetUserCookies(std::string cookie_header);
    void AddSetCookie(const Url& origin, std::string_view set_cookie_header);
    [[nodiscard]] std::string HeaderFor(const Url& url, bool is_initial_origin) const;

private:
    std::string user_cookie_header_;
    std::vector<CookieEntry> entries_;
};

} // namespace rdm
