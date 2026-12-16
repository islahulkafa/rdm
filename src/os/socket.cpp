#include "os/socket.hpp"

#include <mswsock.h>

#include <mutex>

namespace rdm {

namespace {

LPFN_CONNECTEX LoadConnectEx(SOCKET sock) noexcept {
    GUID guid = WSAID_CONNECTEX;
    LPFN_CONNECTEX fn = nullptr;
    DWORD bytes = 0;
    if (WSAIoctl(sock, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &fn, sizeof(fn),
                 &bytes, nullptr, nullptr) == SOCKET_ERROR) {
        return nullptr;
    }
    return fn;
}

LPFN_CONNECTEX GetConnectExFn(SOCKET sock) noexcept {
    static std::mutex mtx;
    static LPFN_CONNECTEX cached = nullptr;
    std::scoped_lock lock(mtx);
    if (cached == nullptr && sock != INVALID_SOCKET) {
        cached = LoadConnectEx(sock);
    }
    return cached;
}

} // namespace

void EnsureWinsockInitialized() noexcept {
    static const bool ok = []() noexcept {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)ok;
}

AsyncSocket::AsyncSocket(IoContext& ctx, SOCKET sock, int af, bool skip_sync) noexcept
    : ctx_(ctx), sock_(sock), address_family_(af), skip_sync_(skip_sync) {}

AsyncSocket::~AsyncSocket() noexcept {
    Close();
}

Result<std::shared_ptr<AsyncSocket>> AsyncSocket::Create(IoContext& ctx, int address_family,
                                                         int recv_buf_bytes) {
    EnsureWinsockInitialized();

    const SOCKET raw =
        WSASocketW(address_family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (raw == INVALID_SOCKET) {
        return MakeError(ErrorCode::NetworkError, "WSASocketW failed", WSAGetLastError());
    }

    BOOL nodelay = TRUE;
    setsockopt(raw, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay),
               sizeof(nodelay));
    if (recv_buf_bytes > 0) {
        setsockopt(raw, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&recv_buf_bytes),
                   sizeof(recv_buf_bytes));
    }

    WSAPROTOCOL_INFOW proto_info{};
    int info_len = sizeof(proto_info);
    bool is_ifs = false;
    if (getsockopt(raw, SOL_SOCKET, SO_PROTOCOL_INFOW, reinterpret_cast<char*>(&proto_info),
                   &info_len) == 0) {
        is_ifs = (proto_info.dwServiceFlags1 & XP1_IFS_HANDLES) != 0;
    }

    auto assoc = ctx.Associate(reinterpret_cast<HANDLE>(raw), is_ifs);
    if (!assoc.has_value()) {
        closesocket(raw);
        return std::unexpected(assoc.error());
    }

    (void)GetConnectExFn(raw);
    return std::shared_ptr<AsyncSocket>(new AsyncSocket(ctx, raw, address_family, *assoc));
}

void AsyncSocket::AsyncConnect(const sockaddr* addr, int addr_len, ConnectCallback cb) {
    const SOCKET s = sock_.load(std::memory_order_acquire);
    if (s == INVALID_SOCKET) {
        cb(WSAENOTSOCK);
        return;
    }

    sockaddr_storage local_addr{};
    int local_len = 0;
    if (address_family_ == AF_INET) {
        auto* in4 = reinterpret_cast<sockaddr_in*>(&local_addr);
        in4->sin_family = AF_INET;
        in4->sin_addr.s_addr = INADDR_ANY;
        in4->sin_port = 0;
        local_len = sizeof(sockaddr_in);
    } else {
        auto* in6 = reinterpret_cast<sockaddr_in6*>(&local_addr);
        in6->sin6_family = AF_INET6;
        in6->sin6_addr = in6addr_any;
        in6->sin6_port = 0;
        local_len = sizeof(sockaddr_in6);
    }
    if (bind(s, reinterpret_cast<const sockaddr*>(&local_addr), local_len) == SOCKET_ERROR) {
        cb(static_cast<DWORD>(WSAGetLastError()));
        return;
    }

    LPFN_CONNECTEX connect_ex = GetConnectExFn(s);
    if (connect_ex == nullptr) {
        cb(WSAEOPNOTSUPP);
        return;
    }

    connect_cb_ = std::move(cb);
    connect_op_.ResetOverlapped();
    connect_op_.user_data = this;
    connect_op_.owner_ref = shared_from_this();
    connect_op_.complete = [](IoOp* op, DWORD err, DWORD) {
        auto* self = static_cast<AsyncSocket*>(op->user_data);
        if (err == 0) {
            const SOCKET cur = self->sock_.load(std::memory_order_acquire);
            if (cur != INVALID_SOCKET) {
                setsockopt(cur, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr, 0);
            }
        }
        auto callback = std::move(self->connect_cb_);
        if (callback) {
            callback(err);
        }
    };

    DWORD sent = 0;
    const BOOL ok = connect_ex(s, addr, addr_len, nullptr, 0, &sent, &connect_op_.overlapped);
    if (ok) {
        if (skip_sync_) {
            ctx_.Post(&connect_op_, ERROR_SUCCESS, 0);
        }
        return;
    }
    const int wsa_err = WSAGetLastError();
    if (wsa_err != WSA_IO_PENDING) {
        connect_op_.owner_ref.reset();
        auto callback = std::move(connect_cb_);
        if (callback) {
            callback(static_cast<DWORD>(wsa_err));
        }
    }
}

