#include "base/crc32.hpp"

#include <array>

namespace rdm {

namespace {

constexpr auto MakeCrc32Table() noexcept {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = (c & 1U) != 0U ? (0xEDB88320U ^ (c >> 1U)) : (c >> 1U);
        }
        table[i] = c;
    }
    return table;
}

inline constexpr auto kCrc32Table = MakeCrc32Table();

} // namespace

std::uint32_t UpdateCrc32(std::uint32_t current, std::span<const std::byte> data) noexcept {
    std::uint32_t c = ~current;
    for (const std::byte b : data) {
        const auto idx = static_cast<std::uint8_t>((c ^ std::to_integer<std::uint8_t>(b)) & 0xFFU);
        c = kCrc32Table[idx] ^ (c >> 8U);
    }
    return ~c;
}

} // namespace rdm
