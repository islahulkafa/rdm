#pragma once

#include "os/hash_cng.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace rdm {

struct ParsedChecksum {
    HashAlgorithm algorithm{HashAlgorithm::Sha256};
    std::string expected_hex;
};

[[nodiscard]] Result<HashAlgorithm> ParseHashAlgorithm(std::string_view name);
[[nodiscard]] Result<ParsedChecksum> ParseChecksumSpec(std::string_view spec);
[[nodiscard]] std::string NormalizeHexDigest(std::string_view input);
[[nodiscard]] std::size_t HexDigestLength(HashAlgorithm algorithm) noexcept;
[[nodiscard]] bool IsValidHexDigest(std::string_view hex, HashAlgorithm algorithm) noexcept;

using HashProgressCallback =
    std::function<void(std::uint64_t bytes_read, std::uint64_t total_bytes)>;

[[nodiscard]] Result<std::string> ComputeFileHashHex(const std::filesystem::path& path,
                                                     HashAlgorithm algorithm,
                                                     const std::atomic<bool>* cancel = nullptr,
                                                     const HashProgressCallback& on_progress = {});
[[nodiscard]] Result<void> VerifyFileChecksum(const std::filesystem::path& path,
                                              std::string_view spec);

} // namespace rdm
