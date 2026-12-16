#include <cstddef>
#include <cstdint>
#include <span>

#include "http/chunked.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    rdm::ChunkedDecoder decoder;
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    const auto res = decoder.Feed(bytes, [](std::span<const std::byte>) {});
    (void)res;
    return 0;
}
