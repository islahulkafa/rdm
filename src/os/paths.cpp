#include "os/paths.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>

#include "base/log.hpp"

namespace rdm {

namespace {

std::filesystem::path DiskSpaceDirectory(const std::filesystem::path& path) {
    std::error_code ec;
    auto probe = std::filesystem::absolute(path, ec).lexically_normal();
    if (ec) {
        return {};
    }
    while (!probe.empty()) {
        const auto status = std::filesystem::status(probe, ec);
        if (std::filesystem::is_directory(status)) {
            return probe;
        }
        if (std::filesystem::exists(status)) {
            // Follow an existing file link before choosing its volume.
            auto resolved = std::filesystem::canonical(probe, ec);
            return ec ? std::filesystem::path{} : resolved.parent_path();
        }
        if (status.type() != std::filesystem::file_type::not_found) {
            break;
        }
        const auto parent = probe.parent_path();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    return {};
}

std::uint64_t RemainingAllocation(std::uint64_t required, std::uint64_t allocated) noexcept {
    return required > allocated ? required - allocated : 0;
}

std::string FormatDiskBytes(std::uint64_t bytes) {
    static constexpr std::array<std::string_view, 7> kUnits{
        "bytes", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB",
    };
    if (bytes < 1024) {
        return std::format("{} bytes", bytes);
    }
    auto size = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (size >= 1024 && unit < kUnits.size() - 1) {
        size /= 1024;
        ++unit;
    }
    return std::format("{:.1f} {}", size, kUnits.at(unit));
}

} // namespace

std::optional<DiskSpaceInfo> QueryDiskSpace(const std::filesystem::path& path) noexcept try {
    auto probe = DiskSpaceDirectory(path);
    if (probe.empty()) {
        return std::nullopt;
    }
    probe /= L""; // GetDiskFreeSpaceExW requires the trailing separator on UNC shares.
    ULARGE_INTEGER avail{};
    ULARGE_INTEGER total{};
    if (GetDiskFreeSpaceExW(probe.c_str(), &avail, &total, nullptr) == FALSE) {
        return std::nullopt;
    }
    return DiskSpaceInfo{
        .available_bytes = static_cast<std::uint64_t>(avail.QuadPart),
        .total_bytes = static_cast<std::uint64_t>(total.QuadPart),
    };
} catch (...) {
    return std::nullopt;
}

std::uint64_t AllocatedBytesOnDisk(const std::filesystem::path& path) noexcept {
    DWORD high = 0;
    SetLastError(ERROR_SUCCESS);
    const DWORD low = GetCompressedFileSizeW(path.c_str(), &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != ERROR_SUCCESS) {
        return 0;
    }
    return (static_cast<std::uint64_t>(high) << 32U) | low;
}

Result<void> ValidateDiskSpace(std::uint64_t required_bytes,
                               std::uint64_t existing_allocated_bytes,
                               std::uint64_t available_bytes) {
    const auto remaining = RemainingAllocation(required_bytes, existing_allocated_bytes);
    if (available_bytes < remaining) {
        return MakeError(ErrorCode::DiskFull,
                         std::format("Insufficient disk space: need {}, {} available",
                                     FormatDiskBytes(remaining), FormatDiskBytes(available_bytes)));
    }
    return {};
}

Result<void> CheckAvailableDiskSpace(const std::filesystem::path& path,
                                     std::uint64_t required_bytes,
                                     std::uint64_t existing_allocated_bytes) {
    if (RemainingAllocation(required_bytes, existing_allocated_bytes) == 0) {
        return {};
    }
    const auto disk = QueryDiskSpace(path);
    if (!disk) {
        TryLog(LogLevel::Warn, "download", "Could not determine available destination disk space");
        return {};
    }
    return ValidateDiskSpace(required_bytes, existing_allocated_bytes, disk->available_bytes);
}

std::filesystem::path CurrentExeDirectory() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return std::filesystem::current_path();
        }
        if (len < buf.size() - 1) {
            buf.resize(len);
            return std::filesystem::path(buf).parent_path();
        }
        buf.resize(buf.size() * 2U);
    }
}

bool IsPortableMode() {
    std::error_code ec;
    return std::filesystem::exists(CurrentExeDirectory() / L"rdm.portable", ec);
}

std::filesystem::path ResolveStateDirectory() {
    if (IsPortableMode()) {
        return CurrentExeDirectory() / L"state";
    }
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata)) &&
        appdata != nullptr) {
        std::filesystem::path p(appdata);
        CoTaskMemFree(appdata);
        return p / L"RapidDownloadManager";
    }
    return CurrentExeDirectory() / L"state";
}

std::filesystem::path DefaultDownloadDirectory() {
    if (IsPortableMode()) {
        return CurrentExeDirectory() / L"downloads";
    }
    PWSTR dl = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl)) && dl != nullptr) {
        std::filesystem::path p(dl);
        CoTaskMemFree(dl);
        return p;
    }
    return CurrentExeDirectory() / L"downloads";
}

} // namespace rdm
