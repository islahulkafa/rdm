#include "host/native_messaging.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <system_error>

#include "base/json.hpp"
#include "base/utf.hpp"
#include "base/version.hpp"
#include "os/paths.hpp"

namespace rdm {
namespace {

[[nodiscard]] bool StartsWithHttpCI(std::string_view sv) noexcept {
    auto match = [sv](std::string_view p) noexcept {
        if (sv.size() < p.size()) {
            return false;
        }
        for (std::size_t i = 0; i < p.size(); ++i) {
            const char ch = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
            if (ch != p[i]) {
                return false;
            }
        }
        return true;
    };
    return match("http://") || match("https://");
}

[[nodiscard]] Result<void> WriteFileAtomic(const std::filesystem::path& path,
                                           std::string_view content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const std::filesystem::path tmp(path.wstring() + L".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return MakeError(ErrorCode::IoError, "Unable to open manifest file for writing");
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out.good()) {
            return MakeError(ErrorCode::IoError, "Failed to write manifest file");
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return MakeError(ErrorCode::IoError, "Failed to replace manifest file");
    }
    return {};
}

[[nodiscard]] bool WriteHkcuSz(const wchar_t* subkey, std::wstring_view value) noexcept {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const std::wstring terminated(value);
    const DWORD bytes = static_cast<DWORD>((terminated.size() + 1U) * sizeof(wchar_t));
    const LSTATUS st = RegSetValueExW(key, nullptr, 0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(terminated.c_str()), bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

} // namespace

Result<std::string> ReadNativeMessage(std::istream& in) {
    std::array<std::uint8_t, 4> hdr{};
    in.read(reinterpret_cast<char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
    if (!in.good() || in.gcount() != 4) {
        return MakeError(ErrorCode::IoError, "EOF or incomplete native message header");
    }
    auto len_res = DecodeLengthPrefixedLength(hdr);
    if (!len_res) {
        return std::unexpected(len_res.error());
    }
    std::string payload(*len_res, '\0');
    in.read(payload.data(), static_cast<std::streamsize>(*len_res));
    if (!in.good() || static_cast<std::uint32_t>(in.gcount()) != *len_res) {
        return MakeError(ErrorCode::IoError, "Truncated native message payload");
    }
    return payload;
}

Result<void> WriteNativeMessage(std::ostream& out, std::string_view json) {
    auto frame_res = EncodeLengthPrefixedFrame(json);
    if (!frame_res) {
        return std::unexpected(frame_res.error());
    }
    out.write(frame_res->data(), static_cast<std::streamsize>(frame_res->size()));
    out.flush();
    if (!out.good()) {
        return MakeError(ErrorCode::IoError, "Failed writing native message");
    }
    return {};
}

Result<PipeCommand> ParseNativeHostRequest(std::string_view json) {
    auto parsed = JsonValue::Parse(json);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (!parsed->IsObject()) {
        return MakeError(ErrorCode::ParseError, "Native host request must be a JSON object");
    }
    if (const auto* act = parsed->Find("action"); act != nullptr && act->IsString()) {
        const std::string& action = act->AsString();
        if (action == "ping") {
            PipeCommand cmd;
            cmd.kind = PipeCommand::Kind::Ping;
            return cmd;
        }
        if (action == "show") {
            PipeCommand cmd;
            cmd.kind = PipeCommand::Kind::Show;
            return cmd;
        }
        if (action == "batch") {
            const auto* bt = parsed->Find("batch_text");
            if (bt == nullptr || !bt->IsString() || bt->AsString().empty()) {
                return MakeError(ErrorCode::InvalidArgument,
                                 "Batch request requires non-empty batch_text");
            }
            PipeCommand cmd;
            cmd.kind = PipeCommand::Kind::Batch;
            cmd.batch_text = bt->AsString();
            return cmd;
        }
        if (action != "add") {
            return MakeError(ErrorCode::InvalidArgument, "Unknown native host action: " + action);
        }
    }
    const auto* url_v = parsed->Find("url");
    if (url_v == nullptr || !url_v->IsString() || !StartsWithHttpCI(url_v->AsString())) {
        return MakeError(ErrorCode::InvalidArgument, "Request requires valid http(s) url");
    }

    PipeCommand cmd;
    cmd.kind = PipeCommand::Kind::Add;
    cmd.url = url_v->AsString();
    auto read_opt = [&](std::string_view key, std::string& dst) {
        if (const auto* v = parsed->Find(key); v != nullptr && v->IsString()) {
            dst = v->AsString();
        }
    };
    read_opt("filename", cmd.filename);
    read_opt("referer", cmd.referer);
    read_opt("cookies", cmd.cookies);
    read_opt("user_agent", cmd.user_agent);
    if (cmd.user_agent.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid browser User-Agent");
    }
    cmd.browser_capture = true;
    read_opt("category", cmd.category);
    read_opt("save_dir", cmd.save_dir);
    if (const auto* v = parsed->Find("auto_start"); v != nullptr && v->IsBool()) {
        cmd.auto_start = v->AsBool(true);
    }
    return cmd;
}

bool ProcessNativeMessageOnce(std::istream& in, std::ostream& out,
                              const std::wstring& pipe_name) {
    const auto msg = ReadNativeMessage(in);
    if (!msg) {
        return false;
    }

    auto make_err = [](std::string_view m) {
        JsonObject obj;
        obj["ok"] = JsonValue(false);
        obj["error"] = JsonValue(std::string(m));
        return JsonValue(std::move(obj)).Dump();
    };

    const auto cmd_res = ParseNativeHostRequest(*msg);
    if (!cmd_res) {
        (void)WriteNativeMessage(out, make_err(cmd_res.error().message));
        return true;
    }

    if (cmd_res->kind == PipeCommand::Kind::Ping) {
        auto ping_res = PipeClient::Send(pipe_name, *cmd_res, 200);
        if (!ping_res) {
            const std::wstring alt_pipe = DefaultPipeName(!IsPortableMode());
            if (alt_pipe != pipe_name) {
                ping_res = PipeClient::Send(alt_pipe, *cmd_res, 200);
            }
        }
        JsonObject reply;
        reply["ok"] = JsonValue(true);
        reply["app_running"] = JsonValue(ping_res.has_value());
        reply["version"] = JsonValue(std::string(CoreVersion()));
        (void)WriteNativeMessage(out, JsonValue(std::move(reply)).Dump());
        return true;
    }

    auto send_res = PipeClient::Send(pipe_name, *cmd_res, 500);
    if (!send_res) {
        const std::wstring alt_pipe = DefaultPipeName(!IsPortableMode());
        if (alt_pipe != pipe_name) {
            send_res = PipeClient::Send(alt_pipe, *cmd_res, 300);
        }
    }
    if (!send_res) {
        const auto rdm_exe = CurrentExeDirectory() / L"rdm.exe";
        if (std::filesystem::exists(rdm_exe)) {
            std::wstring cmdline = L"\"" + rdm_exe.wstring() + L"\"";
            if (cmd_res->kind != PipeCommand::Kind::Show) {
                cmdline += L" --minimized";
            }
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, 0, nullptr,
                               nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                for (int attempt = 0; attempt < 20; ++attempt) {
                    Sleep(150);
                    send_res = PipeClient::Send(pipe_name, *cmd_res, 300);
                    if (send_res) {
                        break;
                    }
                }
            }
        }
    }
    if (!send_res) {
        (void)WriteNativeMessage(out, make_err(send_res.error().message));
        return true;
    }

    (void)WriteNativeMessage(out, R"({"ok":true})");
    return true;
}

std::string BuildChromeNativeHostManifest(const std::filesystem::path& host_exe,
                                          std::string_view extension_id) {
    JsonObject obj;
    obj["name"] = JsonValue(std::string(kNativeHostName));
    obj["description"] = JsonValue("Rapid Download Manager Native Messaging Host");
    obj["path"] = JsonValue(WideToUtf8(host_exe.wstring()).value_or("rdm_host.exe"));
    obj["type"] = JsonValue("stdio");
    JsonArray origins;
    origins.emplace_back("chrome-extension://" + std::string(extension_id) + "/");
    obj["allowed_origins"] = JsonValue(std::move(origins));
    return JsonValue(std::move(obj)).Dump(2);
}

std::string BuildFirefoxNativeHostManifest(const std::filesystem::path& host_exe,
                                           std::string_view addon_id) {
    JsonObject obj;
    obj["name"] = JsonValue(std::string(kNativeHostName));
    obj["description"] = JsonValue("Rapid Download Manager Native Messaging Host");
    obj["path"] = JsonValue(WideToUtf8(host_exe.wstring()).value_or("rdm_host.exe"));
    obj["type"] = JsonValue("stdio");
    JsonArray exts;
    exts.emplace_back(std::string(addon_id));
    obj["allowed_extensions"] = JsonValue(std::move(exts));
    return JsonValue(std::move(obj)).Dump(2);
}

Result<void> RegisterBrowserMessagingHosts(const std::filesystem::path& manifest_dir,
                                           const std::filesystem::path& host_exe,
                                           std::string_view chrome_extension_id,
                                           std::string_view firefox_addon_id) {
    const auto chrome_path = manifest_dir / "com.rdm.host.chrome.json";
    const auto firefox_path = manifest_dir / "com.rdm.host.firefox.json";

    if (auto r = WriteFileAtomic(chrome_path,
                                 BuildChromeNativeHostManifest(host_exe, chrome_extension_id));
        !r) {
        return r;
    }
    if (auto r = WriteFileAtomic(firefox_path,
                                 BuildFirefoxNativeHostManifest(host_exe, firefox_addon_id));
        !r) {
        return r;
    }

    const std::wstring chrome_w = chrome_path.wstring();
    const std::wstring firefox_w = firefox_path.wstring();

    bool ok = true;
    ok &= WriteHkcuSz(L"Software\\Google\\Chrome\\NativeMessagingHosts\\com.rdm.host", chrome_w);
    ok &= WriteHkcuSz(L"Software\\Microsoft\\Edge\\NativeMessagingHosts\\com.rdm.host", chrome_w);
    ok &= WriteHkcuSz(L"Software\\BraveSoftware\\Brave-Browser\\NativeMessagingHosts\\com.rdm.host",
                      chrome_w);
    ok &= WriteHkcuSz(L"Software\\Chromium\\NativeMessagingHosts\\com.rdm.host", chrome_w);
    ok &= WriteHkcuSz(L"Software\\Vivaldi\\NativeMessagingHosts\\com.rdm.host", chrome_w);
    ok &= WriteHkcuSz(L"Software\\Mozilla\\NativeMessagingHosts\\com.rdm.host", firefox_w);

    if (!ok) {
        return MakeError(ErrorCode::IoError, "Failed to write HKCU native messaging registry keys");
    }
    return {};
}

} // namespace rdm
