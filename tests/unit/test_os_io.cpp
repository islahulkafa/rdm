#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shlobj.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <future>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "os/dns.hpp"
#include "os/file_io.hpp"
#include "os/iocp.hpp"
#include "os/paths.hpp"
#include "os/socket.hpp"

TEST(IocpTest, PostsCompletionsTimersAndShutsDownCleanly) {
    auto ctx_res = rdm::IoContext::Create(2);
    ASSERT_TRUE(ctx_res.has_value()) << ctx_res.error().ToString();
    auto ctx = std::move(*ctx_res);

    std::promise<DWORD> p1;
    auto f1 = p1.get_future();
    auto op1 = std::make_unique<rdm::IoOp>();
    op1->user_data = &p1;
    op1->complete = [](rdm::IoOp* op, DWORD err, DWORD) {
        static_cast<std::promise<DWORD>*>(op->user_data)->set_value(err);
    };
    ctx->Post(op1.get(), 0, 123);
    EXPECT_EQ(f1.get(), 0U);

    std::promise<void> timer_p;
    auto timer_f = timer_p.get_future();
    auto op2 = std::make_unique<rdm::IoOp>();
    op2->user_data = &timer_p;
    op2->complete = [](rdm::IoOp* op, DWORD, DWORD) {
        static_cast<std::promise<void>*>(op->user_data)->set_value();
    };
    ctx->ScheduleAfter(std::chrono::milliseconds(15), op2.get());
    EXPECT_EQ(timer_f.wait_for(std::chrono::seconds(2)), std::future_status::ready);

    ctx->Stop();
}

