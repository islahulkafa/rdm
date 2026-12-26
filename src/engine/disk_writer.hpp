#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "base/result.hpp"
#include "engine/buffer_pool.hpp"
#include "os/file_io.hpp"
#include "os/iocp.hpp"

namespace rdm {

class DiskWriter : public std::enable_shared_from_this<DiskWriter> {
public:
    static constexpr std::size_t kDefaultMaxOutstandingBytes = 32ULL * 1024ULL * 1024ULL;

    using DurableCallback = std::function<void(std::uint64_t offset, std::uint64_t length)>;
    using ErrorCallback = std::function<void(Error)>;

    [[nodiscard]] static Result<std::shared_ptr<DiskWriter>> Create(
        IoContext& ctx, BufferPool& pool, const std::filesystem::path& part_path, bool null_sink,
        DurableCallback on_durable, ErrorCallback on_error,
        std::size_t max_outstanding_bytes = kDefaultMaxOutstandingBytes);

    [[nodiscard]] Result<void> Preallocate(std::uint64_t total_size);

    // Enqueues data at `offset`. Returns false if backpressure limit is reached
    // (caller should pause reading until NotifyOnDrain callback fires).
    [[nodiscard]] bool Submit(std::uint64_t offset, std::span<const std::byte> data);
    void NotifyOnDrain(std::function<void()> cb);

    [[nodiscard]] Result<void> FlushAndWait();
    void Close() noexcept;
    [[nodiscard]] std::size_t OutstandingBytes() const noexcept;
    [[nodiscard]] std::size_t BlockSize() const noexcept { return pool_.BlockSize(); }

private:
    DiskWriter(IoContext& ctx, BufferPool& pool, std::shared_ptr<OverlappedFile> file,
               bool null_sink, DurableCallback on_durable, ErrorCallback on_error,
               std::size_t max_outstanding_bytes);

    void DispatchDrainWaiters(std::vector<std::function<void()>> waiters);

    IoContext& ctx_;
    BufferPool& pool_;
    std::shared_ptr<OverlappedFile> file_;
    bool null_sink_{false};
    DurableCallback on_durable_;
    ErrorCallback on_error_;
    std::size_t max_outstanding_bytes_;

    mutable std::mutex mutex_;
    std::size_t outstanding_bytes_{0};
    std::size_t pending_writes_{0};
    std::condition_variable drain_cv_;
    std::vector<std::function<void()>> drain_waiters_;
};

} // namespace rdm
