#include "engine/disk_writer.hpp"

#include <algorithm>
#include <cstring>
#include <format>

namespace rdm {

DiskWriter::DiskWriter(IoContext& ctx, BufferPool& pool, std::shared_ptr<OverlappedFile> file,
                       bool null_sink, DurableCallback on_durable, ErrorCallback on_error,
                       std::size_t max_outstanding_bytes)
    : ctx_(ctx),
      pool_(pool),
      file_(std::move(file)),
      null_sink_(null_sink),
      on_durable_(std::move(on_durable)),
      on_error_(std::move(on_error)),
      max_outstanding_bytes_(max_outstanding_bytes) {}

Result<std::shared_ptr<DiskWriter>> DiskWriter::Create(
    IoContext& ctx, BufferPool& pool, const std::filesystem::path& part_path, bool null_sink,
    DurableCallback on_durable, ErrorCallback on_error, std::size_t max_outstanding_bytes) {
    std::shared_ptr<OverlappedFile> file;
    if (!null_sink) {
        auto f = OverlappedFile::OpenForWrite(ctx, part_path);
        if (!f.has_value()) {
            return std::unexpected(f.error());
        }
        file = std::move(*f);
    }
    return std::shared_ptr<DiskWriter>(new DiskWriter(
        ctx, pool, std::move(file), null_sink, std::move(on_durable), std::move(on_error),
        max_outstanding_bytes));
}

Result<void> DiskWriter::Preallocate(std::uint64_t total_size) {
    if (null_sink_ || !file_) {
        return {};
    }
    return file_->Preallocate(total_size);
}

bool DiskWriter::Submit(std::uint64_t offset, std::span<const std::byte> data) {
    if (data.empty()) {
        return true;
    }
    if (null_sink_) {
        if (on_durable_) {
            on_durable_(offset, data.size());
        }
        return true;
    }

    {
        std::scoped_lock lock(mutex_);
        if (outstanding_bytes_ + data.size() > max_outstanding_bytes_) {
            return false;
        }
    }

    std::size_t pos = 0;
    while (pos < data.size()) {
        const std::size_t chunk = std::min(pool_.BlockSize(), data.size() - pos);
        auto block = pool_.TryAcquire();
        if (!block.Valid()) {
            return pos > 0;
        }
        std::memcpy(block.Data(), data.data() + pos, chunk);
        const std::uint64_t write_off = offset + pos;

        {
            std::scoped_lock lock(mutex_);
            outstanding_bytes_ += chunk;
            ++pending_writes_;
        }

        auto shared_block = std::make_shared<BufferPool::Block>(std::move(block));
        auto self = shared_from_this();
        auto start = file_->AsyncWriteAt(
            write_off, std::span<const std::byte>(shared_block->Data(), chunk),
            [self, shared_block, write_off, chunk](DWORD err, DWORD written) mutable {
                shared_block->Release();
                std::vector<std::function<void()>> waiters;
                {
                    std::scoped_lock lock(self->mutex_);
                    self->outstanding_bytes_ =
                        self->outstanding_bytes_ >= chunk ? (self->outstanding_bytes_ - chunk) : 0;
                    if (self->pending_writes_ > 0) {
                        --self->pending_writes_;
                    }
                    waiters.swap(self->drain_waiters_);
                }
                self->drain_cv_.notify_all();
                if (err != 0 || written != chunk) {
                    if (self->on_error_) {
                        self->on_error_(MakeError(ErrorCode::IoError,
                                                  std::format("Overlapped write failed at {}",
                                                              write_off),
                                                  static_cast<int>(err))
                                            .error());
                    }
                } else if (self->on_durable_) {
                    self->on_durable_(write_off, chunk);
                }
                self->DispatchDrainWaiters(std::move(waiters));
            });

        if (!start.pending) {
            shared_block->Release();
            std::vector<std::function<void()>> waiters;
            {
                std::scoped_lock lock(mutex_);
                outstanding_bytes_ = outstanding_bytes_ >= chunk ? (outstanding_bytes_ - chunk) : 0;
                if (pending_writes_ > 0) {
                    --pending_writes_;
                }
                waiters.swap(drain_waiters_);
            }
            drain_cv_.notify_all();
            if (start.error != 0 || start.bytes != chunk) {
                if (on_error_) {
                    on_error_(MakeError(ErrorCode::IoError,
                                        std::format("Write failed at {}", write_off),
                                        static_cast<int>(start.error))
                                  .error());
                }
            } else if (on_durable_) {
                on_durable_(write_off, chunk);
            }
            DispatchDrainWaiters(std::move(waiters));
        }
        pos += chunk;
    }
    return true;
}

void DiskWriter::DispatchDrainWaiters(std::vector<std::function<void()>> waiters) {
    if (waiters.empty()) {
        return;
    }
    struct DrainBatch {
        IoOp op{};
        std::vector<std::function<void()>> callbacks;
    };
    auto batch = std::make_shared<DrainBatch>();
    batch->callbacks = std::move(waiters);
    batch->op.ResetOverlapped();
    batch->op.user_data = batch.get();
    batch->op.owner_ref = batch;
    batch->op.complete = [](IoOp* op, DWORD, DWORD) {
        auto* b = static_cast<DrainBatch*>(op->user_data);
        for (auto& cb : b->callbacks) {
            if (cb) {
                cb();
            }
        }
    };
    ctx_.Post(&batch->op);
}

void DiskWriter::NotifyOnDrain(std::function<void()> cb) {
    if (!cb) {
        return;
    }
    std::vector<std::function<void()>> immediate;
    {
        std::scoped_lock lock(mutex_);
        if (pending_writes_ == 0) {
            // Never run drain callbacks inline: callers re-enter FlushWorkerStaging().
            immediate.push_back(std::move(cb));
        } else {
            drain_waiters_.push_back(std::move(cb));
        }
    }
    if (!immediate.empty()) {
        DispatchDrainWaiters(std::move(immediate));
    }
}

Result<void> DiskWriter::FlushAndWait() {
    if (null_sink_ || !file_) {
        return {};
    }
    {
        std::unique_lock lock(mutex_);
        drain_cv_.wait(lock, [this] { return pending_writes_ == 0; });
    }
    return file_->Flush();
}

void DiskWriter::Close() noexcept {
    if (file_) {
        file_->Close();
    }
}

std::size_t DiskWriter::OutstandingBytes() const noexcept {
    std::scoped_lock lock(mutex_);
    return outstanding_bytes_;
}

} // namespace rdm
