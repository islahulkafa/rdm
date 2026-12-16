#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

struct Url {
    std::string scheme;
    std::string username;
    std::string password;
    std::string host;
    std::string ascii_host;
    std::uint16_t port{0};
    bool has_explicit_port{false};
    bool is_ipv6_literal{false};
    std::string path{"/"};
    std::string query;
    std::string fragment;

    [[nodiscard]] static Result<Url> Parse(std::string_view raw);

    [[nodiscard]] std::uint16_t EffectivePort() const noexcept {
        if (port != 0) {
            return port;
        }
        return scheme == "https" ? 443 : 80;
    }

    [[nodiscard]] bool IsHttps() const noexcept { return scheme == "https"; }
    [[nodiscard]] std::string HostHeader() const;
    [[nodiscard]] std::string RequestTarget() const;
    [[nodiscard]] std::string Origin() const;
    [[nodiscard]] std::string Canonical() const;
    [[nodiscard]] std::string SuggestedFilename() const;

    [[nodiscard]] bool SameOrigin(const Url& other) const noexcept;
    [[nodiscard]] Result<Url> Resolve(std::string_view reference) const;
};

[[nodiscard]] std::string PercentDecode(std::string_view input);

} // namespace rdm
