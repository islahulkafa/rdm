#include "os/pipe.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <thread>
#include <vector>

#include "base/json.hpp"
#include "base/utf.hpp"

namespace rdm {
namespace {

bool WriteExactHandle(HANDLE h, const char* data, std::size_t size) noexcept {
    std::size_t sent = 0;
    while (sent < size) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size - sent, 65536U));
        DWORD written = 0;
        if (!WriteFile(h, data + sent, chunk, &written, nullptr) || written == 0U) {
            return false;
        }
        sent += written;
    }
    return true;
}

bool ReadExactHandle(HANDLE h, char* dst, std::size_t size) noexcept {
    std::size_t got = 0;
    while (got < size) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size - got, 65536U));
        DWORD read = 0;
        if (!ReadFile(h, dst + got, chunk, &read, nullptr) || read == 0U) {
            return false;
        }
        got += read;
    }
    return true;
}

bool ReadOverlappedOrStop(HANDLE pipe, HANDLE io_event, HANDLE stop_event, void* dst,
                          DWORD size) noexcept {
    char* out = static_cast<char*>(dst);
    DWORD got = 0;
    while (got < size) {
        ResetEvent(io_event);
        OVERLAPPED ov{};
        ov.hEvent = io_event;
        DWORD chunk = 0;
        if (!ReadFile(pipe, out + got, size - got, &chunk, &ov)) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            HANDLE waits[2]{io_event, stop_event};
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &chunk, FALSE)) {
                return false;
            }
        }
        if (chunk == 0U) {
            return false;
        }
        got += chunk;
    }
    return true;
}

bool WriteOverlappedOrStop(HANDLE pipe, HANDLE io_event, HANDLE stop_event, const void* src,
                           DWORD size) noexcept {
    const char* data = static_cast<const char*>(src);
    DWORD sent = 0;
    while (sent < size) {
        ResetEvent(io_event);
        OVERLAPPED ov{};
        ov.hEvent = io_event;
        DWORD chunk = 0;
        if (!WriteFile(pipe, data + sent, size - sent, &chunk, &ov)) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            HANDLE waits[2]{io_event, stop_event};
            const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
            if (w != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &chunk, FALSE)) {
                return false;
            }
        }
        if (chunk == 0U) {
            return false;
        }
        sent += chunk;
    }
    return true;
}

[[nodiscard]] bool StartsWithHttpCI(std::string_view sv) noexcept {
    auto match = [sv](std::string_view p) noexcept {
        if (sv.size() < p.size()) {
            return false;
        }
        for (std::size_t i = 0; i < p.size(); ++i) {
            const char ch = sv[i];
            const char lo = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
            if (lo != p[i]) {
                return false;
            }
        }
        return true;
    };
    return match("http://") || match("https://");
}

} // namespace

Result<std::string> EncodeLengthPrefixedFrame(std::string_view payload) {
    if (payload.empty() || payload.size() > kMaxPipeFrameBytes) {
        return MakeError(ErrorCode::InvalidArgument, "Pipe frame size out of bounds");
    }
    const std::uint32_t len = static_cast<std::uint32_t>(payload.size());
    std::string out(4U + payload.size(), '\0');
    out[0] = static_cast<char>(len & 0xFFU);
    out[1] = static_cast<char>((len >> 8U) & 0xFFU);
    out[2] = static_cast<char>((len >> 16U) & 0xFFU);
    out[3] = static_cast<char>((len >> 24U) & 0xFFU);
    std::memcpy(out.data() + 4U, payload.data(), payload.size());
    return out;
}

Result<std::uint32_t> DecodeLengthPrefixedLength(std::span<const std::uint8_t, 4> header) {
    const std::uint32_t len =
        static_cast<std::uint32_t>(header[0]) |
        (static_cast<std::uint32_t>(header[1]) << 8U) |
        (static_cast<std::uint32_t>(header[2]) << 16U) |
        (static_cast<std::uint32_t>(header[3]) << 24U);
    if (len == 0U || len > kMaxPipeFrameBytes) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid pipe frame length");
    }
    return len;
}

