#include "base/utf.hpp"
#include "host/native_messaging.hpp"
#include "os/paths.hpp"
#include "ui/windows/app.hpp"

#include <shellapi.h>
#include <string>
#include <vector>
#include <windows.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    rdm::AppStartupOptions opts;
    bool selftest = false;
    bool register_browser = false;
    std::string extension_id;

    for (int i = 1; i < argc; ++i) {
        const auto utf8 = rdm::WideToUtf8(argv[i]);
        if (!utf8) {
            continue;
        }
        if (*utf8 == "--portable") {
            opts.portable = true;
        } else if (*utf8 == "--minimized") {
            opts.start_minimized = true;
        } else if (*utf8 == "--selftest") {
            selftest = true;
        } else if (*utf8 == "--register-browser") {
            register_browser = true;
        } else if (*utf8 == "--extension-id" && i + 1 < argc) {
            if (const auto ext = rdm::WideToUtf8(argv[++i])) {
                extension_id = *ext;
            }
        } else if (utf8->rfind("http://", 0) == 0 || utf8->rfind("https://", 0) == 0) {
            opts.initial_url = *utf8;
        }
    }
    if (argv != nullptr) {
        LocalFree(argv);
    }

    if (register_browser) {
        const auto host_exe = rdm::CurrentExeDirectory() / L"rdm_host.exe";
        const std::string_view ext =
            extension_id.empty() ? rdm::kDefaultChromeExtensionId : std::string_view(extension_id);
        const auto res =
            rdm::RegisterBrowserMessagingHosts(rdm::ResolveStateDirectory(), host_exe, ext);
        return res ? 0 : 1;
    }

    rdm::App app;
    if (selftest) {
        return app.RunSelfTest();
    }
    return app.Run(opts);
}
