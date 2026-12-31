#include "engine/checksum.hpp"

#include "engine/file_naming.hpp"

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace rdm {
namespace {

constexpr std::size_t kHashChunkBytes = 256ULL * 1024ULL;

struct CloseFile {
    void operator()(HANDLE file) const noexcept { CloseHandle(file); }
};

[[nodiscard]] bool IsCancelled(const std::atomic<bool>* cancel) noexcept {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

[[nodiscard]] std::unexpected<Error> CancelledHash() {
    return MakeError(ErrorCode::Cancelled, "Checksum calculation cancelled");
}

} // namespace

std::string NormalizeHexDigest(std::string_view input) {
    constexpr std::string_view whitespace = " \t\n\r\v\f";
    const auto first = input.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    std::string normalized(input.substr(first, input.find_last_not_of(whitespace) - first + 1));
    for (char& c : normalized) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return normalized;
}

Result<HashAlgorithm> ParseHashAlgorithm(std::string_view name) {
    const auto normalized = NormalizeHexDigest(name);
    if (normalized == "sha256" || normalized == "sha-256") {
        return HashAlgorithm::Sha256;
    }
    if (normalized == "sha1" || normalized == "sha-1") {
        return HashAlgorithm::Sha1;
    }
    if (normalized == "md5") {
        return HashAlgorithm::Md5;
    }
    return MakeError(ErrorCode::InvalidArgument, "Unsupported checksum algorithm: " + normalized);
}

std::size_t HexDigestLength(HashAlgorithm algorithm) noexcept {
    switch (algorithm) {
    case HashAlgorithm::Md5:
        return 32;
    case HashAlgorithm::Sha1:
        return 40;
    case HashAlgorithm::Sha256:
        return 64;
    }
    return 0;
}

bool IsValidHexDigest(std::string_view hex, HashAlgorithm algorithm) noexcept {
    return !hex.empty() && hex.size() == HexDigestLength(algorithm) &&
           std::ranges::all_of(hex, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
           });
}

Result<ParsedChecksum> ParseChecksumSpec(std::string_view spec) {
    const auto colon = spec.find(':');
    if (colon == std::string_view::npos) {
        return MakeError(ErrorCode::InvalidArgument, "Checksum must be alg:hex");
    }
    const auto algorithm = ParseHashAlgorithm(spec.substr(0, colon));
    if (!algorithm) {
        return std::unexpected(algorithm.error());
    }
    auto hex = NormalizeHexDigest(spec.substr(colon + 1));
    if (!IsValidHexDigest(hex, *algorithm)) {
        return MakeError(ErrorCode::InvalidArgument,
                         std::format("Expected {} hexadecimal checksum characters",
                                     HexDigestLength(*algorithm)));
    }
    return ParsedChecksum{.algorithm = *algorithm, .expected_hex = std::move(hex)};
}

Result<std::string> ComputeFileHashHex(const std::filesystem::path& path, HashAlgorithm algorithm,
                                       const std::atomic<bool>* cancel,
                                       const HashProgressCallback& on_progress) {
    if (IsCancelled(cancel)) {
        return CancelledHash();
    }
    const auto extended_path = ToExtendedLengthPath(path);
    const HANDLE file = CreateFileW(extended_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "Failed to open file for checksum verification",
                         static_cast<int>(GetLastError()));
    }
    const std::unique_ptr<void, CloseFile> guard(file);

    LARGE_INTEGER file_size{};
    if (GetFileSizeEx(file, &file_size) == FALSE) {
        return MakeError(ErrorCode::IoError, "Failed to read file size for checksum verification",
                         static_cast<int>(GetLastError()));
    }
    auto hasher = CngHash::Create(algorithm);
    if (!hasher) {
        return std::unexpected(hasher.error());
    }

    const auto total = static_cast<std::uint64_t>(file_size.QuadPart);
    std::uint64_t read = 0;
    if (on_progress) {
        on_progress(read, total);
    }
    std::vector<std::byte> buffer(kHashChunkBytes);
    while (!IsCancelled(cancel)) {
        DWORD count = 0;
        if (ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) ==
            FALSE) {
            return MakeError(ErrorCode::IoError, "Read error during checksum verification",
                             static_cast<int>(GetLastError()));
        }
        if (count == 0 || IsCancelled(cancel)) {
            break;
        }
        const auto updated = hasher->Update(std::span(buffer).first(count));
        if (!updated) {
            return std::unexpected(updated.error());
        }
        read += count;
        if (on_progress) {
            on_progress(read, total);
        }
    }
    if (IsCancelled(cancel)) {
        return CancelledHash();
    }
    return hasher->FinishHex();
}

Result<void> VerifyFileChecksum(const std::filesystem::path& path, std::string_view spec) {
    const auto parsed = ParseChecksumSpec(spec);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    const auto actual = ComputeFileHashHex(path, parsed->algorithm);
    if (!actual) {
        return std::unexpected(actual.error());
    }
    if (*actual != parsed->expected_hex) {
        return MakeError(
            ErrorCode::HashMismatch,
            std::format("Checksum mismatch: expected {}, got {}", parsed->expected_hex, *actual));
    }
    return {};
}

} // namespace rdm
