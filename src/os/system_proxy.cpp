#include "os/system_proxy.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <charconv>

#include "base/utf.hpp"

namespace rdm {

namespace {

bool ParseProxyEntry(std::string_view list, ProxyMode& mode_out, std::string& host_out,
                     std::uint16_t& port_out) {
    // Handles forms like "http=127.0.0.1:8888;https=..." or "socks=host:1080" or "host:8080".
    std::size_t pos = 0;
    while (pos < list.size()) {
        const std::size_t sep = list.find_first_of("; ", pos);
        std::string_view item =
            sep == std::string_view::npos ? list.substr(pos) : list.substr(pos, sep - pos);
        pos = sep == std::string_view::npos ? list.size() : sep + 1;
        if (item.empty()) {
            continue;
        }
        ProxyMode mode = ProxyMode::Http;
        const std::size_t eq = item.find('=');
        if (eq != std::string_view::npos) {
            const std::string_view scheme = item.substr(0, eq);
            item = item.substr(eq + 1);
            if (scheme == "socks" || scheme == "socks5") {
                mode = ProxyMode::Socks5;
            } else if (scheme != "http" && scheme != "https") {
                continue;
            }
        }
        const std::size_t colon = item.rfind(':');
        if (colon == std::string_view::npos || colon == 0) {
            continue;
        }
        std::uint16_t port = 0;
        const auto p_sv = item.substr(colon + 1);
        const auto [ptr, ec] = std::from_chars(p_sv.data(), p_sv.data() + p_sv.size(), port);
        if (ec != std::errc{} || ptr != p_sv.data() + p_sv.size() || port == 0) {
            continue;
        }
        mode_out = mode;
        host_out = std::string(item.substr(0, colon));
        port_out = port;
        return true;
    }
    return false;
}

} // namespace

ResolvedProxy ResolveSystemProxyForUrl(std::string_view url) {
    ResolvedProxy result;
    const auto url_w = Utf8ToWide(url);
    if (!url_w.has_value()) {
        return result;
    }

    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie_cfg{};
    if (!WinHttpGetIEProxyConfigForCurrentUser(&ie_cfg)) {
        return result;
    }

    auto free_ie = [&]() noexcept {
        if (ie_cfg.lpszAutoConfigUrl != nullptr) {
            GlobalFree(ie_cfg.lpszAutoConfigUrl);
        }
        if (ie_cfg.lpszProxy != nullptr) {
            GlobalFree(ie_cfg.lpszProxy);
        }
        if (ie_cfg.lpszProxyBypass != nullptr) {
            GlobalFree(ie_cfg.lpszProxyBypass);
        }
    };

    if (ie_cfg.fAutoDetect || ie_cfg.lpszAutoConfigUrl != nullptr) {
        HINTERNET session = WinHttpOpen(L"RapidDownloadManager/0.0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (session != nullptr) {
            WINHTTP_AUTOPROXY_OPTIONS auto_opts{};
            if (ie_cfg.fAutoDetect) {
                auto_opts.dwFlags = WINHTTP_AUTOPROXY_AUTO_DETECT;
                auto_opts.dwAutoDetectFlags =
                    WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
            } else {
                auto_opts.dwFlags = WINHTTP_AUTOPROXY_CONFIG_URL;
                auto_opts.lpszAutoConfigUrl = ie_cfg.lpszAutoConfigUrl;
            }
            auto_opts.fAutoLogonIfChallenged = TRUE;

            WINHTTP_PROXY_INFO proxy_info{};
            if (WinHttpGetProxyForUrl(session, url_w->c_str(), &auto_opts, &proxy_info)) {
                if (proxy_info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY &&
                    proxy_info.lpszProxy != nullptr) {
                    if (auto p_utf8 = WideToUtf8(proxy_info.lpszProxy); p_utf8.has_value()) {
                        ParseProxyEntry(*p_utf8, result.effective_mode, result.host, result.port);
                    }
                }
                if (proxy_info.lpszProxy != nullptr) {
                    GlobalFree(proxy_info.lpszProxy);
                }
                if (proxy_info.lpszProxyBypass != nullptr) {
                    GlobalFree(proxy_info.lpszProxyBypass);
                }
                WinHttpCloseHandle(session);
                free_ie();
                return result;
            }
            WinHttpCloseHandle(session);
        }
    }

    if (ie_cfg.lpszProxy != nullptr) {
        if (auto p_utf8 = WideToUtf8(ie_cfg.lpszProxy); p_utf8.has_value()) {
            ParseProxyEntry(*p_utf8, result.effective_mode, result.host, result.port);
        }
    }
    free_ie();
    return result;
}

} // namespace rdm
