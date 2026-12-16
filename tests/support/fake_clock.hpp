#pragma once

#include "base/clock.hpp"

namespace rdm::testing {

class FakeClock final : public Clock {
public:
    SteadyPoint Now() const noexcept override { return steady_; }
    SystemPoint WallNow() const noexcept override { return wall_; }

    void Advance(std::chrono::nanoseconds delta) noexcept {
        steady_ += delta;
        wall_ += std::chrono::duration_cast<SystemPoint::duration>(delta);
    }

    void SetWall(SystemPoint wall) noexcept { wall_ = wall; }

private:
    SteadyPoint steady_{std::chrono::steady_clock::duration::zero()};
    SystemPoint wall_{std::chrono::system_clock::duration::zero()};
};

} // namespace rdm::testing
