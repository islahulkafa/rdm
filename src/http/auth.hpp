#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

struct DigestChallenge {
    std::string realm;
    std::string nonce;
    std::string opaque;
    std::string qop;
    std::string algorithm{"MD5"};
};

[[nodiscard]] std::string Base64Encode(std::string_view input);
[[nodiscard]] std::string BuildBasicAuthorization(std::string_view username,
                                                  std::string_view password);

[[nodiscard]] Result<DigestChallenge> ParseDigestChallenge(std::string_view header_value);
[[nodiscard]] Result<std::string> BuildDigestAuthorization(
    const DigestChallenge& challenge, std::string_view method, std::string_view digest_uri,
    std::string_view username, std::string_view password, std::uint32_t nc,
    std::string_view cnonce);

} // namespace rdm
