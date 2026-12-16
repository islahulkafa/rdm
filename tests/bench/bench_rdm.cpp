#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

#include "engine/buffer_pool.hpp"
#include "engine/download_task.hpp"
#include "engine/range_set.hpp"
#include "engine/segment_table.hpp"
#include "http/response_parser.hpp"
#include "os/dns.hpp"
#include "os/hash_cng.hpp"
#include "os/iocp.hpp"
#include "support/test_server.hpp"

namespace {

void BM_CngSha256(benchmark::State& state) {
    const auto sz = static_cast<std::size_t>(state.range(0));
    std::vector<std::byte> buf(sz, std::byte{0x42});
    for (auto _ : state) {
        auto res = rdm::CngHash::Compute(rdm::HashAlgorithm::Sha256, buf);
        benchmark::DoNotOptimize(res);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(sz));
}

void BM_RangeSetInsertCoalesce(benchmark::State& state) {
    const auto count = static_cast<std::uint64_t>(state.range(0));
    for (auto _ : state) {
        rdm::RangeSet rs;
        for (std::uint64_t i = 0; i < count; ++i) {
            const std::uint64_t off = (i * 131072ULL) % (count * 65536ULL);
            rs.Insert(off, off + 65536ULL);
        }
        benchmark::DoNotOptimize(rs.TotalBytes());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(count));
}

void BM_SegmentTableSplitAndAdvance(benchmark::State& state) {
    constexpr std::uint64_t kTotal = 64ULL * 1024ULL * 1024ULL;
    const auto conns = static_cast<int>(state.range(0));
    for (auto _ : state) {
        rdm::SegmentTable table(kTotal);
        std::vector<rdm::Segment> active;
        for (int i = 0; i < conns; ++i) {
            if (auto seg = table.AcquireOrSplit()) {
                active.push_back(*seg);
            }
        }
        for (const auto& seg : active) {
            (void)table.Advance(seg.id, std::min<std::uint64_t>(65536ULL, seg.Remaining()));
            table.Release(seg.id);
        }
        benchmark::DoNotOptimize(active);
    }
}

void BM_BufferPoolAcquireRelease(benchmark::State& state) {
    rdm::BufferPool pool(16ULL * 1024ULL * 1024ULL, 1024ULL * 1024ULL);
    for (auto _ : state) {
        auto blk = pool.TryAcquire();
        benchmark::DoNotOptimize(blk.Data());
        blk.Release();
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()));
}

void BM_HttpResponseParser(benchmark::State& state) {
    static constexpr std::string_view kSample =
        "HTTP/1.1 206 Partial Content\r\n"
        "Content-Length: 1048576\r\n"
        "Content-Range: bytes 0-1048575/16777216\r\n"
        "ETag: \"bench-etag-1\"\r\n"
        "Last-Modified: Wed, 21 Oct 2015 07:28:00 GMT\r\n"
        "Accept-Ranges: bytes\r\n"
        "Connection: keep-alive\r\n"
        "\r\nbody";
    const auto bytes = std::as_bytes(std::span<const char>(kSample.data(), kSample.size()));
    for (auto _ : state) {
        rdm::HttpResponseParser parser;
        auto res = parser.Feed(bytes);
        benchmark::DoNotOptimize(res);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(kSample.size()));
}

void BM_LoopbackDownload(benchmark::State& state) {
    const std::uint32_t conns = static_cast<std::uint32_t>(state.range(0));
    const bool null_sink = (state.range(1) != 0);
    constexpr std::uint64_t kPayloadBytes = 8ULL * 1024ULL * 1024ULL;

    rdm::testing::TestServer server;
    rdm::testing::RouteConfig route;
    route.body_size = kPayloadBytes;
    route.support_ranges = true;
    route.keep_alive = true;
    server.SetRoute("/payload.bin", route);
    if (!server.Start()) {
        state.SkipWithError("Failed to start TestServer");
        return;
    }

    const auto temp_dir = std::filesystem::temp_directory_path() / "rdm_bench_dl";
    std::filesystem::create_directories(temp_dir);

    auto iocp = rdm::IoContext::Create(4);
    if (!iocp) {
        state.SkipWithError("Failed to create IoContext");
        return;
    }
    rdm::AsyncDnsResolver dns(**iocp);
    rdm::BufferPool pool(64ULL * 1024ULL * 1024ULL, 1024ULL * 1024ULL);

    for (auto _ : state) {
        std::error_code ec;
        std::filesystem::remove_all(temp_dir, ec);
        std::filesystem::create_directories(temp_dir, ec);

        rdm::DownloadConfig cfg;
        cfg.url = server.UrlFor("/payload.bin");
        cfg.output_dir = temp_dir;
        cfg.preferred_filename = "payload.bin";
        cfg.max_connections = conns;
        cfg.null_sink = null_sink;

        auto task = rdm::DownloadTask::Create(**iocp, dns, pool, cfg);
        std::promise<rdm::Result<std::filesystem::path>> prom;
        auto fut = prom.get_future();
        task->Start([&](rdm::Result<std::filesystem::path> res) { prom.set_value(std::move(res)); });
        const auto res = fut.get();
        if (!res) {
            state.SkipWithError(res.error().message.c_str());
            break;
        }
    }

    (*iocp)->Stop();
    server.Stop();
    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);

    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(kPayloadBytes));
}

BENCHMARK(BM_CngSha256)->Arg(256 * 1024)->Arg(1024 * 1024);
BENCHMARK(BM_RangeSetInsertCoalesce)->Arg(256)->Arg(1024);
BENCHMARK(BM_SegmentTableSplitAndAdvance)->Arg(1)->Arg(8)->Arg(32);
BENCHMARK(BM_BufferPoolAcquireRelease);
BENCHMARK(BM_HttpResponseParser);
BENCHMARK(BM_LoopbackDownload)->Args({1, 1})->Args({8, 1})->Args({8, 0})->Unit(benchmark::kMillisecond);

} // namespace

BENCHMARK_MAIN();
