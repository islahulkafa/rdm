#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>

#include "base/result.hpp"
#include "os/iocp.hpp"

namespace rdm {

struct IoStartResult {
    bool pending{false};
    DWORD error{0};
    DWORD bytes{0};
};

class AsyncSocket : public std::enable_shared_from_this<AsyncSocket> {
public:
    using ConnectCallback = std::function<void(DWORD error)>;
    using IoCallback = std::function<void(DWORD error, DWORD bytes_transferred)>;

    ~AsyncSocket() noexcept;

    AsyncSocket(const AsyncSocket&) = delete;
    AsyncSocket& operator=(const AsyncSocket&) = delete;
    AsyncSocket(AsyncSocket&&) = delete;
    AsyncSocket& operator=(AsyncSocket&&) = delete;

    [[nodiscard]] static Result<std::shared_ptr<AsyncSocket>> Create(
        IoContext& ctx, int address_family, int recv_buf_bytes = 1024 * 1024);

    void AsyncConnect(const sockaddr* addr, int addr_len, ConnectCallback cb);
    [[nodiscard]] IoStartResult AsyncRecv(std::span<std::byte> buf, IoCallback cb);
    [[nodiscard]] IoStartResult AsyncSend(std::span<const std::byte> buf, IoCallback cb);

    void Cancel() noexcept;
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept {
        return sock_.load(std::memory_order_acquire) != INVALID_SOCKET;
    }

private:
    AsyncSocket(IoContext& ctx, SOCKET sock, int af, bool skip_sync) noexcept;

    IoContext& ctx_;
    std::atomic<SOCKET> sock_{INVALID_SOCKET};
    int address_family_{AF_INET};
    bool skip_sync_{false};

    IoOp connect_op_{};
    ConnectCallback connect_cb_;

    IoOp recv_op_{};
    IoCallback recv_cb_;

    IoOp send_op_{};
    IoCallback send_cb_;
};

void EnsureWinsockInitialized() noexcept;

} // namespace rdm
