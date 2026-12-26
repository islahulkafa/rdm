#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/ring_buffer.hpp"

namespace rdm {

enum class LogLevel : std::uint8_t { Trace = 0, Debug = 1, Info = 2, Warn = 3, Error = 4 };

struct LogEntry {
    std::chrono::system_clock::time_point timestamp;
    LogLevel level{LogLevel::Info};
    std::string category;
    std::string message;
};

[[nodiscard]] std::string RedactLogText(std::string_view input);
// Entries are oldest first; only the newest contiguous suffix of complete lines is kept.
[[nodiscard]] std::string FormatRedactedLogTail(std::span<const LogEntry> entries,
                                                std::size_t max_bytes = 16384U);

class Logger {
public:
    using Sink = std::function<void(const LogEntry&)>;

    explicit Logger(std::size_t capacity = 2048);

    void SetMinLevel(LogLevel level) noexcept;
    void SetSink(Sink sink);

    void Log(LogLevel level, std::string_view category, std::string_view message);

    [[nodiscard]] std::vector<LogEntry> Recent() const;
    [[nodiscard]] std::string RedactedTail(std::size_t max_bytes = 16384U) const;
    void Clear();

private:
    mutable std::mutex mutex_;
    LogLevel min_level_{LogLevel::Info};
    RingBuffer<LogEntry> entries_;
    Sink sink_;
};

[[nodiscard]] Logger& GlobalLogger();

template <typename... Args>
void TryLog(LogLevel level, std::string_view category, std::format_string<Args...> message,
            Args&&... args) noexcept {
    try {
        GlobalLogger().Log(level, category, std::format(message, std::forward<Args>(args)...));
    } catch (...) {
        // A logging or sink failure must not interrupt the operation being logged.
    }
}

} // namespace rdm