std::string EncodePipeCommandJson(const PipeCommand& cmd) {
    JsonObject obj;
    switch (cmd.kind) {
    case PipeCommand::Kind::Add: obj["cmd"] = JsonValue("add"); break;
    case PipeCommand::Kind::Ping: obj["cmd"] = JsonValue("ping"); break;
    case PipeCommand::Kind::Batch:
        obj["cmd"] = JsonValue("batch");
        obj["batch_text"] = JsonValue(cmd.batch_text);
        break;
    case PipeCommand::Kind::Show:
    default: obj["cmd"] = JsonValue("show"); break;
    }
    if (cmd.kind == PipeCommand::Kind::Add) {
        obj["url"] = JsonValue(cmd.url);
        if (!cmd.filename.empty()) {
            obj["filename"] = JsonValue(cmd.filename);
        }
        if (!cmd.referer.empty()) {
            obj["referer"] = JsonValue(cmd.referer);
        }
        if (!cmd.user_agent.empty()) {
            obj["user_agent"] = JsonValue(cmd.user_agent);
        }
        if (cmd.browser_capture) {
            obj["browser_capture"] = JsonValue(true);
        }
        if (!cmd.cookies.empty()) {
            obj["cookies"] = JsonValue(cmd.cookies);
        }
        if (!cmd.category.empty()) {
            obj["category"] = JsonValue(cmd.category);
        }
        if (!cmd.save_dir.empty()) {
            obj["save_dir"] = JsonValue(cmd.save_dir);
        }
        obj["auto_start"] = JsonValue(cmd.auto_start);
    }
    return JsonValue(std::move(obj)).Dump();
}

Result<PipeCommand> DecodePipeCommandJson(std::string_view json) {
    auto parsed = JsonValue::Parse(json);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (!parsed->IsObject()) {
        return MakeError(ErrorCode::ParseError, "Pipe command JSON must be an object");
    }
    const auto* cmd_val = parsed->Find("cmd");
    if (cmd_val == nullptr || !cmd_val->IsString()) {
        return MakeError(ErrorCode::ParseError, "Missing cmd string in pipe command");
    }
    const std::string& kind_str = cmd_val->AsString();
    PipeCommand out;
    if (kind_str == "show") {
        out.kind = PipeCommand::Kind::Show;
        return out;
    }
    if (kind_str == "ping") {
        out.kind = PipeCommand::Kind::Ping;
        return out;
    }
    if (kind_str == "batch") {
        const auto* bt = parsed->Find("batch_text");
        if (bt == nullptr || !bt->IsString() || bt->AsString().empty()) {
            return MakeError(ErrorCode::InvalidArgument,
                             "Pipe batch command requires non-empty batch_text");
        }
        out.kind = PipeCommand::Kind::Batch;
        out.batch_text = bt->AsString();
        return out;
    }
    if (kind_str != "add") {
        return MakeError(ErrorCode::InvalidArgument, "Unknown pipe command: " + kind_str);
    }

    out.kind = PipeCommand::Kind::Add;
    const auto* url_val = parsed->Find("url");
    if (url_val == nullptr || !url_val->IsString() || !StartsWithHttpCI(url_val->AsString())) {
        return MakeError(ErrorCode::InvalidArgument, "Pipe add command requires valid http(s) url");
    }
    out.url = url_val->AsString();

    auto read_opt = [&](std::string_view key, std::string& dst) {
        if (const auto* v = parsed->Find(key); v != nullptr && v->IsString()) {
            dst = v->AsString();
        }
    };
    read_opt("filename", out.filename);
    read_opt("referer", out.referer);
    read_opt("cookies", out.cookies);
    read_opt("user_agent", out.user_agent);
    if (out.user_agent.find_first_of("\r\n\0", 0, 3) != std::string::npos) {
        return MakeError(ErrorCode::InvalidArgument, "Invalid browser User-Agent");
    }
    if (const auto* v = parsed->Find("browser_capture"); v != nullptr && v->IsBool()) {
        out.browser_capture = v->AsBool(false);
    }
    read_opt("category", out.category);
    read_opt("save_dir", out.save_dir);
    if (const auto* v = parsed->Find("auto_start"); v != nullptr && v->IsBool()) {
        out.auto_start = v->AsBool(true);
    }
    return out;
}

