#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace rdm {

[[nodiscard]] std::optional<std::string> ParseContentDisposition(std::string_view header_value);

} // namespace rdm
