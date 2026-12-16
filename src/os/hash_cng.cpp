#include "os/hash_cng.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <array>

namespace rdm {

struct CngHash::Impl {
    BCRYPT_ALG_HANDLE alg{nullptr};
    BCRYPT_HASH_HANDLE hash{nullptr};
    std::vector<std::byte> hash_object;
    DWORD digest_len{0};

    ~Impl() noexcept {
        if (hash != nullptr) {
            BCryptDestroyHash(hash);
        }
        if (alg != nullptr) {
            BCryptCloseAlgorithmProvider(alg, 0);
        }
    }
};

CngHash::~CngHash() noexcept = default;
CngHash::CngHash(CngHash&&) noexcept = default;
CngHash& CngHash::operator=(CngHash&&) noexcept = default;

Result<CngHash> CngHash::Create(HashAlgorithm alg) {
    LPCWSTR alg_id = nullptr;
    switch (alg) {
    case HashAlgorithm::Md5:
        alg_id = BCRYPT_MD5_ALGORITHM;
        break;
    case HashAlgorithm::Sha1:
        alg_id = BCRYPT_SHA1_ALGORITHM;
        break;
    case HashAlgorithm::Sha256:
        alg_id = BCRYPT_SHA256_ALGORITHM;
        break;
    }

    auto impl = std::make_unique<Impl>();
    NTSTATUS status = BCryptOpenAlgorithmProvider(&impl->alg, alg_id, nullptr, 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptOpenAlgorithmProvider failed",
                         static_cast<int>(status));
    }

    DWORD obj_len = 0;
    DWORD cb = 0;
    status = BCryptGetProperty(impl->alg, BCRYPT_OBJECT_LENGTH,
                               reinterpret_cast<PUCHAR>(&obj_len), sizeof(obj_len), &cb, 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptGetProperty(OBJECT_LENGTH) failed",
                         static_cast<int>(status));
    }

    status = BCryptGetProperty(impl->alg, BCRYPT_HASH_LENGTH,
                               reinterpret_cast<PUCHAR>(&impl->digest_len),
                               sizeof(impl->digest_len), &cb, 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptGetProperty(HASH_LENGTH) failed",
                         static_cast<int>(status));
    }

    impl->hash_object.resize(obj_len);
    status = BCryptCreateHash(impl->alg, &impl->hash,
                              reinterpret_cast<PUCHAR>(impl->hash_object.data()), obj_len, nullptr,
                              0, 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptCreateHash failed",
                         static_cast<int>(status));
    }

    CngHash out;
    out.impl_ = std::move(impl);
    return out;
}

Result<void> CngHash::Update(std::span<const std::byte> data) {
    if (!impl_ || impl_->hash == nullptr) {
        return MakeError(ErrorCode::InvalidArgument, "CngHash is uninitialized");
    }
    if (data.empty()) {
        return {};
    }
    const NTSTATUS status = BCryptHashData(
        impl_->hash, const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(data.data())),
        static_cast<ULONG>(data.size()), 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptHashData failed",
                         static_cast<int>(status));
    }
    return {};
}

Result<std::vector<std::byte>> CngHash::Finish() {
    if (!impl_ || impl_->hash == nullptr) {
        return MakeError(ErrorCode::InvalidArgument, "CngHash is uninitialized");
    }
    std::vector<std::byte> digest(impl_->digest_len);
    const NTSTATUS status =
        BCryptFinishHash(impl_->hash, reinterpret_cast<PUCHAR>(digest.data()),
                         static_cast<ULONG>(digest.size()), 0);
    if (status < 0) {
        return MakeError(ErrorCode::InternalFault, "BCryptFinishHash failed",
                         static_cast<int>(status));
    }
    return digest;
}

Result<std::string> CngHash::FinishHex() {
    auto digest = Finish();
    if (!digest.has_value()) {
        return std::unexpected(digest.error());
    }
    return BytesToHexLower(*digest);
}

Result<std::vector<std::byte>> CngHash::Compute(HashAlgorithm alg,
                                                std::span<const std::byte> data) {
    auto h = Create(alg);
    if (!h.has_value()) {
        return std::unexpected(h.error());
    }
    auto u = h->Update(data);
    if (!u.has_value()) {
        return std::unexpected(u.error());
    }
    return h->Finish();
}

Result<std::string> CngHash::ComputeHex(HashAlgorithm alg, std::span<const std::byte> data) {
    auto digest = Compute(alg, data);
    if (!digest.has_value()) {
        return std::unexpected(digest.error());
    }
    return BytesToHexLower(*digest);
}

std::string BytesToHexLower(std::span<const std::byte> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2U);
    for (const std::byte b : data) {
        const auto v = std::to_integer<std::uint8_t>(b);
        out.push_back(kHex[v >> 4U]);
        out.push_back(kHex[v & 0x0FU]);
    }
    return out;
}

} // namespace rdm
