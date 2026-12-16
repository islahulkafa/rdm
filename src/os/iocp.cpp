#include "os/iocp.hpp"

#include <algorithm>

namespace rdm {

namespace {
constexpr ULONG_PTR kKernelOpKey = 0;
constexpr ULONG_PTR kPostedOpKey = 1;
constexpr ULONG_PTR kShutdownKey = 2;
} // namespace

IoContext::~IoContext() noexcept {
    Stop();
}

Result<std::unique_ptr<IoContext>> IoContext::Create(std::size_t worker_count) {
    if (worker_count == 0) {
        const unsigned hw = std::thread::hardware_concurrency();
        worker_count = std::clamp<std::size_t>(hw / 2U, 2U, 4U);
    }

    HANDLE iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0,
                                         static_cast<DWORD>(worker_count));
    if (iocp == nullptr) {
        return MakeError(ErrorCode::InternalFault, "CreateIoCompletionPort failed",
                         static_cast<int>(GetLastError()));
    }

    auto ctx = std::unique_ptr<IoContext>(new IoContext(iocp));
    ctx->StartWorkers(worker_count);
    return ctx;
}

void IoContext::StartWorkers(std::size_t worker_count) {
    workers_.reserve(worker_count);
    for (std::size_t i = 0; i < worker_count; ++i) {
        workers_.emplace_back([this](std::stop_token) { WorkerLoop(); });
    }
    timer_thread_ = std::jthread([this](std::stop_token st) { TimerLoop(st); });
}

Result<bool> IoContext::Associate(HANDLE handle, bool try_skip_sync_completion) noexcept {
    if (iocp_ == nullptr) {
        return MakeError(ErrorCode::InvalidArgument, "IoContext is stopped");
    }
    if (CreateIoCompletionPort(handle, iocp_, kKernelOpKey, 0) == nullptr) {
        return MakeError(ErrorCode::IoError, "Failed to associate handle with IOCP",
                         static_cast<int>(GetLastError()));
    }
    bool skipped = false;
    if (try_skip_sync_completion) {
        if (SetFileCompletionNotificationModes(
                handle, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS | FILE_SKIP_SET_EVENT_ON_HANDLE)) {
            skipped = true;
        }
    }
    return skipped;
}

void IoContext::Post(IoOp* op, DWORD error, DWORD bytes_transferred) noexcept {
    if (op == nullptr || iocp_ == nullptr) {
        return;
    }
    op->posted_error = error;
    if (!PostQueuedCompletionStatus(iocp_, bytes_transferred, kPostedOpKey, &op->overlapped)) {
        op->owner_ref.reset();
    }
}

void IoContext::ScheduleAfter(std::chrono::milliseconds delay, IoOp* op) {
    if (op == nullptr || stopped_.load(std::memory_order_acquire)) {
        return;
    }
    const auto due = std::chrono::steady_clock::now() + std::max(delay, std::chrono::milliseconds(0));
    {
        std::scoped_lock lock(timer_mutex_);
        timers_.push(TimerEntry{.due = due, .seq = next_timer_seq_++, .op = op});
    }
    timer_cv_.notify_one();
}

void IoContext::Stop() noexcept {
    bool expected = false;
    if (!stopped_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    if (timer_thread_.joinable()) {
        timer_thread_.request_stop();
        timer_cv_.notify_all();
        timer_thread_.join();
    }

    {
        std::scoped_lock lock(timer_mutex_);
        while (!timers_.empty()) {
            auto entry = timers_.top();
            timers_.pop();
            if (entry.op != nullptr) {
                entry.op->owner_ref.reset();
            }
        }
    }

    if (iocp_ != nullptr) {
        for (std::size_t i = 0; i < workers_.size(); ++i) {
            PostQueuedCompletionStatus(iocp_, 0, kShutdownKey, nullptr);
        }
        for (auto& w : workers_) {
            if (w.joinable()) {
                w.join();
            }
        }
        workers_.clear();
        CloseHandle(iocp_);
        iocp_ = nullptr;
    }
}

void IoContext::WorkerLoop() {
    for (;;) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        LPOVERLAPPED ov = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(iocp_, &bytes, &key, &ov, INFINITE);
        const DWORD last_err = ok ? ERROR_SUCCESS : GetLastError();

        if (key == kShutdownKey) {
            return;
        }
        if (ov == nullptr) {
            if (!ok && last_err == ERROR_ABANDONED_WAIT_0) {
                return;
            }
            continue;
        }

        auto* op = reinterpret_cast<IoOp*>(ov);
        std::shared_ptr<void> owner_guard = std::move(op->owner_ref);
        if (op->cancelled.load(std::memory_order_acquire)) {
            continue;
        }
        const DWORD err = (key == kPostedOpKey) ? op->posted_error : last_err;
        if (op->complete != nullptr) {
            op->complete(op, err, bytes);
        }
    }
}

void IoContext::TimerLoop(std::stop_token stop) {
    std::unique_lock lock(timer_mutex_);
    while (!stop.stop_requested()) {
        if (timers_.empty()) {
            timer_cv_.wait(lock, stop, [this] { return !timers_.empty(); });
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        if (timers_.top().due <= now) {
            TimerEntry entry = timers_.top();
            timers_.pop();
            lock.unlock();
            if (entry.op != nullptr) {
                if (entry.op->cancelled.load(std::memory_order_acquire)) {
                    entry.op->owner_ref.reset();
                } else {
                    Post(entry.op, ERROR_SUCCESS, 0);
                }
            }
            lock.lock();
        } else {
            const auto next_due = timers_.top().due;
            timer_cv_.wait_until(lock, stop, next_due, [this, next_due] {
                return !timers_.empty() && timers_.top().due < next_due;
            });
        }
    }
}

} // namespace rdm