Result<std::string> CurrentUserSidString() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return MakeError(ErrorCode::IoError, "OpenProcessToken failed");
    }

    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0U) {
        CloseHandle(token);
        return MakeError(ErrorCode::IoError, "GetTokenInformation size query failed");
    }
    std::vector<BYTE> buf(needed);
    if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
        CloseHandle(token);
        return MakeError(ErrorCode::IoError, "GetTokenInformation failed");
    }
    CloseHandle(token);

    const auto* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
    LPWSTR sid_wstr = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sid_wstr) || sid_wstr == nullptr) {
        return MakeError(ErrorCode::IoError, "ConvertSidToStringSidW failed");
    }
    const auto utf8 = WideToUtf8(sid_wstr);
    LocalFree(sid_wstr);
    return utf8;
}

std::wstring BuildUserRestrictedPipeSddl(std::string_view user_sid) {
    const std::wstring wsid = Utf8ToWide(user_sid).value_or(L"SY");
    return L"D:P(A;;GA;;;" + wsid + L")";
}

std::wstring DefaultPipeName(bool portable) {
    const std::string sid = CurrentUserSidString().value_or("local");
    const std::wstring wsid = Utf8ToWide(sid).value_or(L"local");
    std::wstring name = L"\\\\.\\pipe\\rdm-" + wsid;
    if (portable) {
        name += L"-portable";
    }
    return name;
}

std::wstring DefaultSingleInstanceMutexName(bool portable) {
    const std::string sid = CurrentUserSidString().value_or("local");
    const std::wstring wsid = Utf8ToWide(sid).value_or(L"local");
    std::wstring name = L"Local\\RdmSingleInstance-" + wsid;
    if (portable) {
        name += L"-portable";
    }
    return name;
}

SingleInstanceMutex::~SingleInstanceMutex() noexcept { Release(); }

Result<bool> SingleInstanceMutex::Acquire(const std::wstring& name) {
    Release();
    HANDLE h = CreateMutexW(nullptr, FALSE, name.c_str());
    if (h == nullptr) {
        return MakeError(ErrorCode::IoError, "CreateMutexW failed");
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return false;
    }
    handle_ = h;
    return true;
}

void SingleInstanceMutex::Release() noexcept {
    if (handle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

struct PipeServer::Impl {
    std::wstring pipe_name;
    CommandHandler handler;
    HANDLE pipe{INVALID_HANDLE_VALUE};
    HANDLE stop_event{nullptr};
    HANDLE io_event{nullptr};
    std::thread worker;

    ~Impl() noexcept { Stop(); }

    void Stop() noexcept {
        if (stop_event != nullptr) {
            SetEvent(stop_event);
        }
        if (worker.joinable()) {
            worker.join();
        }
        if (pipe != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
        }
        if (io_event != nullptr) {
            CloseHandle(io_event);
            io_event = nullptr;
        }
        if (stop_event != nullptr) {
            CloseHandle(stop_event);
            stop_event = nullptr;
        }
    }

    void RunLoop() {
        while (WaitForSingleObject(stop_event, 0) != WAIT_OBJECT_0) {
            ResetEvent(io_event);
            OVERLAPPED ov{};
            ov.hEvent = io_event;

            BOOL connected = ConnectNamedPipe(pipe, &ov);
            if (!connected) {
                const DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED) {
                    connected = TRUE;
                } else if (err == ERROR_IO_PENDING) {
                    HANDLE waits[2]{io_event, stop_event};
                    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                    if (w != WAIT_OBJECT_0) {
                        CancelIoEx(pipe, &ov);
                        break;
                    }
                    DWORD dummy = 0;
                    connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE);
                } else {
                    DisconnectNamedPipe(pipe);
                }
            }

            if (connected) {
                std::array<std::uint8_t, 4> hdr{};
                if (ReadOverlappedOrStop(pipe, io_event, stop_event, hdr.data(), 4)) {
                    const auto len_res = DecodeLengthPrefixedLength(hdr);
                    std::string reply = R"({"ok":false})";
                    if (len_res) {
                        std::string body(*len_res, '\0');
                        if (ReadOverlappedOrStop(pipe, io_event, stop_event, body.data(),
                                                 *len_res)) {
                            const auto cmd_res = DecodePipeCommandJson(body);
                            if (cmd_res) {
                                if (handler) {
                                    handler(*cmd_res);
                                }
                                reply = R"({"ok":true})";
                            }
                        }
                    }
                    if (const auto frame = EncodeLengthPrefixedFrame(reply)) {
                        (void)WriteOverlappedOrStop(pipe, io_event, stop_event, frame->data(),
                                                    static_cast<DWORD>(frame->size()));
                        FlushFileBuffers(pipe);
                    }
                }
                DisconnectNamedPipe(pipe);
            }
        }
    }
};

