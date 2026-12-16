#include "engine/file_naming.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>

#include "base/utf.hpp"

namespace rdm {

namespace {

bool IsReservedDosName(std::string_view stem) noexcept {
    static constexpr std::array<std::string_view, 22> kReserved = {
        "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
        "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    std::string upper;
    upper.reserve(stem.size());
    for (const char c : stem) {
        upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    return std::find(kReserved.begin(), kReserved.end(), upper) != kReserved.end();
}

} // namespace

std::string SanitizeFilename(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const unsigned char uc : raw) {
        if (uc < 0x20U || uc == '<' || uc == '>' || uc == ':' || uc == '"' || uc == '/' ||
            uc == '\\' || uc == '|' || uc == '?' || uc == '*') {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(uc));
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty()) {
        return "download";
    }
    const std::size_t dot = out.find('.');
    const std::string_view stem =
        (dot == std::string::npos) ? std::string_view(out) : std::string_view(out).substr(0, dot);
    if (IsReservedDosName(stem)) {
        out.insert(out.begin(), '_');
    }
    if (out.size() > 200U) {
        out.resize(200U);
    }
    return out;
}

std::filesystem::path ResolveUniquePath(const std::filesystem::path& directory,
                                        std::string_view filename) {
    const std::string clean = SanitizeFilename(filename);
    const std::wstring wclean = Utf8ToWide(clean).value_or(L"download");
    std::filesystem::path candidate = directory / std::filesystem::path(wclean);
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec)) {
        return candidate;
    }

    const std::filesystem::path base_name(wclean);
    const std::string stem = WideToUtf8(base_name.stem().wstring()).value_or("download");
    const std::string ext = WideToUtf8(base_name.extension().wstring()).value_or("");

    for (int i = 1; i < 100000; ++i) {
        const std::string numbered = std::format("{} ({}){}", stem, i, ext);
        const std::wstring wnumbered = Utf8ToWide(numbered).value_or(L"download");
        candidate = directory / std::filesystem::path(wnumbered);
        if (!std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return candidate;
}

std::filesystem::path ToExtendedLengthPath(const std::filesystem::path& path) {
    const std::wstring w = path.lexically_normal().wstring();
    if (w.rfind(LR"(\\?\)", 0) == 0) {
        return path;
    }
    if (w.rfind(LR"(\\)", 0) == 0 && w.size() > 2) {
        return std::filesystem::path(LR"(\\?\UNC\)" + w.substr(2));
    }
    if (w.size() >= 2 && w[1] == L':') {
        return std::filesystem::path(LR"(\\?\)" + w);
    }
    return path;
}

} // namespace rdm
