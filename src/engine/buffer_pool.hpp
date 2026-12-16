#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace rdm {

class BufferPool {
public:
    static constexpr std::size_t kDefaultBlockSize = 1024ULL * 1024ULL;
    static constexpr std::size_t kDefaultMaxTotalBytes = 256ULL * 1024ULL * 1024ULL;

    class Block {
    public:
        Block() noexcept = default;
        ~Block() noexcept;

        Block(const Block&) = delete;
        Block& operator=(const Block&) = delete;
        Block(Block&& other) noexcept;
        Block& operator=(Block&& other) noexcept;

        [[nodiscard]] bool Valid() const noexcept { return data_ != nullptr; }
        [[nodiscard]] std::byte* Data() noexcept { return data_; }
        [[nodiscard]] const std::byte* Data() const noexcept { return data_; }
        [[nodiscard]] std::size_t Capacity() const noexcept { return capacity_; }
        [[nodiscard]] std::span<std::byte> Span() noexcept { return {data_, capacity_}; }

        void Release() noexcept;

    private:
        friend class BufferPool;
        Block(BufferPool* pool, std::byte* data, std::size_t cap) noexcept
            : pool_(pool), data_(data), capacity_(cap) {}

        BufferPool* pool_{nullptr};
        std::byte* data_{nullptr};
        std::size_t capacity_{0};
    };

    explicit BufferPool(std::size_t max_total_bytes = kDefaultMaxTotalBytes,
                        std::size_t block_size = kDefaultBlockSize);
    ~BufferPool() noexcept;

    BufferPool(const BufferPool&) = delete;
    BufferPool& operator=(const BufferPool&) = delete;

    [[nodiscard]] Block TryAcquire();
    void NotifyWhenAvailable(std::function<void()> cb);

    [[nodiscard]] std::size_t BlockSize() const noexcept { return block_size_; }
    [[nodiscard]] std::size_t MaxTotalBytes() const noexcept { return max_total_bytes_; }
    [[nodiscard]] std::size_t AllocatedBytes() const noexcept;
    [[nodiscard]] std::size_t InUseBytes() const noexcept;

private:
    void ReturnBlock(std::byte* ptr) noexcept;

    std::size_t max_total_bytes_;
    std::size_t block_size_;
    mutable std::mutex mutex_;
    std::vector<std::byte*> free_list_;
    std::vector<std::byte*> all_allocations_;
    std::size_t in_use_count_{0};
    std::vector<std::function<void()>> waiters_;
};

} // namespace rdm
