#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include "base/result.hpp"
#include "engine/range_set.hpp"

namespace rdm {

struct ResumeState {
    std::uint64_t total_size{0};
    bool has_total_size{false};
    std::string etag;
    std::string last_modified;
    std::string final_url;
    std::string original_url;
    RangeSet durable;
};

[[nodiscard]] Result<void> SaveResumeFileAtomic(const std::filesystem::path& ctl_path,
                                                const ResumeState& state);
[[nodiscard]] Result<ResumeState> LoadResumeFile(const std::filesystem::path& ctl_path);

} // namespace rdm
