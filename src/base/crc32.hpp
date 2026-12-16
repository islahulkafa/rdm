#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace rdm {

[[nodiscard]] std::uint32_t UpdateCrc32(std::uint32_t current,
                                        std::span<const std::byte> data) noexcept;

[[nodiscard]] inline std::uint32_t ComputeCrc32(std::span<const std::byte> data) noexcept {
    return UpdateCrc32(0, data);
}

} // namespace rdm
