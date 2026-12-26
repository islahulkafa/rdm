#include <charconv>
#include <chrono>
#include <filesystem>
#include <format>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "base/log.hpp"
#include "base/version.hpp"
#include "engine/download_task.hpp"
#include "os/crash_handler.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"
#include "os/paths.hpp"

namespace {

class CliCrashSession {
public:
    CliCrashSession() noexcept {
        try {
            rdm::InstallCrashHandler(rdm::ResolveStateDirectory(), rdm::CoreVersion());
            active_ = true;
            rdm::GlobalLogger().SetSink([](const rdm::LogEntry&) noexcept {
                try {
                    static std::mutex snapshot_mutex;
                    std::scoped_lock lock(snapshot_mutex);
                    rdm::UpdateCrashLogSnapshot(rdm::GlobalLogger().RedactedTail());
                } catch (...) {
                    return; // Preserve the last published snapshot.
                }
            });
            rdm::TryLog(rdm::LogLevel::Info, "cli", "Download session started");
        } catch (...) {
            return; // Diagnostics must not prevent a download.
        }
    }

    ~CliCrashSession() {
        if (!active_) {
            return;
        }
        rdm::UninstallCrashHandler();
        try {
            rdm::GlobalLogger().SetSink({});
        } catch (...) {
            return; // Crash capture has already been disarmed.
        }
    }

    CliCrashSession(const CliCrashSession&) = delete;
    CliCrashSession& operator=(const CliCrashSession&) = delete;
    CliCrashSession(CliCrashSession&&) = delete;
    CliCrashSession& operator=(CliCrashSession&&) = delete;

private:
    bool active_{false};
};

void LogCliError(std::string_view operation, int code, int detail = 0) noexcept {
    rdm::TryLog(rdm::LogLevel::Error, "cli", "{} (code {}, detail {})", operation, code, detail);
}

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
    cfg.max_connections = 8;
    bool use_current_directory = true;

    for (int i = 3; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--out" && i + 1 < argc) {
            cfg.output_dir = std::filesystem::path(argv[++i]);
            use_current_directory = false;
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

    const CliCrashSession crash_session;
    if (use_current_directory) {
        std::error_code ec;
        cfg.output_dir = std::filesystem::current_path(ec);
        if (ec) {
            LogCliError("Current directory unavailable", ec.value());
            std::cerr << "Unable to resolve the current directory: " << ec.message() << "\n";
            return 1;
        }
    }

    auto ctx_res = rdm::IoContext::Create();
    if (!ctx_res.has_value()) {
        const auto& error = ctx_res.error();
        LogCliError("I/O initialization failed", static_cast<int>(error.code), error.detail_code);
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
