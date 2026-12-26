#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

inline constexpr std::size_t kMaxDpapiSecretBytes = 65536U;

[[nodiscard]] Result<std::string> ProtectSecretString(std::string_view plaintext,
                                                      std::string_view purpose);
[[nodiscard]] Result<std::string> UnprotectSecretString(std::string_view stored,
                                                        std::string_view purpose);

} // namespace rdm