TEST(SocketLoopbackTest, TransfersPayloadViaIocp) {
    rdm::EnsureWinsockInitialized();
    auto ctx_res = rdm::IoContext::Create(2);
    ASSERT_TRUE(ctx_res.has_value());
    auto ctx = std::move(*ctx_res);

    SOCKET listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ASSERT_NE(listen_sock, INVALID_SOCKET);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    ASSERT_EQ(bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
    ASSERT_EQ(listen(listen_sock, 1), 0);
    int addr_len = sizeof(addr);
    ASSERT_EQ(getsockname(listen_sock, reinterpret_cast<sockaddr*>(&addr), &addr_len), 0);

    constexpr std::size_t kTotalBytes = 4ULL * 1024ULL * 1024ULL;
    std::jthread echo_thread([listen_sock](std::stop_token) {
        SOCKET c = accept(listen_sock, nullptr, nullptr);
        if (c == INVALID_SOCKET) {
            return;
        }
        std::vector<char> buf(65536);
        for (;;) {
            int n = recv(c, buf.data(), static_cast<int>(buf.size()), 0);
            if (n <= 0) {
                break;
            }
            int off = 0;
            while (off < n) {
                int s = send(c, buf.data() + off, n - off, 0);
                if (s <= 0) {
                    closesocket(c);
                    return;
                }
                off += s;
            }
        }
        closesocket(c);
    });

    auto sock_res = rdm::AsyncSocket::Create(*ctx, AF_INET);
    ASSERT_TRUE(sock_res.has_value()) << sock_res.error().ToString();
    auto sock = std::move(*sock_res);

    std::promise<DWORD> conn_p;
    sock->AsyncConnect(reinterpret_cast<const sockaddr*>(&addr), sizeof(addr),
                       [&](DWORD err) { conn_p.set_value(err); });
    ASSERT_EQ(conn_p.get_future().get(), 0U);

    std::vector<std::byte> send_buf(kTotalBytes);
    for (std::size_t i = 0; i < send_buf.size(); ++i) {
        send_buf[i] = static_cast<std::byte>(i & 0xFFU);
    }
    std::vector<std::byte> recv_buf(kTotalBytes);

    std::atomic<std::size_t> recv_off{0};
    std::promise<void> recv_done;
    std::function<void()> post_recv;
    post_recv = [&]() {
        for (;;) {
            const std::size_t cur = recv_off.load(std::memory_order_relaxed);
            if (cur >= kTotalBytes) {
                recv_done.set_value();
                return;
            }
            const auto slice = std::span<std::byte>(recv_buf.data() + cur,
                                                    std::min<std::size_t>(65536, kTotalBytes - cur));
            auto start = sock->AsyncRecv(slice, [&](DWORD err, DWORD bytes) {
                ASSERT_EQ(err, 0U);
                ASSERT_GT(bytes, 0U);
                recv_off.fetch_add(bytes, std::memory_order_relaxed);
                post_recv();
            });
            if (start.pending) {
                return;
            }
            ASSERT_EQ(start.error, 0U);
            ASSERT_GT(start.bytes, 0U);
            recv_off.fetch_add(start.bytes, std::memory_order_relaxed);
        }
    };
    post_recv();

    std::size_t send_off = 0;
    while (send_off < kTotalBytes) {
        std::promise<std::pair<DWORD, DWORD>> sp;
        const auto chunk = std::span<const std::byte>(
            send_buf.data() + send_off, std::min<std::size_t>(65536, kTotalBytes - send_off));
        auto start = sock->AsyncSend(chunk, [&](DWORD err, DWORD bytes) {
            sp.set_value({err, bytes});
        });
        DWORD err = 0;
        DWORD bytes = 0;
        if (start.pending) {
            std::tie(err, bytes) = sp.get_future().get();
        } else {
            err = start.error;
            bytes = start.bytes;
        }
        ASSERT_EQ(err, 0U);
        send_off += bytes;
    }

    ASSERT_EQ(recv_done.get_future().wait_for(std::chrono::seconds(10)), std::future_status::ready);
    EXPECT_EQ(recv_buf, send_buf);

    sock->Close();
    closesocket(listen_sock);
    ctx->Stop();
}

TEST(FileIoTest, PreallocatesAndWritesConcurrentlyAtRandomOffsets) {
    auto ctx_res = rdm::IoContext::Create(2);
    ASSERT_TRUE(ctx_res.has_value());
    auto ctx = std::move(*ctx_res);

    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_file_io";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto path = dir / "concurrent.part";

    auto file_res = rdm::OverlappedFile::OpenForWrite(*ctx, path);
    ASSERT_TRUE(file_res.has_value()) << file_res.error().ToString();
    auto file = std::move(*file_res);

    constexpr std::uint64_t kFileSize = 1024ULL * 1024ULL;
    ASSERT_TRUE(file->Preallocate(kFileSize).has_value());

    constexpr int kChunks = 16;
    constexpr std::size_t kChunkSize = kFileSize / kChunks;
    std::vector<std::vector<std::byte>> chunks(kChunks);
    std::vector<std::promise<DWORD>> promises(kChunks);
    std::vector<std::future<DWORD>> futures;
    for (int i = 0; i < kChunks; ++i) {
        chunks[i].assign(kChunkSize, static_cast<std::byte>(i + 1));
        futures.push_back(promises[i].get_future());
    }

    // Write in reverse order asynchronously.
    for (int i = kChunks - 1; i >= 0; --i) {
        const std::uint64_t offset = static_cast<std::uint64_t>(i) * kChunkSize;
        auto start = file->AsyncWriteAt(offset, chunks[i], [&, i](DWORD err, DWORD bytes) {
            EXPECT_EQ(bytes, kChunkSize);
            promises[i].set_value(err);
        });
        if (!start.pending) {
            EXPECT_EQ(start.bytes, kChunkSize);
            promises[i].set_value(start.error);
        }
    }

    for (auto& f : futures) {
        EXPECT_EQ(f.get(), 0U);
    }
    ASSERT_TRUE(file->Flush().has_value());

    std::vector<std::byte> verify(kChunkSize);
    for (int i = 0; i < kChunks; ++i) {
        auto r = file->ReadAtSync(static_cast<std::uint64_t>(i) * kChunkSize, verify);
        ASSERT_TRUE(r.has_value());
        EXPECT_EQ(*r, kChunkSize);
        EXPECT_EQ(verify[0], static_cast<std::byte>(i + 1));
        EXPECT_EQ(verify.back(), static_cast<std::byte>(i + 1));
    }

    file->Close();
    ctx->Stop();
    std::filesystem::remove_all(dir);
}

TEST(DnsTest, ResolvesLocalhostAndCachesResult) {
    auto ctx_res = rdm::IoContext::Create(2);
    ASSERT_TRUE(ctx_res.has_value());
    auto ctx = std::move(*ctx_res);

    rdm::AsyncDnsResolver resolver(*ctx);
    std::promise<rdm::Result<std::vector<rdm::ResolvedEndpoint>>> p1;
    resolver.Resolve("127.0.0.1", 80, [&](rdm::Result<std::vector<rdm::ResolvedEndpoint>> res) {
        p1.set_value(std::move(res));
    });
    auto r1 = p1.get_future().get();
    ASSERT_TRUE(r1.has_value()) << r1.error().ToString();
    ASSERT_FALSE(r1->empty());

    // Cache hit should return immediately.
    std::promise<rdm::Result<std::vector<rdm::ResolvedEndpoint>>> p2;
    resolver.Resolve("127.0.0.1", 80, [&](rdm::Result<std::vector<rdm::ResolvedEndpoint>> res) {
        p2.set_value(std::move(res));
    });
    auto r2 = p2.get_future().get();
    ASSERT_TRUE(r2.has_value());
    EXPECT_FALSE(r2->empty());

    ctx->Stop();
}

TEST(PathsTest, DiskSpaceCreditsExistingAllocationAtTheBoundary) {
    EXPECT_TRUE(rdm::ValidateDiskSpace(100, 30, 70));
    EXPECT_TRUE(rdm::ValidateDiskSpace(100, 120, 0));
    const auto insufficient = rdm::ValidateDiskSpace(100, 30, 69);
    ASSERT_FALSE(insufficient);
    EXPECT_EQ(insufficient.error().code, rdm::ErrorCode::DiskFull);
}

TEST(PathsTest, DiskSpaceComparisonDoesNotOverflow) {
    constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
    EXPECT_TRUE(rdm::ValidateDiskSpace(kMax, kMax - 1, kMax));
    EXPECT_TRUE(rdm::ValidateDiskSpace(kMax, 1, kMax - 1));
    const auto insufficient = rdm::ValidateDiskSpace(kMax, 1, kMax - 2);
    ASSERT_FALSE(insufficient);
    EXPECT_EQ(insufficient.error().code, rdm::ErrorCode::DiskFull);
}

TEST(PathsTest, SparsePartDoesNotCreditItsLogicalSize) {
    auto ctx = rdm::IoContext::Create(2).value();
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_sparse_allocation";
    const auto path = dir / "sparse.part";
    std::filesystem::remove_all(dir);
    auto opened = rdm::OverlappedFile::OpenForWrite(*ctx, path);
    ASSERT_TRUE(opened);
    auto file = std::move(*opened);
    constexpr std::uint64_t kFileSize = 1024ULL * 1024ULL;
    ASSERT_TRUE(file->Preallocate(kFileSize));
    file->Close();
    ASSERT_EQ(std::filesystem::file_size(path), kFileSize);
    const auto attrs = GetFileAttributesW(path.c_str());
    const auto allocated = rdm::AllocatedBytesOnDisk(path);
    std::filesystem::remove_all(dir);
    ctx->Stop();
    ASSERT_NE(attrs, INVALID_FILE_ATTRIBUTES);
    if ((attrs & FILE_ATTRIBUTE_SPARSE_FILE) == 0) {
        GTEST_SKIP() << "Temporary volume does not support sparse files";
    }
    EXPECT_EQ(allocated, 0U);
}

TEST(PathsTest, DefaultDownloadDirectoryUsesWindowsDownloads) {
    if (rdm::IsPortableMode()) {
        GTEST_SKIP() << "Portable mode uses its own download directory";
    }
    PWSTR raw = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &raw);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
    ASSERT_TRUE(SUCCEEDED(result));
    ASSERT_NE(folder.get(), nullptr);
    EXPECT_EQ(rdm::DefaultDownloadDirectory(), std::filesystem::path(folder.get()));
}

TEST(PathsTest, QueriesDiskSpaceForTempDirectory) {
    const auto info = rdm::QueryDiskSpace(std::filesystem::temp_directory_path());
    ASSERT_TRUE(info.has_value());
    EXPECT_GT(info->total_bytes, 0U);
}
