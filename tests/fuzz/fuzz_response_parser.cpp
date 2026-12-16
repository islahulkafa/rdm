#include <cstddef>
#include <cstdint>
#include <span>

#include "http/response_parser.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    rdm::HttpResponseParser parser;
    const auto bytes = std::as_bytes(std::span<const std::uint8_t>(data, size));
    const auto res = parser.Feed(bytes);
    (void)res;
    return 0;
}
