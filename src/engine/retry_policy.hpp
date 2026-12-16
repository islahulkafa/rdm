#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace rdm {

struct RetryPolicy {
    std::uint32_t max_attempts{10};
    std::chrono::milliseconds base_delay{1000};
    std::chrono::milliseconds max_delay{60000};

    [[nodiscard]] std::chrono::milliseconds NextDelay(std::uint32_t attempt,
                                                      std::optional<std::uint32_t> retry_after_sec,
                                                      std::uint64_t jitter_seed) const noexcept;

    [[nodiscard]] static bool IsRetryableHttpStatus(int status) noexcept;
};

} // namespace rdm
