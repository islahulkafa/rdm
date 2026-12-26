#pragma once

#include <cstddef>
#include <utility>
#include <vector>

namespace rdm {

template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(std::size_t capacity) : buffer_(capacity) {}

    void Push(T value) {
        if (buffer_.empty()) {
            return;
        }
        buffer_[head_] = std::move(value);
        head_ = (head_ + 1) % buffer_.size();
        if (size_ < buffer_.size()) {
            ++size_;
        }
    }

    void Clear() noexcept {
        head_ = 0;
        size_ = 0;
    }

    [[nodiscard]] bool Empty() const noexcept { return size_ == 0; }
    [[nodiscard]] std::size_t Size() const noexcept { return size_; }
    [[nodiscard]] std::size_t Capacity() const noexcept { return buffer_.size(); }

    template <typename Visitor> void VisitNewestWhile(Visitor&& visit) const {
        std::size_t index = head_;
        for (std::size_t remaining = size_; remaining > 0; --remaining) {
            index = index == 0 ? buffer_.size() - 1 : index - 1;
            if (!visit(buffer_[index])) {
                break;
            }
        }
    }

    [[nodiscard]] std::vector<T> Snapshot() const {
        std::vector<T> out;
        out.reserve(size_);
        if (size_ == 0) {
            return out;
        }
        const std::size_t start = (head_ + buffer_.size() - size_) % buffer_.size();
        for (std::size_t i = 0; i < size_; ++i) {
            out.push_back(buffer_[(start + i) % buffer_.size()]);
        }
        return out;
    }

private:
    std::vector<T> buffer_;
    std::size_t head_{0};
    std::size_t size_{0};
};

} // namespace rdm
