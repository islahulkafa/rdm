#include "engine/speed_meter.hpp"

#include <algorithm>
#include <cmath>

namespace rdm {

namespace {
constexpr double kEwmaAlpha = 0.35;
} // namespace

SpeedMeter::SpeedMeter(const Clock& clock) noexcept : clock_(&clock) {}

void SpeedMeter::AddBytes(std::uint64_t bytes) noexcept {
    std::scoped_lock lock(mutex_);
    AdvanceBucketsLocked(clock_->Now());
    current_bucket_bytes_ += bytes;
}

void SpeedMeter::Reset() noexcept {
    std::scoped_lock lock(mutex_);
    initialized_ = false;
    current_bucket_bytes_ = 0;
    ewma_bps_ = 0.0;
}

void SpeedMeter::AdvanceBucketsLocked(Clock::SteadyPoint now) noexcept {
    if (!initialized_) {
        bucket_start_ = now;
        initialized_ = true;
        return;
    }
    while (now - bucket_start_ >= std::chrono::seconds(1)) {
        const double sample = static_cast<double>(current_bucket_bytes_);
        if (ewma_bps_ <= 0.0) {
            ewma_bps_ = sample;
        } else {
            ewma_bps_ = (kEwmaAlpha * sample) + ((1.0 - kEwmaAlpha) * ewma_bps_);
        }
        current_bucket_bytes_ = 0;
        bucket_start_ += std::chrono::seconds(1);
    }
}

std::uint64_t SpeedMeter::BytesPerSecond() const noexcept {
    std::scoped_lock lock(mutex_);
    const auto now = clock_->Now();
    const_cast<SpeedMeter*>(this)->AdvanceBucketsLocked(now);
    const double elapsed = std::chrono::duration<double>(now - bucket_start_).count();
    if (ewma_bps_ <= 0.0 && elapsed > 0.05 && current_bucket_bytes_ > 0) {
        return static_cast<std::uint64_t>(static_cast<double>(current_bucket_bytes_) / elapsed);
    }
    return static_cast<std::uint64_t>(std::max(0.0, std::round(ewma_bps_)));
}

std::optional<std::uint64_t> SpeedMeter::EtaSeconds(std::uint64_t remaining_bytes) const noexcept {
    if (remaining_bytes == 0) {
        return 0ULL;
    }
    const std::uint64_t bps = BytesPerSecond();
    if (bps == 0) {
        return std::nullopt;
    }
    return (remaining_bytes + bps - 1ULL) / bps;
}

} // namespace rdm
