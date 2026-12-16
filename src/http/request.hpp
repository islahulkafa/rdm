#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "engine/range_set.hpp"
#include "http/url.hpp"

namespace rdm {

struct HttpRequest {
    std::string method{"GET"};
    Url url;
    bool use_proxy_absolute_uri{false};
    std::optional<ByteRange> range;
    std::string if_range;
    std::string authorization;
    std::string proxy_authorization;
    std::string user_agent{"RapidDownloadManager/0.0.1"};
    std::string referer;
    std::string cookie;
    bool keep_alive{true};
    std::vector<std::pair<std::string, std::string>> extra_headers;

    [[nodiscard]] std::string Serialize() const;
};

} // namespace rdm
