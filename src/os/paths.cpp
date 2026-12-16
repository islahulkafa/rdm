#include "os/paths.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <cstdlib>
#include <string>

namespace rdm {

std::optional<DiskSpaceInfo> QueryDiskSpace(const std::filesystem::path& path) noexcept {
    std::error_code ec;
    std::filesystem::path probe = std::filesystem::absolute(path, ec);
    if (ec) {
        probe = path;
    }
    while (!probe.empty() && !std::filesystem::exists(probe, ec)) {
        const auto parent = probe.parent_path();
        if (parent == probe) {
            break;
        }
        probe = parent;
    }
    if (probe.empty()) {
        return std::nullopt;
    }
    ULARGE_INTEGER avail{};
    ULARGE_INTEGER total{};
    if (!GetDiskFreeSpaceExW(probe.c_str(), &avail, &total, nullptr)) {
        return std::nullopt;
    }
    return DiskSpaceInfo{
        .available_bytes = static_cast<std::uint64_t>(avail.QuadPart),
        .total_bytes = static_cast<std::uint64_t>(total.QuadPart),
    };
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
        return p / L"RDM";
    }
    return CurrentExeDirectory() / L"downloads";
}

} // namespace rdm
