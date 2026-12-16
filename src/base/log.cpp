#include "base/log.hpp"

#include <utility>

namespace rdm {

Logger::Logger(std::size_t capacity) : entries_(capacity) {}

void Logger::SetMinLevel(LogLevel level) noexcept {
    std::scoped_lock lock(mutex_);
    min_level_ = level;
}

void Logger::SetSink(Sink sink) {
    std::scoped_lock lock(mutex_);
    sink_ = std::move(sink);
}

void Logger::Log(LogLevel level, std::string_view category, std::string message) {
    LogEntry entry{
        .timestamp = std::chrono::system_clock::now(),
        .level = level,
        .category = std::string(category),
        .message = std::move(message),
    };
    Sink sink_copy;
    {
        std::scoped_lock lock(mutex_);
        if (static_cast<std::uint8_t>(level) < static_cast<std::uint8_t>(min_level_)) {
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

void Logger::Clear() {
    std::scoped_lock lock(mutex_);
    entries_.Clear();
}

Logger& GlobalLogger() noexcept {
    static Logger instance;
    return instance;
}

} // namespace rdm
