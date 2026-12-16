#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/result.hpp"

namespace rdm {

enum class HashAlgorithm : std::uint8_t { Md5, Sha1, Sha256 };

class CngHash {
public:
    CngHash() noexcept = default;
    ~CngHash() noexcept;

    CngHash(const CngHash&) = delete;
    CngHash& operator=(const CngHash&) = delete;
    CngHash(CngHash&&) noexcept;
    CngHash& operator=(CngHash&&) noexcept;

    [[nodiscard]] static Result<CngHash> Create(HashAlgorithm alg);

    [[nodiscard]] Result<void> Update(std::span<const std::byte> data);
    [[nodiscard]] Result<std::vector<std::byte>> Finish();
    [[nodiscard]] Result<std::string> FinishHex();

    [[nodiscard]] static Result<std::vector<std::byte>> Compute(HashAlgorithm alg,
                                                                std::span<const std::byte> data);
    [[nodiscard]] static Result<std::string> ComputeHex(HashAlgorithm alg,
                                                        std::span<const std::byte> data);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::string BytesToHexLower(std::span<const std::byte> data);

} // namespace rdm
