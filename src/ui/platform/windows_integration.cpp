#include "ui/platform/windows_integration.hpp"

#include "base/utf.hpp"

#include <windows.h>
#include <cstring>
#include <shellapi.h>
#include <shlobj.h>
#include <string_view>

namespace rdm {
namespace {

constexpr wchar_t kPersonalizeSubkey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"RapidDownloadManager";

[[nodiscard]] std::wstring ReadHkcuString(const wchar_t* subkey, const wchar_t* value_name) {
    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS q1 =
        RegGetValueW(HKEY_CURRENT_USER, subkey, value_name, RRF_RT_REG_SZ, &type, nullptr, &bytes);
    if (q1 != ERROR_SUCCESS || bytes < sizeof(wchar_t)) {
        return {};
    }
    std::wstring out(bytes / sizeof(wchar_t), L'\0');
    const LSTATUS q2 = RegGetValueW(HKEY_CURRENT_USER, subkey, value_name, RRF_RT_REG_SZ, &type,
                                    out.data(), &bytes);
    if (q2 != ERROR_SUCCESS) {
        return {};
    }
    while (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    return out;
}

[[nodiscard]] bool WriteHkcuString(const wchar_t* subkey, const wchar_t* value_name,
                                   std::wstring_view value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, subkey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((value.size() + 1U) * sizeof(wchar_t));
    const std::wstring terminated(value);
    const LSTATUS st = RegSetValueExW(key, value_name, 0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(terminated.c_str()), bytes);
    RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

[[nodiscard]] std::wstring LoginCommand(bool portable, bool minimized) {
    const auto exe = CurrentExecutablePath();
    if (exe.empty()) {
        return {};
    }
    return L"\"" + exe + L"\"" + (portable ? L" --portable" : L"") +
           (minimized ? L" --minimized" : L"");
}

} // namespace

std::wstring CurrentExecutablePath() {
    std::wstring buf(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 || len >= buf.size()) {
        return {};
    }
    buf.resize(len);
    return buf;
}

std::wstring CurrentExecutableDir() {
    const auto path = CurrentExecutablePath();
    const auto pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring{} : path.substr(0, pos + 1U);
}

bool IsAutoStartEnabled(bool portable) noexcept {
    const auto value = ReadHkcuString(kRunKey, kRunValueName);
    return !value.empty() &&
           (value == LoginCommand(portable, false) || value == LoginCommand(portable, true));
}

bool SetAutoStartEnabled(bool enabled, bool minimized, bool portable) noexcept {
    if (!enabled) {
        return !IsAutoStartEnabled(portable) ||
               RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValueName) == ERROR_SUCCESS;
    }
    const auto command = LoginCommand(portable, minimized);
    return !command.empty() && command.size() <= 260U &&
           WriteHkcuString(kRunKey, kRunValueName, command);
}

bool SystemPrefersDarkTheme() noexcept {
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    const LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, kPersonalizeSubkey, L"AppsUseLightTheme",
                                    RRF_RT_REG_DWORD, nullptr, &value, &bytes);
    if (st != ERROR_SUCCESS) {
        return true;
    }
    return value == 0U;
}

void SetSystemSleepInhibited(bool inhibit) noexcept {
    const EXECUTION_STATE flags = inhibit ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS;
    (void)SetThreadExecutionState(flags);
}

bool ExecuteSystemPowerAction(SystemPowerAction action) noexcept {
    if (action == SystemPowerAction::Sleep || action == SystemPowerAction::Hibernate) {
        HMODULE mod = LoadLibraryW(L"PowrProf.dll");
        if (mod == nullptr) {
            return false;
        }
        FARPROC proc = GetProcAddress(mod, "SetSuspendState");
        if (proc == nullptr) {
            FreeLibrary(mod);
            return false;
        }
        using SetSuspendStateFn = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
        SetSuspendStateFn fn = nullptr;
        std::memcpy(&fn, &proc, sizeof(fn));
        const BOOLEAN hibernate = (action == SystemPowerAction::Hibernate) ? TRUE : FALSE;
        const BOOLEAN ok = fn(hibernate, FALSE, FALSE);
        FreeLibrary(mod);
        return ok != FALSE;
    }

    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        TOKEN_PRIVILEGES tp{};
        if (LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)) {
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
        }
        CloseHandle(token);
    }
    return InitiateSystemShutdownExW(nullptr, nullptr, 0, TRUE, FALSE, 0x00040000U) != FALSE;
}

bool ShellOpenFile(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }
    const auto wpath = path.wstring();
    const HINSTANCE res =
        ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(res) > 32;
}

bool ShellOpenWithDialog(HWND owner, const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }
    const auto wpath = path.wstring();
    OPENASINFO info{};
    info.pcszFile = wpath.c_str();
    info.pcszClass = nullptr;
    info.oaifInFlags = static_cast<OPEN_AS_INFO_FLAGS>(
        static_cast<unsigned>(OAIF_ALLOW_REGISTRATION) | static_cast<unsigned>(OAIF_EXEC));
    const HRESULT hr = SHOpenWithDialog(owner, &info);
    return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

bool ShellRevealInExplorer(const std::filesystem::path& path) noexcept {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return false;
    }
    const auto wpath = path.wstring();
    const std::wstring params = L"/select,\"" + wpath + L"\"";
    const HINSTANCE res =
        ShellExecuteW(nullptr, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<std::intptr_t>(res) > 32;
}

bool RunPostDownloadCommand(std::string_view executable, std::string_view args_template,
                            const std::filesystem::path& file_path) noexcept {
    if (executable.empty()) {
        return false;
    }
    const auto wexe_res = Utf8ToWide(executable);
    if (!wexe_res) {
        return false;
    }
    const std::wstring& wexe = *wexe_res;
    const std::wstring wfile = file_path.wstring();
    std::string args(args_template);
    const auto file_utf8_res = WideToUtf8(wfile);
    if (!file_utf8_res) {
        return false;
    }
    const std::string& file_utf8 = *file_utf8_res;
    const auto pos = args.find("{file}");
    if (pos != std::string::npos) {
        args.replace(pos, 6U, "\"" + file_utf8 + "\"");
    } else if (args.empty()) {
        args = "\"" + file_utf8 + "\"";
    } else {
        args += " \"" + file_utf8 + "\"";
    }
    const auto wargs_res = Utf8ToWide(args);
    if (!wargs_res) {
        return false;
    }
    std::wstring cmdline = L"\"" + wexe + L"\" " + *wargs_res;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace rdm
