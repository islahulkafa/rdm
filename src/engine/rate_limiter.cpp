#include "engine/rate_limiter.hpp"

#include <algorithm>
#include <cmath>

namespace rdm {

RateLimiter::RateLimiter(std::uint64_t bytes_per_sec, const Clock& clock,
                         RateLimiter* parent) noexcept
    : clock_(&clock), parent_(parent) {
    SetRate(bytes_per_sec);
}

void RateLimiter::SetRate(std::uint64_t bytes_per_sec) noexcept {
    std::scoped_lock lock(mutex_);
    rate_bps_ = bytes_per_sec;
    if (bytes_per_sec == 0) {
        burst_ = 0.0;
        tokens_ = 0.0;
    } else {
        burst_ = static_cast<double>(bytes_per_sec);
        tokens_ = burst_;
        last_refill_ = clock_->Now();
        initialized_ = true;
    }
}

std::uint64_t RateLimiter::Rate() const noexcept {
    std::scoped_lock lock(mutex_);
    return rate_bps_;
}

void RateLimiter::RefillLocked(Clock::SteadyPoint now) noexcept {
    if (rate_bps_ == 0) {
        return;
    }
    if (!initialized_) {
        last_refill_ = now;
        tokens_ = burst_;
        initialized_ = true;
        return;
    }
    if (now > last_refill_) {
        const double elapsed_sec = std::chrono::duration<double>(now - last_refill_).count();
        tokens_ = std::min(burst_, tokens_ + elapsed_sec * static_cast<double>(rate_bps_));
        last_refill_ = now;
    }
}

std::size_t RateLimiter::Request(std::size_t requested_bytes) noexcept {
    if (requested_bytes == 0) {
        return 0;
    }
    std::size_t capped = requested_bytes;
    {
        std::scoped_lock lock(mutex_);
        if (rate_bps_ > 0) {
            RefillLocked(clock_->Now());
            const auto avail = static_cast<std::size_t>(std::floor(tokens_));
            capped = std::min(capped, avail);
            if (capped == 0) {
                return 0;
            }
            if (parent_ == nullptr) {
                tokens_ -= static_cast<double>(capped);
                return capped;
            }
        }
    }

    if (parent_ != nullptr) {
        const std::size_t parent_granted = parent_->Request(capped);
        std::scoped_lock lock(mutex_);
        if (rate_bps_ > 0) {
            RefillLocked(clock_->Now());
            const auto avail = static_cast<std::size_t>(std::floor(tokens_));
            const std::size_t taken = std::min(parent_granted, avail);
            tokens_ -= static_cast<double>(taken);
            // Parent tokens beyond `taken` stay unreturned in this simple model;
            // `capped` was already bounded by `avail`, so `taken == parent_granted`.
            return taken;
        }
        return parent_granted;
    }
    return capped;
}

std::chrono::milliseconds RateLimiter::WaitHint(std::size_t bytes) const noexcept {
    std::scoped_lock lock(mutex_);
    std::chrono::milliseconds hint{0};
    if (rate_bps_ > 0 && bytes > 0) {
        const double need = static_cast<double>(bytes);
        if (tokens_ < need) {
            const double missing = need - tokens_;
            const double ms = (missing / static_cast<double>(rate_bps_)) * 1000.0;
            hint = std::chrono::milliseconds(static_cast<std::int64_t>(std::ceil(ms)));
        }
    }
    if (parent_ != nullptr) {
        hint = std::max(hint, parent_->WaitHint(bytes));
    }
    return hint;
}

} // namespace rdm
