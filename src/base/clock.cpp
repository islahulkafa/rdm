#include "base/clock.hpp"

namespace rdm {

Clock::SteadyPoint SystemClock::Now() const noexcept {
    return std::chrono::steady_clock::now();
}

Clock::SystemPoint SystemClock::WallNow() const noexcept {
    return std::chrono::system_clock::now();
}

const Clock& DefaultClock() noexcept {
    static const SystemClock instance;
    return instance;
}

} // namespace rdm
