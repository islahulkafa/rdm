#pragma once

#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

[[nodiscard]] Result<std::wstring> Utf8ToWide(std::string_view utf8);
[[nodiscard]] Result<std::string> WideToUtf8(std::wstring_view wide);

} // namespace rdm
