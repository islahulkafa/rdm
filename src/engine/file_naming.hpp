#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace rdm {

[[nodiscard]] std::string SanitizeFilename(std::string_view raw);
[[nodiscard]] std::filesystem::path ResolveUniquePath(const std::filesystem::path& directory,
                                                      std::string_view filename);
[[nodiscard]] std::filesystem::path ToExtendedLengthPath(const std::filesystem::path& path);

} // namespace rdm
