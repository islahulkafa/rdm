#include <cstddef>
#include <cstdint>
#include <string_view>

#include "http/url.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (auto u = rdm::Url::Parse(sv); u.has_value()) {
        const auto canon = u->Canonical();
        (void)canon;
    }
    return 0;
}
