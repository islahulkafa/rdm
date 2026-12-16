#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

#include "base/result.hpp"

namespace rdm {

struct IoOp {
    OVERLAPPED overlapped{};
    void (*complete)(IoOp* op, DWORD error, DWORD bytes_transferred){nullptr};
    void* user_data{nullptr};
    std::shared_ptr<void> owner_ref;
    DWORD posted_error{0};
    std::atomic<bool> cancelled{false};

    void ResetOverlapped() noexcept {
        overlapped = OVERLAPPED{};
        posted_error = 0;
        cancelled.store(false, std::memory_order_relaxed);
    }
};

class IoContext {
public:
    ~IoContext() noexcept;

    IoContext(const IoContext&) = delete;
    IoContext& operator=(const IoContext&) = delete;
    IoContext(IoContext&&) = delete;
    IoContext& operator=(IoContext&&) = delete;

    [[nodiscard]] static Result<std::unique_ptr<IoContext>> Create(std::size_t worker_count = 0);

    [[nodiscard]] Result<bool> Associate(HANDLE handle, bool try_skip_sync_completion) noexcept;
    void Post(IoOp* op, DWORD error = 0, DWORD bytes_transferred = 0) noexcept;
    void ScheduleAfter(std::chrono::milliseconds delay, IoOp* op);

    void Stop() noexcept;
    [[nodiscard]] HANDLE NativeHandle() const noexcept { return iocp_; }

private:
    explicit IoContext(HANDLE iocp) noexcept : iocp_(iocp) {}

    struct TimerEntry {
        std::chrono::steady_clock::time_point due;
        std::uint64_t seq{0};
        IoOp* op{nullptr};

        bool operator>(const TimerEntry& other) const noexcept {
            if (due != other.due) {
                return due > other.due;
            }
            return seq > other.seq;
        }
    };

    void StartWorkers(std::size_t worker_count);
    void WorkerLoop();
    void TimerLoop(std::stop_token stop);

    HANDLE iocp_{nullptr};
    std::atomic<bool> stopped_{false};
    std::vector<std::jthread> workers_;

    std::mutex timer_mutex_;
    std::condition_variable_any timer_cv_;
    std::priority_queue<TimerEntry, std::vector<TimerEntry>, std::greater<>> timers_;
    std::uint64_t next_timer_seq_{1};
    std::jthread timer_thread_;
};

} // namespace rdm
