#pragma once

#include "engine/library_store.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rdm {

struct BatchEntry {
    std::string url;
    std::string referer;
    std::string cookies;
    std::string filename;
};

struct BatchParseResult {
    std::vector<BatchEntry> entries;
    std::size_t invalid_lines{0};
    bool truncated{false};
};

inline constexpr std::size_t kDefaultBatchLimit = 1000U;

[[nodiscard]] std::vector<std::string> ExpandWildcardUrl(std::string_view pattern,
                                                         std::size_t max_items = kDefaultBatchLimit);

[[nodiscard]] BatchParseResult ParseBatchText(std::string_view text,
                                              std::size_t max_items = kDefaultBatchLimit);

[[nodiscard]] std::string ExportUrlsTxt(std::span<const DownloadRecord> records);
[[nodiscard]] std::string ExportUrlsEf2(std::span<const DownloadRecord> records);

} // namespace rdm
