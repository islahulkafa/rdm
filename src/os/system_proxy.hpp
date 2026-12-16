#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace rdm {

enum class ProxyMode : std::uint8_t { None = 0, System = 1, Http = 2, Socks5 = 3 };

struct ProxyConfig {
    ProxyMode mode{ProxyMode::None};
    std::string host;
    std::uint16_t port{0};
    std::string username;
    std::string password;

    [[nodiscard]] bool IsDirect() const noexcept { return mode == ProxyMode::None; }
};

struct ResolvedProxy {
    ProxyMode effective_mode{ProxyMode::None};
    std::string host;
    std::uint16_t port{0};
};

[[nodiscard]] ResolvedProxy ResolveSystemProxyForUrl(std::string_view url);

} // namespace rdm
