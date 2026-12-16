#include "base/utf.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <limits>

namespace rdm {

Result<std::wstring> Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return std::wstring{};
    }
    if (utf8.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return MakeError(ErrorCode::OutOfRange, "UTF-8 string exceeds int length");
    }
    const int src_len = static_cast<int>(utf8.size());
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), src_len,
                                           nullptr, 0);
    if (needed <= 0) {
        return MakeError(ErrorCode::ParseError, "Invalid UTF-8 byte sequence",
                         static_cast<int>(GetLastError()));
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), src_len,
                                            out.data(), needed);
    if (written != needed) {
        return MakeError(ErrorCode::ParseError, "UTF-8 conversion failed",
                         static_cast<int>(GetLastError()));
    }
    return out;
}

Result<std::string> WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return std::string{};
    }
    if (wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return MakeError(ErrorCode::OutOfRange, "Wide string exceeds int length");
    }
    const int src_len = static_cast<int>(wide.size());
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), src_len,
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return MakeError(ErrorCode::ParseError, "Invalid UTF-16 code unit sequence",
                         static_cast<int>(GetLastError()));
    }
    std::string out(static_cast<std::size_t>(needed), '\0');
    const int written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), src_len,
                                            out.data(), needed, nullptr, nullptr);
    if (written != needed) {
        return MakeError(ErrorCode::ParseError, "UTF-16 conversion failed",
                         static_cast<int>(GetLastError()));
    }
    return out;
}

} // namespace rdm
