#include "engine/library_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <fstream>
#include <unordered_set>

#include "base/json.hpp"
#include "base/log.hpp"
#include "base/utf.hpp"
#include "engine/file_naming.hpp"
#include "os/dpapi.hpp"

namespace rdm {

namespace {

constexpr std::string_view kCookiePurpose{"rdm.download.cookies"};

std::vector<DownloadId> ParseQueueOrder(const JsonValue& root) {
    const auto* order = root.Find("queue_order");
    if (order == nullptr || !order->IsArray()) {
        return {};
    }

    std::vector<DownloadId> ids;
    std::unordered_set<DownloadId> seen;
    for (const auto& value : order->AsArray()) {
        if (!value.IsInt() || value.AsInt() <= 0) {
            continue;
        }
        const auto id = static_cast<DownloadId>(value.AsInt());
        if (seen.insert(id).second) {
            ids.push_back(id);
        }
    }
    return ids;
}

Result<void> WriteAtomic(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    const auto ext_tmp = ToExtendedLengthPath(tmp);
    const auto ext_dst = ToExtendedLengthPath(path);

    HANDLE h = CreateFileW(ext_tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "Failed to open library tmp file",
                         static_cast<int>(GetLastError()));
    }
    std::size_t off = 0;
    while (off < content.size()) {
        DWORD written = 0;
        if (!WriteFile(h, content.data() + off, static_cast<DWORD>(content.size() - off), &written,
                       nullptr)) {
            const DWORD err = GetLastError();
            CloseHandle(h);
            return MakeError(ErrorCode::IoError, "Failed writing library tmp file",
                             static_cast<int>(err));
        }
        off += written;
    }
    FlushFileBuffers(h);
    CloseHandle(h);

    if (std::filesystem::exists(path, ec)) {
        if (!ReplaceFileW(ext_dst.c_str(), ext_tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS,
                          nullptr, nullptr)) {
            if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                return MakeError(ErrorCode::IoError, "Failed replacing downloads.json",
                                 static_cast<int>(GetLastError()));
            }
        }
    } else {
        if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return MakeError(ErrorCode::IoError, "Failed moving downloads.json",
                             static_cast<int>(GetLastError()));
        }
    }
    return {};
}

} // namespace

Result<void> SaveLibraryAtomic(const std::filesystem::path& path,
                               const std::vector<DownloadRecord>& records,
                               std::span<const DownloadId> queue_order) {
    JsonObject root;
    root["version"] = std::int64_t{1};
    JsonArray arr;
    for (const auto& r : records) {
        JsonObject o;
        o["id"] = static_cast<std::int64_t>(r.id);
        o["url"] = r.url;
        JsonArray m;
        for (const auto& mir : r.mirrors) {
            m.emplace_back(mir);
        }
        o["mirrors"] = std::move(m);
        o["filename"] = r.filename;
        o["category"] = r.category;
        o["save_dir"] = WideToUtf8(r.save_dir.wstring()).value_or(std::string{});
        o["part_path"] = WideToUtf8(r.part_path.wstring()).value_or(std::string{});
        o["final_path"] = WideToUtf8(r.final_path.wstring()).value_or(std::string{});
        o["state"] = static_cast<std::int64_t>(r.state);
        o["priority"] = static_cast<std::int64_t>(r.priority);
        if (r.total_size.has_value()) {
            o["total_size"] = static_cast<std::int64_t>(*r.total_size);
        } else {
            o["total_size"] = nullptr;
        }
        o["downloaded_bytes"] = static_cast<std::int64_t>(r.downloaded_bytes);
        o["max_connections"] = static_cast<std::int64_t>(r.max_connections);
        o["speed_limit_bps"] = static_cast<std::int64_t>(r.speed_limit_bps);
        o["checksum"] = r.checksum;
        o["referer"] = r.referer;
        if (!r.user_agent.empty()) {
            o["user_agent"] = r.user_agent;
        }
        auto protected_cookies = ProtectSecretString(r.cookies, kCookiePurpose);
        if (!protected_cookies) {
            return std::unexpected(protected_cookies.error());
        }
        o["cookies"] = std::move(*protected_cookies);
        o["added_at"] = r.added_at_epoch_sec;
        o["completed_at"] = r.completed_at_epoch_sec;
        o["last_try"] = r.last_try_epoch_sec;
        o["error_message"] = r.error_message;
        arr.emplace_back(std::move(o));
    }
    root["items"] = std::move(arr);
    JsonArray order;
    order.reserve(queue_order.size());
    for (const auto id : queue_order) {
        if (id != 0) {
            order.emplace_back(static_cast<std::int64_t>(id));
        }
    }
    if (!order.empty()) {
        root["queue_order"] = std::move(order);
    }
    return WriteAtomic(path, JsonValue(std::move(root)).Dump(2));
}

Result<std::vector<DownloadRecord>> LoadLibrary(const std::filesystem::path& path) {
    auto loaded = LoadLibraryWithQueue(path);
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    return std::move(loaded->records);
}

