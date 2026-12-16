#pragma once

#include <cstdint>
#include <mutex>
#include <optional>

#include "base/clock.hpp"

namespace rdm {

class SpeedMeter {
public:
    explicit SpeedMeter(const Clock& clock = DefaultClock()) noexcept;

    void AddBytes(std::uint64_t bytes) noexcept;
    void Reset() noexcept;

    [[nodiscard]] std::uint64_t BytesPerSecond() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> EtaSeconds(
        std::uint64_t remaining_bytes) const noexcept;

private:
    void AdvanceBucketsLocked(Clock::SteadyPoint now) noexcept;

    mutable std::mutex mutex_;
    const Clock* clock_;
    Clock::SteadyPoint bucket_start_{};
    bool initialized_{false};
    std::uint64_t current_bucket_bytes_{0};
    double ewma_bps_{0.0};
};

} // namespace rdm