PipeServer::PipeServer() noexcept = default;

PipeServer::~PipeServer() noexcept { Stop(); }

Result<void> PipeServer::Start(std::wstring pipe_name, CommandHandler handler) {
    Stop();
    auto sid_res = CurrentUserSidString();
    if (!sid_res) {
        return std::unexpected(sid_res.error());
    }
    const std::wstring sddl = BuildUserRestrictedPipeSddl(*sid_res);

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd,
                                                             nullptr)) {
        return MakeError(ErrorCode::IoError,
                         "ConvertStringSecurityDescriptorToSecurityDescriptorW failed");
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    HANDLE pipe = CreateNamedPipeW(
        pipe_name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, &sa);
    LocalFree(sd);
    if (pipe == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "CreateNamedPipeW failed");
    }

    HANDLE stop_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE io_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_ev == nullptr || io_ev == nullptr) {
        if (stop_ev != nullptr) {
            CloseHandle(stop_ev);
        }
        if (io_ev != nullptr) {
            CloseHandle(io_ev);
        }
        CloseHandle(pipe);
        return MakeError(ErrorCode::IoError, "CreateEventW failed");
    }

    impl_ = std::make_unique<Impl>();
    impl_->pipe_name = std::move(pipe_name);
    impl_->handler = std::move(handler);
    impl_->pipe = pipe;
    impl_->stop_event = stop_ev;
    impl_->io_event = io_ev;
    impl_->worker = std::thread([p = impl_.get()]() { p->RunLoop(); });
    return {};
}

void PipeServer::Stop() noexcept { impl_.reset(); }

Result<void> PipeClient::Send(const std::wstring& pipe_name, const PipeCommand& cmd,
                              std::uint32_t timeout_ms) {
    const std::string json = EncodePipeCommandJson(cmd);
    auto frame_res = EncodeLengthPrefixedFrame(json);
    if (!frame_res) {
        return std::unexpected(frame_res.error());
    }

    HANDLE pipe = INVALID_HANDLE_VALUE;
    const auto deadline = GetTickCount64() + timeout_ms;
    while (true) {
        pipe = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        const DWORD err = GetLastError();
        if (err != ERROR_PIPE_BUSY) {
            return MakeError(ErrorCode::IoError, "Unable to connect to RDM named pipe");
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return MakeError(ErrorCode::Timeout, "Timed out waiting for RDM named pipe");
        }
        const DWORD rem = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 250ULL));
        (void)WaitNamedPipeW(pipe_name.c_str(), rem);
    }

    if (!WriteExactHandle(pipe, frame_res->data(), frame_res->size())) {
        CloseHandle(pipe);
        return MakeError(ErrorCode::IoError, "Write to RDM named pipe failed");
    }

    std::array<std::uint8_t, 4> hdr{};
    if (!ReadExactHandle(pipe, reinterpret_cast<char*>(hdr.data()), hdr.size())) {
        CloseHandle(pipe);
        return MakeError(ErrorCode::IoError, "Read reply header from RDM pipe failed");
    }
    auto len_res = DecodeLengthPrefixedLength(hdr);
    if (!len_res) {
        CloseHandle(pipe);
        return std::unexpected(len_res.error());
    }
    std::string reply(*len_res, '\0');
    if (!ReadExactHandle(pipe, reply.data(), reply.size())) {
        CloseHandle(pipe);
        return MakeError(ErrorCode::IoError, "Read reply body from RDM pipe failed");
    }
    CloseHandle(pipe);

    auto parsed = JsonValue::Parse(reply);
    if (!parsed || !parsed->IsObject()) {
        return MakeError(ErrorCode::ParseError, "Invalid JSON reply from RDM pipe");
    }
    const auto* ok_val = parsed->Find("ok");
    if (ok_val == nullptr || !ok_val->AsBool(false)) {
        return MakeError(ErrorCode::IoError, "RDM instance rejected pipe command");
    }
    return {};
}

} // namespace rdm
