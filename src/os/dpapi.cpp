#include "os/dpapi.hpp"

#include <windows.h>

#include <wincrypt.h>

#include <cstddef>
#include <cstring>
#include <vector>

namespace rdm {
namespace {

constexpr std::string_view kPrefix{"dpapi:v1:"};
constexpr std::size_t kMaxBlob = 131072U;
constexpr std::size_t kMaxEncoded = ((kMaxBlob + 2U) / 3U) * 4U;

class ScopedBlob {
public:
    explicit ScopedBlob(bool wipe = false) noexcept : wipe_(wipe) {}
    ScopedBlob(const ScopedBlob&) = delete;
    ScopedBlob& operator=(const ScopedBlob&) = delete;
    ScopedBlob(ScopedBlob&&) = delete;
    ScopedBlob& operator=(ScopedBlob&&) = delete;
    ~ScopedBlob() noexcept {
        if (blob.pbData != nullptr) {
            if (wipe_) {
                SecureZeroMemory(blob.pbData, blob.cbData);
            }
            LocalFree(blob.pbData);
        }
    }

    [[nodiscard]] DATA_BLOB& Get() noexcept { return blob; }

private:
    DATA_BLOB blob{};
    bool wipe_;
};

class MutableInput {
public:
    explicit MutableInput(std::string_view text) : bytes_(text.size()) {
        std::memcpy(bytes_.data(), text.data(), text.size());
    }
    MutableInput(const MutableInput&) = delete;
    MutableInput& operator=(const MutableInput&) = delete;
    MutableInput(MutableInput&&) = delete;
    MutableInput& operator=(MutableInput&&) = delete;
    ~MutableInput() noexcept { SecureZeroMemory(bytes_.data(), bytes_.size()); }

    [[nodiscard]] DATA_BLOB View() noexcept {
        return {.cbData = static_cast<DWORD>(bytes_.size()), .pbData = bytes_.data()};
    }

private:
    std::vector<BYTE> bytes_;
};

[[nodiscard]] Result<std::string> Encode(const DATA_BLOB& blob) {
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    DWORD count = 0;
    if (CryptBinaryToStringA(blob.pbData, blob.cbData, flags, nullptr, &count) == FALSE) {
        return MakeError(ErrorCode::InternalFault, "Could not size protected secret envelope",
                         static_cast<int>(GetLastError()));
    }
    std::string encoded(count, '\0');
    if (CryptBinaryToStringA(blob.pbData, blob.cbData, flags, encoded.data(), &count) == FALSE) {
        return MakeError(ErrorCode::InternalFault, "Could not encode protected secret envelope",
                         static_cast<int>(GetLastError()));
    }
    encoded.resize(count);
    return encoded;
}

} // namespace

Result<std::string> ProtectSecretString(std::string_view plaintext, std::string_view purpose) {
    if (plaintext.empty()) {
        return std::string{};
    }
    if (plaintext.size() > kMaxDpapiSecretBytes || purpose.empty() || purpose.size() > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid secret or purpose size");
    }
    MutableInput plaintext_input(plaintext);
    auto input = plaintext_input.View();
    MutableInput purpose_input(purpose);
    auto entropy = purpose_input.View();
    ScopedBlob output;
    if (CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                         &output.Get()) == FALSE) {
        return MakeError(ErrorCode::InternalFault, "Could not protect secret for current user",
                         static_cast<int>(GetLastError()));
    }
    if (output.Get().cbData == 0U || output.Get().cbData > kMaxBlob) {
        return MakeError(ErrorCode::OutOfRange, "Protected secret exceeds storage limit");
    }
    return Encode(output.Get()).transform([](const std::string& encoded) {
        return std::string(kPrefix) + encoded;
    });
}

Result<std::string> UnprotectSecretString(std::string_view stored, std::string_view purpose) {
    if (!stored.starts_with(kPrefix)) {
        if (stored.size() > kMaxDpapiSecretBytes) {
            return MakeError(ErrorCode::OutOfRange, "Legacy secret exceeds storage limit");
        }
        return std::string(stored);
    }
    stored.remove_prefix(kPrefix.size());
    if (stored.empty() || stored.size() > kMaxEncoded || purpose.empty() ||
        purpose.size() > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::ParseError, "Invalid protected secret envelope size");
    }
    constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT;
    const std::string text(stored);
    const auto size = static_cast<DWORD>(text.size());
    DWORD count = 0;
    if (CryptStringToBinaryA(text.c_str(), size, flags, nullptr, &count, nullptr, nullptr) ==
            FALSE ||
        count == 0U || count > kMaxBlob) {
        return MakeError(ErrorCode::ParseError, "Invalid protected secret encoding");
    }
    std::vector<BYTE> decoded(count);
    if (CryptStringToBinaryA(text.c_str(), size, flags, decoded.data(), &count, nullptr, nullptr) ==
        FALSE) {
        return MakeError(ErrorCode::ParseError, "Could not decode protected secret");
    }
    DATA_BLOB input{.cbData = count, .pbData = decoded.data()};
    const auto canonical = Encode(input);
    if (!canonical || *canonical != stored) {
        return MakeError(ErrorCode::ParseError, "Noncanonical protected secret encoding");
    }
    MutableInput purpose_input(purpose);
    auto entropy = purpose_input.View();
    ScopedBlob output(true);
    if (CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                           &output.Get()) == FALSE) {
        return MakeError(ErrorCode::PermissionDenied, "Could not decrypt secret for current user",
                         static_cast<int>(GetLastError()));
    }
    if (output.Get().cbData == 0U || output.Get().cbData > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Decrypted secret has invalid size");
    }
    std::string plaintext(output.Get().cbData, '\0');
    std::memcpy(plaintext.data(), output.Get().pbData, plaintext.size());
    return plaintext;
}

} // namespace rdm
