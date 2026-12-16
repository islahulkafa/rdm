#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>

#include "base/result.hpp"
#include "os/iocp.hpp"
#include "os/socket.hpp"

namespace rdm {

class OverlappedFile : public std::enable_shared_from_this<OverlappedFile> {
public:
    using WriteCallback = std::function<void(DWORD error, DWORD bytes_written)>;

    ~OverlappedFile() noexcept;

    OverlappedFile(const OverlappedFile&) = delete;
    OverlappedFile& operator=(const OverlappedFile&) = delete;
    OverlappedFile(OverlappedFile&&) = delete;
    OverlappedFile& operator=(OverlappedFile&&) = delete;

    [[nodiscard]] static Result<std::shared_ptr<OverlappedFile>> OpenForWrite(
        IoContext& ctx, const std::filesystem::path& path);

    [[nodiscard]] Result<void> Preallocate(std::uint64_t size);
    [[nodiscard]] IoStartResult AsyncWriteAt(std::uint64_t offset, std::span<const std::byte> data,
                                             WriteCallback cb);
    [[nodiscard]] Result<std::size_t> ReadAtSync(std::uint64_t offset,
                                                 std::span<std::byte> out) const;
    [[nodiscard]] Result<void> Flush();
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept {
        return handle_.load(std::memory_order_acquire) != INVALID_HANDLE_VALUE;
    }

private:
    OverlappedFile(HANDLE handle, bool skip_sync) noexcept;

    std::atomic<HANDLE> handle_{INVALID_HANDLE_VALUE};
    bool skip_sync_{false};
};

} // namespace rdm