Result<LoadedLibrary> LoadLibraryWithQueue(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return LoadedLibrary{};
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return MakeError(ErrorCode::IoError, "Failed to open downloads.json");
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    auto parsed = JsonValue::Parse(raw);
    if (!parsed.has_value() || !parsed->IsObject()) {
        std::filesystem::path bak = path;
        bak += L".bak";
        std::filesystem::copy_file(path, bak, std::filesystem::copy_options::overwrite_existing, ec);
        return MakeError(ErrorCode::ParseError, "Corrupt downloads.json; backed up to .bak");
    }

    LoadedLibrary out{.records = {}, .queue_order = ParseQueueOrder(*parsed)};

    const auto* items = parsed->Find("items");
    if (items == nullptr || !items->IsArray()) {
        return out;
    }
    for (const auto& el : items->AsArray()) {
        if (!el.IsObject()) {
            continue;
        }
        DownloadRecord r;
        if (const auto* v = el.Find("id"); v != nullptr && v->IsInt()) {
            r.id = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v->AsInt()));
        }
        if (const auto* v = el.Find("url"); v != nullptr && v->IsString()) {
            r.url = v->AsString();
        }
        if (const auto* v = el.Find("mirrors"); v != nullptr && v->IsArray()) {
            for (const auto& m : v->AsArray()) {
                if (m.IsString()) {
                    r.mirrors.push_back(m.AsString());
                }
            }
        }
        if (const auto* v = el.Find("filename"); v != nullptr && v->IsString()) {
            r.filename = v->AsString();
        }
        if (const auto* v = el.Find("category"); v != nullptr && v->IsString()) {
            r.category = v->AsString();
        }
        if (const auto* v = el.Find("save_dir"); v != nullptr && v->IsString()) {
            if (auto w = Utf8ToWide(v->AsString()); w.has_value()) {
                r.save_dir = std::filesystem::path(*w);
            }
        }
        if (const auto* v = el.Find("part_path"); v != nullptr && v->IsString()) {
            if (auto w = Utf8ToWide(v->AsString()); w.has_value()) {
                r.part_path = std::filesystem::path(*w);
            }
        }
        if (const auto* v = el.Find("final_path"); v != nullptr && v->IsString()) {
            if (auto w = Utf8ToWide(v->AsString()); w.has_value()) {
                r.final_path = std::filesystem::path(*w);
            }
        }
        if (const auto* v = el.Find("state"); v != nullptr && v->IsInt()) {
            const auto st = static_cast<TaskState>(std::clamp<std::int64_t>(v->AsInt(), 0, 7));
            // Active states on disk become Paused on cold reload until user/queue resumes.
            r.state = (st == TaskState::Downloading || st == TaskState::Starting ||
                       st == TaskState::Verifying)
                          ? TaskState::Paused
                          : st;
        }
        if (const auto* v = el.Find("priority"); v != nullptr && v->IsInt()) {
            r.priority =
                static_cast<DownloadPriority>(std::clamp<std::int64_t>(v->AsInt(), 0, 2));
        }
        if (const auto* v = el.Find("total_size"); v != nullptr && v->IsInt()) {
            r.total_size = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v->AsInt()));
        }
        if (const auto* v = el.Find("downloaded_bytes"); v != nullptr && v->IsInt()) {
            r.downloaded_bytes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v->AsInt()));
        }
        if (const auto* v = el.Find("max_connections"); v != nullptr && v->IsInt()) {
            r.max_connections =
                static_cast<std::uint32_t>(std::clamp<std::int64_t>(v->AsInt(), 1, 32));
        }
        if (const auto* v = el.Find("speed_limit_bps"); v != nullptr && v->IsInt()) {
            r.speed_limit_bps = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v->AsInt()));
        }
        if (const auto* v = el.Find("checksum"); v != nullptr && v->IsString()) {
            r.checksum = v->AsString();
        }
        if (const auto* v = el.Find("referer"); v != nullptr && v->IsString()) {
            r.referer = v->AsString();
        }
        if (const auto* v = el.Find("user_agent"); v != nullptr && v->IsString() &&
            v->AsString().find_first_of("\r\n\0", 0, 3) == std::string::npos) {
            r.user_agent = v->AsString();
        }
        if (const auto* v = el.Find("cookies"); v != nullptr && v->IsString()) {
            auto cookies = UnprotectSecretString(v->AsString(), kCookiePurpose);
            if (cookies) {
                r.cookies = std::move(*cookies);
            } else {
                TryLog(LogLevel::Warn, "library", "Saved download cookies could not be loaded");
            }
        }
        if (const auto* v = el.Find("added_at"); v != nullptr && v->IsInt()) {
            r.added_at_epoch_sec = v->AsInt();
        }
        if (const auto* v = el.Find("completed_at"); v != nullptr && v->IsInt()) {
            r.completed_at_epoch_sec = v->AsInt();
        }
        if (const auto* v = el.Find("last_try"); v != nullptr && v->IsInt()) {
            r.last_try_epoch_sec = v->AsInt();
        }
        if (const auto* v = el.Find("error_message"); v != nullptr && v->IsString()) {
            r.error_message = v->AsString();
        }
        out.records.push_back(std::move(r));
    }
    return out;
}

} // namespace rdm
