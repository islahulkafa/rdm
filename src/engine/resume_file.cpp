#include "engine/resume_file.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstring>
#include <vector>

#include "base/crc32.hpp"
#include "engine/file_naming.hpp"

namespace rdm {

namespace {

constexpr std::uint32_t kResumeMagic = 0x434D4452U; // "RDMC" little-endian
constexpr std::uint32_t kResumeVersion = 1U;

void AppendU8(std::vector<std::byte>& out, std::uint8_t v) {
    out.push_back(static_cast<std::byte>(v));
}

void AppendU32(std::vector<std::byte>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::byte>((v >> (i * 8)) & 0xFFU));
    }
}

void AppendU64(std::vector<std::byte>& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::byte>((v >> (i * 8)) & 0xFFU));
    }
}

void AppendString(std::vector<std::byte>& out, std::string_view s) {
    AppendU32(out, static_cast<std::uint32_t>(s.size()));
    const auto* p = reinterpret_cast<const std::byte*>(s.data());
    out.insert(out.end(), p, p + s.size());
}

bool ReadU8(std::span<const std::byte>& s, std::uint8_t& out) noexcept {
    if (s.empty()) {
        return false;
    }
    out = std::to_integer<std::uint8_t>(s[0]);
    s = s.subspan(1);
    return true;
}

bool ReadU32(std::span<const std::byte>& s, std::uint32_t& out) noexcept {
    if (s.size() < 4) {
        return false;
    }
    out = 0;
    for (int i = 0; i < 4; ++i) {
        out |= static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(s[static_cast<std::size_t>(i)]))
               << (i * 8);
    }
    s = s.subspan(4);
    return true;
}

bool ReadU64(std::span<const std::byte>& s, std::uint64_t& out) noexcept {
    if (s.size() < 8) {
        return false;
    }
    out = 0;
    for (int i = 0; i < 8; ++i) {
        out |= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(s[static_cast<std::size_t>(i)]))
               << (i * 8);
    }
    s = s.subspan(8);
    return true;
}

bool ReadString(std::span<const std::byte>& s, std::string& out) {
    std::uint32_t len = 0;
    if (!ReadU32(s, len) || len > 1024U * 1024U || s.size() < len) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(s.data()), len);
    s = s.subspan(len);
    return true;
}

} // namespace

Result<void> SaveResumeFileAtomic(const std::filesystem::path& ctl_path, const ResumeState& state) {
    std::vector<std::byte> buf;
    buf.reserve(256 + state.durable.Ranges().size() * 16U);

    AppendU32(buf, kResumeMagic);
    AppendU32(buf, kResumeVersion);
    AppendU64(buf, state.total_size);
    AppendU8(buf, state.has_total_size ? 1 : 0);
    AppendString(buf, state.etag);
    AppendString(buf, state.last_modified);
    AppendString(buf, state.final_url);
    AppendString(buf, state.original_url);
    const auto ranges = state.durable.Ranges();
    AppendU32(buf, static_cast<std::uint32_t>(ranges.size()));
    for (const auto& r : ranges) {
        AppendU64(buf, r.begin);
        AppendU64(buf, r.end);
    }
    const std::uint32_t crc = ComputeCrc32(buf);
    AppendU32(buf, crc);

    std::error_code ec;
    if (ctl_path.has_parent_path()) {
        std::filesystem::create_directories(ctl_path.parent_path(), ec);
    }

    std::filesystem::path tmp_path = ctl_path;
    tmp_path += L".tmp";
    const auto ext_tmp = ToExtendedLengthPath(tmp_path);
    const auto ext_dst = ToExtendedLengthPath(ctl_path);

    HANDLE h = CreateFileW(ext_tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "Failed to open resume tmp file",
                         static_cast<int>(GetLastError()));
    }

    std::size_t off = 0;
    while (off < buf.size()) {
        DWORD written = 0;
        if (!WriteFile(h, buf.data() + off, static_cast<DWORD>(buf.size() - off), &written,
                       nullptr)) {
            const DWORD err = GetLastError();
            CloseHandle(h);
            return MakeError(ErrorCode::IoError, "Failed writing resume tmp file",
                             static_cast<int>(err));
        }
        off += written;
    }
    FlushFileBuffers(h);
    CloseHandle(h);

    if (std::filesystem::exists(ctl_path, ec)) {
        if (!ReplaceFileW(ext_dst.c_str(), ext_tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS,
                          nullptr, nullptr)) {
            if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                return MakeError(ErrorCode::IoError, "Failed replacing resume ctl file",
                                 static_cast<int>(GetLastError()));
            }
        }
    } else {
        if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return MakeError(ErrorCode::IoError, "Failed moving resume ctl file",
                             static_cast<int>(GetLastError()));
        }
    }
    return {};
}

Result<ResumeState> LoadResumeFile(const std::filesystem::path& ctl_path) {
    const auto ext_path = ToExtendedLengthPath(ctl_path);
    HANDLE h = CreateFileW(ext_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return MakeError(err == ERROR_FILE_NOT_FOUND ? ErrorCode::NotFound : ErrorCode::IoError,
                         "Failed to open resume ctl file", static_cast<int>(err));
    }

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 24 || sz.QuadPart > 64LL * 1024LL * 1024LL) {
        CloseHandle(h);
        return MakeError(ErrorCode::ParseError, "Invalid resume file size");
    }

    std::vector<std::byte> buf(static_cast<std::size_t>(sz.QuadPart));
    DWORD read_bytes = 0;
    const BOOL ok = ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &read_bytes, nullptr);
    CloseHandle(h);
    if (!ok || read_bytes != buf.size()) {
        return MakeError(ErrorCode::IoError, "Failed reading resume ctl file");
    }

    const std::span<const std::byte> payload(buf.data(), buf.size() - 4);
    std::span<const std::byte> crc_span(buf.data() + buf.size() - 4, 4);
    std::uint32_t expected_crc = 0;
    if (!ReadU32(crc_span, expected_crc) || ComputeCrc32(payload) != expected_crc) {
        return MakeError(ErrorCode::ParseError, "Resume ctl CRC mismatch");
    }

    std::span<const std::byte> cur = payload;
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    if (!ReadU32(cur, magic) || magic != kResumeMagic || !ReadU32(cur, version) ||
        version != kResumeVersion) {
        return MakeError(ErrorCode::ParseError, "Unsupported resume ctl header");
    }

    ResumeState out;
    std::uint8_t has_total = 0;
    std::uint32_t range_count = 0;
    if (!ReadU64(cur, out.total_size) || !ReadU8(cur, has_total) ||
        !ReadString(cur, out.etag) || !ReadString(cur, out.last_modified) ||
        !ReadString(cur, out.final_url) || !ReadString(cur, out.original_url) ||
        !ReadU32(cur, range_count) || range_count > 1000000U) {
        return MakeError(ErrorCode::ParseError, "Truncated resume ctl metadata");
    }
    out.has_total_size = (has_total != 0);

    for (std::uint32_t i = 0; i < range_count; ++i) {
        std::uint64_t b = 0;
        std::uint64_t e = 0;
        if (!ReadU64(cur, b) || !ReadU64(cur, e) || b >= e) {
            return MakeError(ErrorCode::ParseError, "Invalid range in resume ctl");
        }
        out.durable.Insert(b, e);
    }
    if (!cur.empty()) {
        return MakeError(ErrorCode::ParseError, "Trailing bytes in resume ctl");
    }
    return out;
}

} // namespace rdm
