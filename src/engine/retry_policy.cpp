#include "engine/retry_policy.hpp"

#include <algorithm>

namespace rdm {

std::chrono::milliseconds RetryPolicy::NextDelay(std::uint32_t attempt,
                                                 std::optional<std::uint32_t> retry_after_sec,
                                                 std::uint64_t jitter_seed) const noexcept {
    const std::uint32_t clamped_shift = std::min<std::uint32_t>(attempt, 16U);
    const std::int64_t exp_ms = base_delay.count() * (1LL << clamped_shift);
    const std::int64_t capped_ms = std::min<std::int64_t>(exp_ms, max_delay.count());

    // Deterministic +/-20% jitter derived from splitmix64 of jitter_seed.
    std::uint64_t z = jitter_seed + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z ^= (z >> 31U);
    const std::int64_t jitter_pct = static_cast<std::int64_t>(z % 41ULL) - 20LL; // [-20, +20]
    std::int64_t delay_ms = capped_ms + (capped_ms * jitter_pct) / 100LL;

    if (retry_after_sec.has_value()) {
        const std::int64_t ra_ms = static_cast<std::int64_t>(*retry_after_sec) * 1000LL;
        delay_ms = std::max(delay_ms, ra_ms);
    }
    return std::chrono::milliseconds(std::max<std::int64_t>(0, delay_ms));
}

bool RetryPolicy::IsRetryableHttpStatus(int status) noexcept {
    return status == 408 || status == 429 || status == 500 || status == 502 || status == 503 ||
           status == 504;
}

} // namespace rdm
