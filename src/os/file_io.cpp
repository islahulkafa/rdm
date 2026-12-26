#include "os/file_io.hpp"

#include <winioctl.h>

#include <limits>

#include "engine/file_naming.hpp"

namespace rdm {

namespace {

struct WriteOpCtx {
    IoOp op{};
    OverlappedFile::WriteCallback cb;
};

} // namespace

OverlappedFile::OverlappedFile(HANDLE handle, bool skip_sync) noexcept
    : handle_(handle), skip_sync_(skip_sync) {}

OverlappedFile::~OverlappedFile() noexcept {
    Close();
}

Result<std::shared_ptr<OverlappedFile>> OverlappedFile::OpenForWrite(
    IoContext& ctx, const std::filesystem::path& path) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            return MakeError(ErrorCode::IoError, "Failed to create parent directory", ec.value());
        }
    }

    const auto ext_path = ToExtendedLengthPath(path);
    const HANDLE h = CreateFileW(ext_path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ,
                                 nullptr, OPEN_ALWAYS, FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_ACCESS_DENIED) {
            return MakeError(ErrorCode::PermissionDenied, "Access denied opening file",
                             static_cast<int>(err));
        }
        return MakeError(ErrorCode::IoError, "CreateFileW failed", static_cast<int>(err));
    }

    auto assoc = ctx.Associate(h, true);
    if (!assoc.has_value()) {
        CloseHandle(h);
        return std::unexpected(assoc.error());
    }

    return std::shared_ptr<OverlappedFile>(new OverlappedFile(h, *assoc));
}

Result<void> OverlappedFile::Preallocate(std::uint64_t size) {
    const HANDLE h = handle_.load(std::memory_order_acquire);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::InvalidArgument, "File handle is closed");
    }

    // Mark the .part file sparse on NTFS so concurrent random-offset writes
    // do not trigger synchronous zero-filling from ValidDataLength up to the
    // highest written offset.
    bool is_sparse = false;
    {
        HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (evt != nullptr) {
            OVERLAPPED ov{};
            ov.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(evt) | 1ULL);
            DWORD returned = 0;
            BOOL ok = DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                ok = GetOverlappedResult(h, &ov, &returned, TRUE);
            }
            is_sparse = (ok != FALSE);
            CloseHandle(evt);
        }
    }

    if (!is_sparse) {
        FILE_ALLOCATION_INFO alloc{};
        alloc.AllocationSize.QuadPart = static_cast<LONGLONG>(size);
        if (!SetFileInformationByHandle(h, FileAllocationInfo, &alloc, sizeof(alloc))) {
            const DWORD err = GetLastError();
            if (err == ERROR_DISK_FULL) {
                return MakeError(ErrorCode::DiskFull, "Insufficient disk space to allocate file",
                                 static_cast<int>(err));
            }
            return MakeError(ErrorCode::IoError,
                             "SetFileInformationByHandle(FileAllocationInfo) failed",
                             static_cast<int>(err));
        }
    }

    FILE_END_OF_FILE_INFO eof{};
    eof.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    if (!SetFileInformationByHandle(h, FileEndOfFileInfo, &eof, sizeof(eof))) {
        const DWORD err = GetLastError();
        if (err == ERROR_DISK_FULL) {
            return MakeError(ErrorCode::DiskFull, "Insufficient disk space for file size",
                             static_cast<int>(err));
        }
        return MakeError(ErrorCode::IoError, "SetFileInformationByHandle(FileEndOfFileInfo) failed",
                         static_cast<int>(err));
    }

    return {};
}

IoStartResult OverlappedFile::AsyncWriteAt(std::uint64_t offset, std::span<const std::byte> data,
                                           WriteCallback cb) {
    const HANDLE h = handle_.load(std::memory_order_acquire);
    if (h == INVALID_HANDLE_VALUE) {
        return IoStartResult{.pending = false, .error = ERROR_INVALID_HANDLE, .bytes = 0};
    }
    if (data.size() > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
        return IoStartResult{.pending = false, .error = ERROR_INVALID_PARAMETER, .bytes = 0};
    }

    auto state = std::make_shared<WriteOpCtx>();
    state->cb = std::move(cb);
    state->op.ResetOverlapped();
    state->op.overlapped.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    state->op.overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    state->op.user_data = state.get();
    state->op.owner_ref = state;
    state->op.complete = [](IoOp* op, DWORD err, DWORD written) {
        auto* s = static_cast<WriteOpCtx*>(op->user_data);
        if (s->cb) {
            s->cb(err, written);
        }
    };

    // Pin file handle ownership alongside WriteOpCtx while I/O is pending.
    struct CombinedPin {
        std::shared_ptr<OverlappedFile> file;
        std::shared_ptr<WriteOpCtx> op_ctx;
    };
    auto pin = std::make_shared<CombinedPin>(CombinedPin{shared_from_this(), state});
    state->op.owner_ref = pin;

    DWORD written = 0;
    const BOOL ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written,
                              &state->op.overlapped);
    if (ok) {
        if (skip_sync_) {
            state->op.owner_ref.reset();
            return IoStartResult{.pending = false, .error = ERROR_SUCCESS, .bytes = written};
        }
        return IoStartResult{.pending = true};
    }
    const DWORD err = GetLastError();
    if (err == ERROR_IO_PENDING) {
        return IoStartResult{.pending = true};
    }
    state->op.owner_ref.reset();
    return IoStartResult{.pending = false, .error = err, .bytes = 0};
}

Result<std::size_t> OverlappedFile::ReadAtSync(std::uint64_t offset,
                                               std::span<std::byte> out) const {
    const HANDLE h = handle_.load(std::memory_order_acquire);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::InvalidArgument, "File handle is closed");
    }
    if (out.empty()) {
        return 0U;
    }

    HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (evt == nullptr) {
        return MakeError(ErrorCode::IoError, "CreateEventW failed",
                         static_cast<int>(GetLastError()));
    }
    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    ov.hEvent = reinterpret_cast<HANDLE>(reinterpret_cast<ULONG_PTR>(evt) | 1ULL);

    DWORD read_bytes = 0;
    BOOL ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &read_bytes, &ov);
    if (!ok) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            ok = GetOverlappedResult(h, &ov, &read_bytes, TRUE);
        } else if (err == ERROR_HANDLE_EOF) {
            CloseHandle(evt);
            return 0U;
        } else {
            CloseHandle(evt);
            return MakeError(ErrorCode::IoError, "ReadFile failed", static_cast<int>(err));
        }
    }
    CloseHandle(evt);
    if (!ok && GetLastError() != ERROR_HANDLE_EOF) {
        return MakeError(ErrorCode::IoError, "GetOverlappedResult failed",
                         static_cast<int>(GetLastError()));
    }
    return static_cast<std::size_t>(read_bytes);
}

Result<void> OverlappedFile::Flush() {
    const HANDLE h = handle_.load(std::memory_order_acquire);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::InvalidArgument, "File handle is closed");
    }
    if (!FlushFileBuffers(h)) {
        return MakeError(ErrorCode::IoError, "FlushFileBuffers failed",
                         static_cast<int>(GetLastError()));
    }
    return {};
}

void OverlappedFile::Close() noexcept {
    const HANDLE h = handle_.exchange(INVALID_HANDLE_VALUE, std::memory_order_acq_rel);
    if (h != INVALID_HANDLE_VALUE) {
        CancelIoEx(h, nullptr);
        CloseHandle(h);
    }
}

} // namespace rdm
