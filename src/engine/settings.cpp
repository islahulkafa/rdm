#include "engine/settings.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <fstream>

#include "base/json.hpp"
#include "base/log.hpp"
#include "base/utf.hpp"
#include "engine/file_naming.hpp"
#include "os/dpapi.hpp"

namespace rdm {

namespace {

constexpr std::string_view kProxyPasswordPurpose{"rdm.proxy.password"};

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

Result<void> WriteTextFileAtomic(const std::filesystem::path& path, std::string_view content) {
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
        return MakeError(ErrorCode::IoError, "Failed to create atomic temp file",
                         static_cast<int>(GetLastError()));
    }
    std::size_t off = 0;
    while (off < content.size()) {
        DWORD written = 0;
        if (!WriteFile(h, content.data() + off, static_cast<DWORD>(content.size() - off), &written,
                       nullptr)) {
            const DWORD err = GetLastError();
            CloseHandle(h);
            return MakeError(ErrorCode::IoError, "Failed writing atomic temp file",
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
                return MakeError(ErrorCode::IoError, "Failed replacing target file",
                                 static_cast<int>(GetLastError()));
            }
        }
    } else {
        if (!MoveFileExW(ext_tmp.c_str(), ext_dst.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return MakeError(ErrorCode::IoError, "Failed moving target file",
                             static_cast<int>(GetLastError()));
        }
    }
    return {};
}

} // namespace

bool CategoryNamesEqual(std::string_view left, std::string_view right) {
    if (left == right) {
        return true;
    }
    if (left.empty() || right.empty()) {
        return false;
    }
    const auto left_wide = Utf8ToWide(left);
    const auto right_wide = Utf8ToWide(right);
    return left_wide && right_wide &&
           CompareStringOrdinal(left_wide->data(), static_cast<int>(left_wide->size()),
                                right_wide->data(), static_cast<int>(right_wide->size()), TRUE) ==
               CSTR_EQUAL;
}

AppSettings AppSettings::Defaults(const std::filesystem::path& base_download_dir) {
    AppSettings s;
    s.default_save_dir = base_download_dir;
    s.categories = {
        CategoryRule{"General", base_download_dir / "General", {}},
        CategoryRule{"Compressed",
                     base_download_dir / "Compressed",
                     {"zip", "rar", "7z", "tar", "gz", "bz2", "xz", "zst", "iso"}},
        CategoryRule{"Documents",
                     base_download_dir / "Documents",
                     {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "txt", "md", "csv"}},
        CategoryRule{"Music",
                     base_download_dir / "Music",
                     {"mp3", "flac", "wav", "aac", "ogg", "m4a", "opus"}},
        CategoryRule{"Programs",
                     base_download_dir / "Programs",
                     {"exe", "msi", "msix", "appx", "bat", "ps1"}},
        CategoryRule{"Video",
                     base_download_dir / "Video",
                     {"mp4", "mkv", "avi", "mov", "webm", "wmv", "m4v"}},
    };
    return s;
}

std::string AppSettings::CategorizeFilename(std::string_view filename) const {
    const std::string lower = ToLowerAscii(filename);
    const std::size_t dot = lower.rfind('.');
    if (dot == std::string::npos || dot + 1 >= lower.size()) {
        return "General";
    }
    const std::string_view ext = std::string_view(lower).substr(dot + 1);
    for (const auto& cat : categories) {
        for (const auto& rule_ext : cat.extensions) {
            if (ext == ToLowerAscii(rule_ext)) {
                return cat.name;
            }
        }
    }
    return "General";
}

std::filesystem::path AppSettings::SaveDirForCategory(std::string_view category) const {
    for (const auto& cat : categories) {
        if (CategoryNamesEqual(cat.name, category) && !cat.save_dir.empty()) {
            return cat.save_dir;
        }
    }
    return default_save_dir / "General";
}

Result<void> SaveSettingsAtomic(const std::filesystem::path& path, const AppSettings& settings) {
    JsonObject root;
    root["version"] = static_cast<std::int64_t>(settings.version);
    root["default_save_dir"] =
        WideToUtf8(settings.default_save_dir.wstring()).value_or(std::string{});
    root["max_concurrent_downloads"] =
        static_cast<std::int64_t>(settings.max_concurrent_downloads);
    root["default_connections_per_download"] =
        static_cast<std::int64_t>(settings.default_connections_per_download);
    root["global_speed_limit_bps"] = static_cast<std::int64_t>(settings.global_speed_limit_bps);
    root["theme_mode"] = static_cast<std::int64_t>(settings.theme_mode);
    root["clipboard_monitor"] = settings.clipboard_monitor;
    root["start_with_windows"] = settings.start_with_windows;
    root["close_to_tray"] = settings.close_to_tray;
    root["show_progress_windows"] = settings.show_progress_windows;
    root["check_revocation"] = settings.check_revocation;

    JsonObject proxy;
    proxy["mode"] = static_cast<std::int64_t>(settings.proxy.mode);
    proxy["host"] = settings.proxy.host;
    proxy["port"] = static_cast<std::int64_t>(settings.proxy.port);
    proxy["username"] = settings.proxy.username;
    auto protected_password = ProtectSecretString(settings.proxy.password, kProxyPasswordPurpose);
    if (!protected_password) {
        return std::unexpected(protected_password.error());
    }
    proxy["password"] = std::move(*protected_password);
    root["proxy"] = std::move(proxy);

    JsonObject sched;
    sched["enabled"] = settings.scheduler.enabled;
    sched["start_minute"] = static_cast<std::int64_t>(settings.scheduler.start_minute);
    sched["stop_minute"] = static_cast<std::int64_t>(settings.scheduler.stop_minute);
    sched["days_mask"] = static_cast<std::int64_t>(settings.scheduler.days_mask);
    sched["post_action"] = static_cast<std::int64_t>(settings.scheduler.post_action);
    sched["post_command"] = settings.scheduler.post_command;
    root["scheduler"] = std::move(sched);

    JsonArray cats;
    for (const auto& c : settings.categories) {
        JsonObject co;
        co["name"] = c.name;
        co["save_dir"] = WideToUtf8(c.save_dir.wstring()).value_or(std::string{});
        JsonArray exts;
        for (const auto& e : c.extensions) {
            exts.emplace_back(e);
        }
        co["extensions"] = std::move(exts);
        cats.emplace_back(std::move(co));
    }
    root["categories"] = std::move(cats);

    return WriteTextFileAtomic(path, JsonValue(std::move(root)).Dump(2));
}

Result<AppSettings> LoadSettings(const std::filesystem::path& path,
                                 const std::filesystem::path& default_download_dir) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return AppSettings::Defaults(default_download_dir);
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return MakeError(ErrorCode::IoError, "Failed to open settings file");
    }
    const std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto parsed = JsonValue::Parse(raw);
    if (!parsed.has_value() || !parsed->IsObject()) {
        std::filesystem::path bak = path;
        bak += L".bak";
        std::filesystem::copy_file(path, bak, std::filesystem::copy_options::overwrite_existing, ec);
        return MakeError(ErrorCode::ParseError, "Corrupt settings.json; backed up to .bak");
    }

    AppSettings out = AppSettings::Defaults(default_download_dir);
    if (const auto* v = parsed->Find("default_save_dir"); v != nullptr && v->IsString()) {
        if (auto w = Utf8ToWide(v->AsString()); w.has_value()) {
            out.default_save_dir = std::filesystem::path(*w);
        }
    }
    if (const auto* v = parsed->Find("max_concurrent_downloads"); v != nullptr && v->IsInt()) {
        out.max_concurrent_downloads =
            static_cast<std::uint32_t>(std::clamp<std::int64_t>(v->AsInt(), 1, 32));
    }
    if (const auto* v = parsed->Find("default_connections_per_download");
        v != nullptr && v->IsInt()) {
        out.default_connections_per_download =
            static_cast<std::uint32_t>(std::clamp<std::int64_t>(v->AsInt(), 1, 32));
    }
    if (const auto* v = parsed->Find("global_speed_limit_bps"); v != nullptr && v->IsInt()) {
        out.global_speed_limit_bps = static_cast<std::uint64_t>(std::max<std::int64_t>(0, v->AsInt()));
    }
    if (const auto* v = parsed->Find("theme_mode"); v != nullptr && v->IsInt()) {
        out.theme_mode = static_cast<ThemeMode>(std::clamp<std::int64_t>(v->AsInt(), 0, 2));
    }
    if (const auto* v = parsed->Find("clipboard_monitor"); v != nullptr && v->IsBool()) {
        out.clipboard_monitor = v->AsBool();
    }
    if (const auto* v = parsed->Find("start_with_windows"); v != nullptr && v->IsBool()) {
        out.start_with_windows = v->AsBool();
    }
    if (const auto* v = parsed->Find("close_to_tray"); v != nullptr && v->IsBool()) {
        out.close_to_tray = v->AsBool();
    }
    if (const auto* v = parsed->Find("show_progress_windows"); v != nullptr && v->IsBool()) {
        out.show_progress_windows = v->AsBool();
    }
    if (const auto* v = parsed->Find("check_revocation"); v != nullptr && v->IsBool()) {
        out.check_revocation = v->AsBool();
    }

    if (const auto* p = parsed->Find("proxy"); p != nullptr && p->IsObject()) {
        if (const auto* m = p->Find("mode"); m != nullptr && m->IsInt()) {
            out.proxy.mode = static_cast<ProxyMode>(std::clamp<std::int64_t>(m->AsInt(), 0, 3));
        }
        if (const auto* h = p->Find("host"); h != nullptr && h->IsString()) {
            out.proxy.host = h->AsString();
        }
        if (const auto* pt = p->Find("port"); pt != nullptr && pt->IsInt()) {
            out.proxy.port = static_cast<std::uint16_t>(std::clamp<std::int64_t>(pt->AsInt(), 0, 65535));
        }
        if (const auto* u = p->Find("username"); u != nullptr && u->IsString()) {
            out.proxy.username = u->AsString();
        }
        if (const auto* pw = p->Find("password"); pw != nullptr && pw->IsString()) {
            auto password = UnprotectSecretString(pw->AsString(), kProxyPasswordPurpose);
            if (password) {
                out.proxy.password = std::move(*password);
            } else {
                TryLog(LogLevel::Warn, "settings", "Saved proxy password could not be loaded");
            }
        }
    }

    if (const auto* sc = parsed->Find("scheduler"); sc != nullptr && sc->IsObject()) {
        if (const auto* en = sc->Find("enabled"); en != nullptr && en->IsBool()) {
            out.scheduler.enabled = en->AsBool();
        }
        if (const auto* sm = sc->Find("start_minute"); sm != nullptr && sm->IsInt()) {
            out.scheduler.start_minute =
                static_cast<std::uint16_t>(std::clamp<std::int64_t>(sm->AsInt(), 0, 1439));
        }
        if (const auto* em = sc->Find("stop_minute"); em != nullptr && em->IsInt()) {
            out.scheduler.stop_minute =
                static_cast<std::uint16_t>(std::clamp<std::int64_t>(em->AsInt(), 0, 1439));
        }
        if (const auto* dm = sc->Find("days_mask"); dm != nullptr && dm->IsInt()) {
            out.scheduler.days_mask = static_cast<std::uint8_t>(dm->AsInt() & 0x7F);
        }
        if (const auto* pa = sc->Find("post_action"); pa != nullptr && pa->IsInt()) {
            out.scheduler.post_action =
                static_cast<PostQueueAction>(std::clamp<std::int64_t>(pa->AsInt(), 0, 4));
        }
        if (const auto* pc = sc->Find("post_command"); pc != nullptr && pc->IsString()) {
            out.scheduler.post_command = pc->AsString();
        }
    }

    if (const auto* cats = parsed->Find("categories"); cats != nullptr && cats->IsArray()) {
        std::vector<CategoryRule> custom;
        for (const auto& item : cats->AsArray()) {
            if (!item.IsObject()) {
                continue;
            }
            CategoryRule rule;
            if (const auto* n = item.Find("name"); n != nullptr && n->IsString()) {
                rule.name = n->AsString();
            }
            if (const auto* sd = item.Find("save_dir"); sd != nullptr && sd->IsString()) {
                if (auto w = Utf8ToWide(sd->AsString()); w.has_value()) {
                    rule.save_dir = std::filesystem::path(*w);
                }
            }
            if (const auto* ex = item.Find("extensions"); ex != nullptr && ex->IsArray()) {
                for (const auto& e : ex->AsArray()) {
                    if (e.IsString()) {
                        rule.extensions.push_back(e.AsString());
                    }
                }
            }
            if (!rule.name.empty()) {
                custom.push_back(std::move(rule));
            }
        }
        if (!custom.empty()) {
            if (std::ranges::none_of(custom, [](const CategoryRule& rule) {
                    return CategoryNamesEqual(rule.name, "General");
                })) {
                custom.insert(custom.begin(), CategoryRule{.name = "General",
                                                           .save_dir = out.default_save_dir / "General",
                                                           .extensions = {},});
            }
            out.categories = std::move(custom);
        }
    }

    return out;
}

} // namespace rdm
