#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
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

class Logger {
public:
    using Sink = std::function<void(const LogEntry&)>;

    explicit Logger(std::size_t capacity = 2048);

    void SetMinLevel(LogLevel level) noexcept;
    void SetSink(Sink sink);

    void Log(LogLevel level, std::string_view category, std::string message);

    [[nodiscard]] std::vector<LogEntry> Recent() const;
    void Clear();

private:
    mutable std::mutex mutex_;
    LogLevel min_level_{LogLevel::Info};
    RingBuffer<LogEntry> entries_;
    Sink sink_;
};

[[nodiscard]] Logger& GlobalLogger() noexcept;

} // namespace rdm
