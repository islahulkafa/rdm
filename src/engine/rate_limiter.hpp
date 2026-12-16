#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include "base/clock.hpp"

namespace rdm {

class RateLimiter {
public:
    explicit RateLimiter(std::uint64_t bytes_per_sec = 0, const Clock& clock = DefaultClock(),
                         RateLimiter* parent = nullptr) noexcept;

    void SetRate(std::uint64_t bytes_per_sec) noexcept;
    [[nodiscard]] std::uint64_t Rate() const noexcept;

    [[nodiscard]] std::size_t Request(std::size_t requested_bytes) noexcept;
    [[nodiscard]] std::chrono::milliseconds WaitHint(std::size_t bytes) const noexcept;

private:
    void RefillLocked(Clock::SteadyPoint now) noexcept;

    mutable std::mutex mutex_;
    const Clock* clock_;
    RateLimiter* parent_{nullptr};
    std::uint64_t rate_bps_{0};
    double tokens_{0.0};
    double burst_{0.0};
    Clock::SteadyPoint last_refill_{};
    bool initialized_{false};
};

} // namespace rdm
