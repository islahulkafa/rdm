#include <cstddef>
#include <cstdint>
#include <string_view>

#include "http/content_disposition.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    const auto res = rdm::ParseContentDisposition(sv);
    (void)res;
    return 0;
}
