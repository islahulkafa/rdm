#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/result.hpp"
#include "os/socket.hpp"

namespace rdm {

struct TlsConfig {
    std::vector<std::vector<std::byte>> extra_trust_roots;
    bool check_revocation{false};
};

class AsyncTlsStream : public std::enable_shared_from_this<AsyncTlsStream> {
public:
    using HandshakeCallback = std::function<void(Result<void>)>;
    using IoCallback = std::function<void(Result<std::size_t>)>;

    ~AsyncTlsStream() noexcept;

    AsyncTlsStream(const AsyncTlsStream&) = delete;
    AsyncTlsStream& operator=(const AsyncTlsStream&) = delete;
    AsyncTlsStream(AsyncTlsStream&&) = delete;
    AsyncTlsStream& operator=(AsyncTlsStream&&) = delete;

    [[nodiscard]] static std::shared_ptr<AsyncTlsStream> Create(
        std::shared_ptr<AsyncSocket> socket, std::string target_host, TlsConfig config = {});

    void AsyncHandshake(HandshakeCallback cb);
    void AsyncRead(std::span<std::byte> plain_out, IoCallback cb);
    [[nodiscard]] std::optional<Result<std::size_t>> TryReadOrAsync(
        std::span<std::byte> plain_out, IoCallback cb);
    void AsyncWrite(std::span<const std::byte> plain_in, IoCallback cb);
    void Close() noexcept;

    [[nodiscard]] bool IsEstablished() const noexcept;

private:
    struct Impl;
    AsyncTlsStream(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                   TlsConfig config);

    void StepHandshake();
    void SendHandshakeToken(std::vector<std::byte> token, bool recv_after);
    void RecvHandshakeBytes();

    void StepRead(std::span<std::byte> plain_out);
    [[nodiscard]] std::optional<Result<std::size_t>> StepReadNonRecursive(
        std::span<std::byte> plain_out);
    void SendWriteFrames(std::shared_ptr<std::vector<std::byte>> wire_buf, std::size_t plain_len);

    std::unique_ptr<Impl> impl_;
};

} // namespace rdm
