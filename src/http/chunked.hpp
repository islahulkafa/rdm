#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

#include "base/result.hpp"

namespace rdm {

class ChunkedDecoder {
public:
    static constexpr std::size_t kMaxLineBytes = 8192;
    static constexpr std::size_t kMaxTrailerBytes = 16384;

    struct FeedResult {
        std::size_t consumed{0};
        bool finished{false};
    };

    void Reset();

    [[nodiscard]] Result<FeedResult> Feed(
        std::span<const std::byte> data,
        const std::function<void(std::span<const std::byte>)>& on_payload);

private:
    enum class State { SizeLine, ChunkData, ChunkCr, ChunkLf, Trailers, Done };

    State state_{State::SizeLine};
    std::string line_buf_;
    std::uint64_t remaining_chunk_{0};
    std::size_t trailer_bytes_{0};
};

} // namespace rdm