IoStartResult AsyncSocket::AsyncRecv(std::span<std::byte> buf, IoCallback cb) {
    const SOCKET s = sock_.load(std::memory_order_acquire);
    if (s == INVALID_SOCKET) {
        return IoStartResult{.pending = false, .error = WSAENOTSOCK, .bytes = 0};
    }

    recv_cb_ = std::move(cb);
    recv_op_.ResetOverlapped();
    recv_op_.user_data = this;
    recv_op_.owner_ref = shared_from_this();
    recv_op_.complete = [](IoOp* op, DWORD err, DWORD bytes) {
        auto* self = static_cast<AsyncSocket*>(op->user_data);
        auto callback = std::move(self->recv_cb_);
        if (callback) {
            callback(err, bytes);
        }
    };

    WSABUF wbuf{static_cast<ULONG>(buf.size()), reinterpret_cast<CHAR*>(buf.data())};
    DWORD flags = 0;
    DWORD received = 0;
    const int rc = WSARecv(s, &wbuf, 1, &received, &flags, &recv_op_.overlapped, nullptr);
    if (rc == 0) {
        if (skip_sync_) {
            recv_op_.owner_ref.reset();
            recv_cb_ = nullptr;
            return IoStartResult{.pending = false, .error = ERROR_SUCCESS, .bytes = received};
        }
        return IoStartResult{.pending = true};
    }
    const int err = WSAGetLastError();
    if (err == WSA_IO_PENDING) {
        return IoStartResult{.pending = true};
    }
    recv_op_.owner_ref.reset();
    recv_cb_ = nullptr;
    return IoStartResult{.pending = false, .error = static_cast<DWORD>(err), .bytes = 0};
}

IoStartResult AsyncSocket::AsyncSend(std::span<const std::byte> buf, IoCallback cb) {
    const SOCKET s = sock_.load(std::memory_order_acquire);
    if (s == INVALID_SOCKET) {
        return IoStartResult{.pending = false, .error = WSAENOTSOCK, .bytes = 0};
    }

    send_cb_ = std::move(cb);
    send_op_.ResetOverlapped();
    send_op_.user_data = this;
    send_op_.owner_ref = shared_from_this();
    send_op_.complete = [](IoOp* op, DWORD err, DWORD bytes) {
        auto* self = static_cast<AsyncSocket*>(op->user_data);
        auto callback = std::move(self->send_cb_);
        if (callback) {
            callback(err, bytes);
        }
    };

    WSABUF wbuf{static_cast<ULONG>(buf.size()),
                const_cast<CHAR*>(reinterpret_cast<const CHAR*>(buf.data()))};
    DWORD sent = 0;
    const int rc = WSASend(s, &wbuf, 1, &sent, 0, &send_op_.overlapped, nullptr);
    if (rc == 0) {
        if (skip_sync_) {
            send_op_.owner_ref.reset();
            send_cb_ = nullptr;
            return IoStartResult{.pending = false, .error = ERROR_SUCCESS, .bytes = sent};
        }
        return IoStartResult{.pending = true};
    }
    const int err = WSAGetLastError();
    if (err == WSA_IO_PENDING) {
        return IoStartResult{.pending = true};
    }
    send_op_.owner_ref.reset();
    send_cb_ = nullptr;
    return IoStartResult{.pending = false, .error = static_cast<DWORD>(err), .bytes = 0};
}

void AsyncSocket::Cancel() noexcept {
    const SOCKET s = sock_.load(std::memory_order_acquire);
    if (s != INVALID_SOCKET) {
        CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
    }
}

void AsyncSocket::Close() noexcept {
    const SOCKET s = sock_.exchange(INVALID_SOCKET, std::memory_order_acq_rel);
    if (s != INVALID_SOCKET) {
        CancelIoEx(reinterpret_cast<HANDLE>(s), nullptr);
        closesocket(s);
    }
}

} // namespace rdm
