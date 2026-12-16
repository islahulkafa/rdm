#include <charconv>
#include <chrono>
#include <filesystem>
#include <future>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#include "base/version.hpp"
#include "engine/download_task.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "os/paths.hpp"

namespace {

void PrintUsage() {
    std::cerr << "Usage:\n"
              << "  rdm_cli get <url> [--out <dir>] [--connections <n>] [--limit <bps>] "
                 "[--sha256 <hex>] [--sink null]\n";
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        PrintUsage();
        return 2;
    }

    const std::string_view cmd = argv[1];
    if (cmd == "--version") {
        std::cout << "rdm_cli " << rdm::CoreVersion() << "\n";
        return 0;
    }
    if (cmd != "get" || argc < 3) {
        PrintUsage();
        return 2;
    }

    rdm::DownloadConfig cfg;
    cfg.url = argv[2];
    cfg.output_dir = std::filesystem::current_path();
    cfg.max_connections = 8;

    for (int i = 3; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc) {
            cfg.output_dir = std::filesystem::path(argv[++i]);
        } else if (arg == "--connections" && i + 1 < argc) {
            std::uint32_t n = 8;
            const std::string_view v = argv[++i];
            std::from_chars(v.data(), v.data() + v.size(), n);
            cfg.max_connections = n;
        } else if (arg == "--limit" && i + 1 < argc) {
            std::uint64_t rate = 0;
            const std::string_view v = argv[++i];
            std::from_chars(v.data(), v.data() + v.size(), rate);
            cfg.speed_limit_bps = rate;
        } else if (arg == "--sha256" && i + 1 < argc) {
            cfg.expected_checksum = std::string("sha256:") + argv[++i];
        } else if (arg == "--sink" && i + 1 < argc) {
            const std::string_view v = argv[++i];
            if (v == "null") {
                cfg.null_sink = true;
            } else {
                PrintUsage();
                return 2;
            }
        } else {
            PrintUsage();
            return 2;
        }
    }

    auto ctx_res = rdm::IoContext::Create();
    if (!ctx_res.has_value()) {
        std::cerr << ctx_res.error().ToString() << "\n";
        return 1;
    }
    auto ctx = std::move(*ctx_res);
    rdm::AsyncDnsResolver dns(*ctx);
    rdm::BufferPool pool;

    auto task = rdm::DownloadTask::Create(*ctx, dns, pool, cfg);
    std::promise<rdm::Result<std::filesystem::path>> done_p;
    auto done_f = done_p.get_future();
    task->Start([&](rdm::Result<std::filesystem::path> res) { done_p.set_value(std::move(res)); });

    while (done_f.wait_for(std::chrono::milliseconds(250)) != std::future_status::ready) {
        const auto snap = task->Snapshot();
        if (snap.total_size.has_value() && *snap.total_size > 0) {
            const double pct = (100.0 * static_cast<double>(snap.downloaded_bytes)) /
                               static_cast<double>(*snap.total_size);
            std::cerr << "\r" << snap.downloaded_bytes << "/" << *snap.total_size << " ("
                      << static_cast<int>(pct) << "%) " << (snap.speed_bps / 1024) << " KiB/s"
                      << std::flush;
        }
    }

    const auto result = done_f.get();
    task.reset();
    ctx->Stop();

    if (!result.has_value()) {
        std::cerr << "\nError: " << result.error().message << "\n";
        return 1;
    }
    if (cfg.null_sink) {
        std::cout << "Completed (null sink)\n";
    } else {
        std::cout << "Saved: " << result->string() << "\n";
    }
    return 0;
}
