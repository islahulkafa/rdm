#include "base/log.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <ranges>
#include <utility>

namespace rdm {
namespace {

constexpr std::string_view kRedacted = "<redacted>";
constexpr std::array<std::string_view, 4> kHeaders{
    "cookie",
    "set-cookie",
    "authorization",
    "proxy-authorization",
};
constexpr std::array<std::string_view, 12> kKeys{
    "token",
    "key",
    "sig",
    "signature",
    "auth",
    "pass",
    "password",
    "secret",
    "expires",
    "x-amz-signature",
    "x-amz-credential",
    "x-amz-security-token",
};

constexpr char LowerAscii(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool EqualsAscii(std::string_view candidate, std::string_view lower) noexcept {
    return std::ranges::equal(candidate, lower, {}, LowerAscii);
}

constexpr bool IsKeyByte(char c) noexcept {
    const char lower = LowerAscii(c);
    return (lower >= 'a' && lower <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
           c == '%';
}

constexpr int HexDigit(char c) noexcept {
    const char lower = LowerAscii(c);
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
}

bool IsSensitiveKey(std::string_view key) noexcept {
    std::array<char, std::string_view{"x-amz-security-token"}.size()> decoded{};
    std::size_t size = 0;
    while (!key.empty()) {
        if (size == decoded.size()) {
            return false;
        }
        if (key.front() != '%') {
            decoded.at(size++) = LowerAscii(key.front());
            key.remove_prefix(1);
            continue;
        }
        if (key.size() < 3) {
            return false;
        }
        const int hi = HexDigit(key.at(1));
        const int lo = HexDigit(key.at(2));
        if (hi < 0 || lo < 0) {
            return false;
        }
        decoded.at(size++) = LowerAscii(static_cast<char>((hi * 16) + lo));
        key.remove_prefix(3);
    }
    return std::ranges::contains(kKeys, std::string_view(decoded.data(), size));
}

std::size_t UriValueEnd(std::string_view value) noexcept {
    constexpr std::string_view terminators = "&#\"' \t\r\n";
    if (value.starts_with('"') || value.starts_with('\'')) {
        // A quoted value may contain spaces or escaped quotes.
        const char quote = value.front();
        for (std::size_t i = 1; i < value.size(); ++i) {
            if (value.at(i) == '\\' && i + 1 < value.size()) {
                ++i;
            } else if (value.at(i) == quote) {
                return i + 1;
            }
        }
        return value.size();
    }
    const auto end = value.find_first_of(terminators);
    return std::min(end, value.size());
}

std::size_t UserInfoSize(std::string_view authority) noexcept {
    const auto authority_end = authority.find_first_of("/\\?#\"' \t\r\n");
    const auto user_info_end = authority.substr(0, authority_end).rfind('@');
    return user_info_end == std::string_view::npos ? 0 : user_info_end + 1;
}

bool IsSensitiveHeader(std::string_view key) noexcept {
    return std::ranges::any_of(kHeaders,
                               [key](std::string_view header) { return EqualsAscii(key, header); });
}

// Consumes a key and, when recognized, the secret value that follows it.
std::size_t AppendKey(std::string& output, std::string_view text, std::size_t key_end) {
    const auto key = text.substr(0, key_end);
    const auto rest = text.substr(key_end);
    const auto delimiter = rest.find_first_not_of(" \t");
    output += key;
    if (delimiter != std::string_view::npos && rest.at(delimiter) == ':' &&
        IsSensitiveHeader(key)) {
        // Drop the rest of the message, including possible folded/injected header lines.
        output += ": ";
        output += kRedacted;
        return text.size();
    }
    if (delimiter != std::string_view::npos && rest.at(delimiter) == '=' && IsSensitiveKey(key)) {
        const auto after_equals = rest.substr(delimiter + 1);
        const auto value_start =
            std::min(after_equals.find_first_not_of(" \t"), after_equals.size());
        output += '=';
        output += kRedacted;
        return key_end + delimiter + 1 + value_start +
               UriValueEnd(after_equals.substr(value_start));
    }
    if (EqualsAscii(key, "dpapi") && EqualsAscii(rest.substr(0, 4), ":v1:")) {
        const auto blob = rest.substr(4);
        output += rest.substr(0, 4);
        output += kRedacted;
        if (blob.starts_with(kRedacted)) {
            return key_end + 4 + kRedacted.size();
        }
        return key_end + 4 + std::min(blob.find_first_of("\"' ,;)]}\t\r\n"), blob.size());
    }
    if (rest.starts_with("://")) {
        const auto user_info_size = UserInfoSize(rest.substr(3));
        output += "://";
        if (user_info_size != 0) {
            output += kRedacted;
            output += '@';
        }
        return key_end + 3 + user_info_size;
    }
    return key_end;
}

std::string_view LevelName(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO";
    case LogLevel::Warn:
        return "WARN";
    case LogLevel::Error:
        return "ERROR";
    }
    return "UNKNOWN";
}

struct Tail {
    explicit Tail(std::size_t max_bytes) : remaining(max_bytes) {}

    bool Append(const LogEntry& entry, std::string_view category, std::string_view message) {
        if (category.size() > remaining || message.size() > remaining - category.size()) {
            return false;
        }
        const auto second = std::chrono::floor<std::chrono::seconds>(entry.timestamp);
        auto line = std::format("{:%F %T} [{}] [{}] {}\r\n", second, LevelName(entry.level),
                                category, message);
        if (line.size() > remaining) {
            return false;
        }
        remaining -= line.size();
        size += line.size();
        lines.push_back(std::move(line));
        return remaining != 0;
    }

    [[nodiscard]] std::string Join() const {
        std::string out;
        out.reserve(size);
        for (const auto& line : lines | std::views::reverse) {
            out += line;
        }
        return out;
    }

    std::size_t remaining;
    std::size_t size{0};
    std::vector<std::string> lines;
};

} // namespace

std::string RedactLogText(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    while (!input.empty()) {
        if (IsKeyByte(input.front())) {
            const auto key_end = std::ranges::find_if_not(input, IsKeyByte);
            input.remove_prefix(
                AppendKey(out, input, static_cast<std::size_t>(key_end - input.begin())));
            continue;
        }
        if (input.starts_with("\xe2\x80\xa8") || input.starts_with("\xe2\x80\xa9")) {
            out += ' ';
            input.remove_prefix(3);
            continue;
        }
        const auto byte = static_cast<unsigned char>(input.front());
        out += byte < 0x20 || byte == 0x7f ? ' ' : input.front();
        input.remove_prefix(1);
    }
    return out;
}

std::string FormatRedactedLogTail(std::span<const LogEntry> entries, std::size_t max_bytes) {
    Tail tail(max_bytes);
    if (max_bytes != 0) {
        for (const auto& entry : entries | std::views::reverse) {
            if (!tail.Append(entry, RedactLogText(entry.category), RedactLogText(entry.message))) {
                break;
            }
        }
    }
    return tail.Join();
}

Logger::Logger(std::size_t capacity) : entries_(capacity) {}

void Logger::SetMinLevel(LogLevel level) noexcept {
    std::scoped_lock lock(mutex_);
    min_level_ = level;
}

void Logger::SetSink(Sink sink) {
    std::scoped_lock lock(mutex_);
    sink_ = std::move(sink);
}

void Logger::Log(LogLevel level, std::string_view category, std::string_view message) {
    LogEntry entry{
        .timestamp = std::chrono::system_clock::now(),
        .level = level,
        .category = RedactLogText(category),
        .message = RedactLogText(message),
    };
    Sink sink_copy;
    {
        std::scoped_lock lock(mutex_);
        if (level < min_level_) {
            return;
        }
        entries_.Push(entry);
        sink_copy = sink_;
    }
    if (sink_copy) {
        sink_copy(entry);
    }
}

std::vector<LogEntry> Logger::Recent() const {
    std::scoped_lock lock(mutex_);
    return entries_.Snapshot();
}

std::string Logger::RedactedTail(std::size_t max_bytes) const {
    Tail tail(max_bytes);
    if (max_bytes != 0) {
        std::scoped_lock lock(mutex_);
        entries_.VisitNewestWhile([&tail](const LogEntry& entry) {
            return tail.Append(entry, entry.category, entry.message);
        });
    }
    return tail.Join();
}

void Logger::Clear() {
    std::scoped_lock lock(mutex_);
    entries_.Clear();
}

Logger& GlobalLogger() {
    static Logger instance;
    return instance;
}

} // namespace rdm
