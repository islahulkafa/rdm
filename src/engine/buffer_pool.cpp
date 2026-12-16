#include "engine/buffer_pool.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <utility>

namespace rdm {

BufferPool::Block::~Block() noexcept {
    Release();
}

BufferPool::Block::Block(Block&& other) noexcept
    : pool_(std::exchange(other.pool_, nullptr)),
      data_(std::exchange(other.data_, nullptr)),
      capacity_(std::exchange(other.capacity_, 0)) {}

BufferPool::Block& BufferPool::Block::operator=(Block&& other) noexcept {
    if (this != &other) {
        Release();
        pool_ = std::exchange(other.pool_, nullptr);
        data_ = std::exchange(other.data_, nullptr);
        capacity_ = std::exchange(other.capacity_, 0);
    }
    return *this;
}

void BufferPool::Block::Release() noexcept {
    if (pool_ != nullptr && data_ != nullptr) {
        pool_->ReturnBlock(data_);
    }
    pool_ = nullptr;
    data_ = nullptr;
    capacity_ = 0;
}

BufferPool::BufferPool(std::size_t max_total_bytes, std::size_t block_size)
    : max_total_bytes_(std::max(max_total_bytes, block_size)), block_size_(block_size) {}

BufferPool::~BufferPool() noexcept {
    std::scoped_lock lock(mutex_);
    for (std::byte* p : all_allocations_) {
        VirtualFree(p, 0, MEM_RELEASE);
    }
    all_allocations_.clear();
    free_list_.clear();
    waiters_.clear();
}

BufferPool::Block BufferPool::TryAcquire() {
    std::scoped_lock lock(mutex_);
    if (!free_list_.empty()) {
        std::byte* ptr = free_list_.back();
        free_list_.pop_back();
        ++in_use_count_;
        return Block(this, ptr, block_size_);
    }
    if ((all_allocations_.size() + 1U) * block_size_ > max_total_bytes_) {
        return Block{};
    }
    auto* raw = static_cast<std::byte*>(
        VirtualAlloc(nullptr, block_size_, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (raw == nullptr) {
        return Block{};
    }
    all_allocations_.push_back(raw);
    ++in_use_count_;
    return Block(this, raw, block_size_);
}

void BufferPool::NotifyWhenAvailable(std::function<void()> cb) {
    bool immediate = false;
    {
        std::scoped_lock lock(mutex_);
        if (!free_list_.empty() ||
            (all_allocations_.size() + 1U) * block_size_ <= max_total_bytes_) {
            immediate = true;
        } else if (cb) {
            waiters_.push_back(std::move(cb));
        }
    }
    if (immediate && cb) {
        cb();
    }
}

void BufferPool::ReturnBlock(std::byte* ptr) noexcept {
    std::vector<std::function<void()>> to_wake;
    {
        std::scoped_lock lock(mutex_);
        free_list_.push_back(ptr);
        if (in_use_count_ > 0) {
            --in_use_count_;
        }
        to_wake.swap(waiters_);
    }
    for (auto& cb : to_wake) {
        if (cb) {
            cb();
        }
    }
}

std::size_t BufferPool::AllocatedBytes() const noexcept {
    std::scoped_lock lock(mutex_);
    return all_allocations_.size() * block_size_;
}

std::size_t BufferPool::InUseBytes() const noexcept {
    std::scoped_lock lock(mutex_);
    return in_use_count_ * block_size_;
}

} // namespace rdm
