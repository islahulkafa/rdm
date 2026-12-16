#pragma once

#include <chrono>

namespace rdm {

class Clock {
public:
    using SteadyPoint = std::chrono::steady_clock::time_point;
    using SystemPoint = std::chrono::system_clock::time_point;

    virtual ~Clock() = default;

    [[nodiscard]] virtual SteadyPoint Now() const noexcept = 0;
    [[nodiscard]] virtual SystemPoint WallNow() const noexcept = 0;
};

class SystemClock final : public Clock {
public:
    [[nodiscard]] SteadyPoint Now() const noexcept override;
    [[nodiscard]] SystemPoint WallNow() const noexcept override;
};

[[nodiscard]] const Clock& DefaultClock() noexcept;

} // namespace rdm
