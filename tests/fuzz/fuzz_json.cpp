#include <cstddef>
#include <cstdint>
#include <string_view>

#include "base/json.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (auto v = rdm::JsonValue::Parse(sv); v.has_value()) {
        const auto dumped = v->Dump();
        (void)dumped;
    }
    return 0;
}
