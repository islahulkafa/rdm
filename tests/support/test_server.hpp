#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace rdm::testing {

[[nodiscard]] std::byte PatternByteAt(std::uint64_t offset) noexcept;
void FillPattern(std::uint64_t offset, std::span<std::byte> out) noexcept;

struct RouteConfig {
    std::uint64_t body_size{0};
    std::string literal_body;
    bool use_literal_body{false};
    bool support_ranges{true};
    std::string etag;
    std::string last_modified;
    bool honor_if_range{true};
    bool require_if_match_instead_of_if_range{false};
    bool chunked{false};
    std::string redirect_to;
    int redirect_status{302};
    std::string content_disposition;
    std::uint64_t throttle_bps{0};
    std::uint32_t latency_ms{0};
    std::optional<std::uint64_t> rst_after_bytes;
    std::uint32_t rst_count{1};
    std::uint32_t max_connections{0};
    int fail_status{0};
    std::uint32_t fail_count{0};
    std::optional<std::uint32_t> retry_after_sec;
    std::string basic_user;
    std::string basic_pass;
    std::string digest_user;
    std::string digest_pass;
    std::string digest_realm{"rdm-test"};
    bool keep_alive{true};
    std::string content_type{"application/octet-stream"};
    std::map<std::string, std::string> required_headers;
    std::vector<std::string> forbidden_headers;
};

struct TestServerOptions {
    bool use_tls{false};
    std::string tls_cn{"localhost"};
    bool include_localhost_san{true};
    bool expired_cert{false};
};

class TestServer {
public:
    explicit TestServer(TestServerOptions options = {});
    ~TestServer() noexcept;

    TestServer(const TestServer&) = delete;
    TestServer& operator=(const TestServer&) = delete;
    TestServer(TestServer&&) = delete;
    TestServer& operator=(TestServer&&) = delete;

    [[nodiscard]] bool Start();
    void Stop() noexcept;

    void SetRoute(std::string path, RouteConfig config);
    [[nodiscard]] std::uint16_t Port() const noexcept { return port_; }
    [[nodiscard]] std::string BaseUrl() const;
    [[nodiscard]] std::string UrlFor(std::string_view path) const;
    [[nodiscard]] std::uint64_t RequestCount(std::string_view path) const;
    [[nodiscard]] std::uint32_t ActiveConnections() const noexcept {
        return active_connections_.load(std::memory_order_relaxed);
    }

    // DER-encoded self-signed certificate for configuring TlsConfig::extra_trust_roots.
    [[nodiscard]] std::span<const std::byte> CertificateDer() const noexcept {
        return cert_der_;
    }

private:
    struct Impl;
    void AcceptLoop(std::stop_token stop);
    void HandleClient(std::uintptr_t sock);

    TestServerOptions options_;
    std::unique_ptr<Impl> impl_;
    std::uint16_t port_{0};
    std::vector<std::byte> cert_der_;
    mutable std::mutex routes_mutex_;
    std::map<std::string, RouteConfig, std::less<>> routes_;
    std::map<std::string, std::uint64_t, std::less<>> request_counts_;
    std::atomic<std::uint32_t> active_connections_{0};
    std::jthread accept_thread_;
    std::mutex client_threads_mutex_;
    std::vector<std::uintptr_t> client_sockets_;
    std::vector<std::jthread> client_threads_;
};

} // namespace rdm::testing
