#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/result.hpp"
#include "engine/buffer_pool.hpp"
#include "engine/download_task.hpp"
#include "engine/library_store.hpp"
#include "engine/queue.hpp"
#include "engine/rate_limiter.hpp"
#include "engine/scheduler.hpp"
#include "engine/settings.hpp"
#include "engine/snapshot.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"

namespace rdm {

struct EngineOptions {
    std::size_t io_workers{0};
    std::size_t buffer_pool_bytes{BufferPool::kDefaultMaxTotalBytes};
    std::filesystem::path default_download_dir;
    bool load_persisted_state{true};
};

struct AddDownloadRequest {
    std::string url;
    std::vector<std::string> mirrors;
    std::string filename;
    std::string category;
    std::filesystem::path save_dir;
    DownloadPriority priority{DownloadPriority::Normal};
    std::uint32_t max_connections{0}; // 0 -> settings default
    std::uint64_t speed_limit_bps{0};
    std::string checksum;
    std::string referer;
    std::string cookies;
    std::string user_agent;
    std::string username;
    std::string password;
    std::vector<std::pair<std::string, std::string>> extra_headers;
    std::optional<ProxyConfig> proxy_override;
    TlsConfig tls_override;
    bool start_immediately{true};
    bool null_sink{false};
};

struct DownloadPropertiesPatch {
    std::string url;
    std::string referer;
    std::string cookies;
    std::string checksum;
    std::string category;
    DownloadPriority priority{DownloadPriority::Normal};
    std::uint64_t speed_limit_bps{0};
    std::uint32_t max_connections{8};
};

class Engine {
public:
    using WakeCallback = std::function<void()>;
    using CompletionCallback = std::function<void(DownloadId, Result<std::filesystem::path>)>;
    using PostActionCallback = std::function<void(PostQueueAction, std::string)>;

    ~Engine() noexcept;

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    [[nodiscard]] static Result<std::unique_ptr<Engine>> Create(std::filesystem::path state_dir,
                                                                EngineOptions opts = {});

    void SetWakeCallback(WakeCallback cb);
    void SetCompletionCallback(CompletionCallback cb);
    void SetPostActionCallback(PostActionCallback cb);

    [[nodiscard]] Result<DownloadId> AddDownload(AddDownloadRequest req);
    [[nodiscard]] Result<void> Pause(DownloadId id);
    [[nodiscard]] Result<void> Resume(DownloadId id);
    [[nodiscard]] Result<void> Cancel(DownloadId id, bool delete_files = false);
    [[nodiscard]] Result<void> Remove(DownloadId id, bool delete_files = false);
    [[nodiscard]] Result<void> RefreshUrl(DownloadId id, std::string new_url);
    [[nodiscard]] Result<void> RefreshDownloadAddress(DownloadId id, std::string new_url,
                                                     std::string referer, std::string cookies,
                                                     std::string user_agent);
    [[nodiscard]] Result<void> UpdateDownloadProperties(DownloadId id,
                                                        DownloadPropertiesPatch patch);
    [[nodiscard]] Result<void> SetDownloadPriority(DownloadId id, DownloadPriority priority);
    [[nodiscard]] Result<void> MoveQueuedToFront(DownloadId id);
    [[nodiscard]] Result<void> MoveQueuedUp(DownloadId id);
    [[nodiscard]] Result<void> MoveQueuedDown(DownloadId id);
    [[nodiscard]] Result<void> MoveQueuedToBottom(DownloadId id);
    [[nodiscard]] Result<void> SetDownloadSpeedLimit(DownloadId id, std::uint64_t bps);
    [[nodiscard]] Result<void> SetDownloadMaxConnections(DownloadId id, std::uint32_t conns);
    [[nodiscard]] std::optional<DownloadRecord> GetDownloadRecord(DownloadId id) const;

    void PauseAll();
    void StartQueue();
    void StopQueue();
    // Counts failed downloads requeued, including those still waiting to start.
    [[nodiscard]] std::size_t RetryAllFailed();
    void DeleteCompleted();

    void SubscribeDetail(DownloadId id, bool subscribe);
    void ProbeUrl(std::string url, TlsConfig tls, std::function<void(Result<ProbeResult>)> cb,
                  std::string referer = {}, std::string cookies = {}, std::string user_agent = {});

    [[nodiscard]] AppSettings Settings() const;
    [[nodiscard]] Result<void> UpdateSettings(AppSettings next);

    [[nodiscard]] std::shared_ptr<const EngineSnapshot> Snapshot() const;
    void Stop() noexcept;

private:
    struct PendingLaunch {
        DownloadId id{0};
        std::shared_ptr<DownloadTask> task;
        std::uint64_t epoch{0};
    };

    struct ManagedItem {
        DownloadRecord record;
        std::shared_ptr<DownloadTask> task;
        std::optional<ProxyConfig> proxy_override;
        TlsConfig tls_override;
        std::string username;
        std::string password;
        std::vector<std::pair<std::string, std::string>> extra_headers;
        bool null_sink{false};
        bool refresh_pending{false};
        std::size_t stops_in_flight{0};
    };

    Engine(std::filesystem::path state_dir, std::unique_ptr<IoContext> io,
           std::size_t buffer_pool_bytes, AppSettings settings);

    using QueueMove = bool (DownloadQueue::*)(DownloadId) noexcept;
    [[nodiscard]] Result<void> MoveQueued(DownloadId id, QueueMove move);
    void DispatchQueue();
    void PumpQueueLocked(std::vector<PendingLaunch>& to_start);
    void LaunchItemTask(const PendingLaunch& launch);
    void OnTaskDone(DownloadId id, const std::shared_ptr<DownloadTask>& source,
                    std::uint64_t epoch, Result<std::filesystem::path> res);
    void RebuildSnapshot(bool force_notify);
    void ArmPeriodicTick();
    void RestoreLibrary(LoadedLibrary library);
    void SaveLibraryNow();

    std::filesystem::path state_dir_;
    std::unique_ptr<IoContext> io_;
    AsyncDnsResolver dns_;
    BufferPool pool_;
    HttpConnectionPool probe_pool_;
    RateLimiter global_limiter_;
    QueueScheduler scheduler_;

    mutable std::mutex mutex_;
    AppSettings settings_;
    DownloadQueue queue_;
    bool queue_running_{false};
    DownloadId next_id_{1};
    std::map<DownloadId, ManagedItem> items_;
    std::set<DownloadId> subscribed_ids_;
    std::shared_ptr<const EngineSnapshot> snapshot_;
    std::uint64_t snapshot_seq_{1};
    std::chrono::steady_clock::time_point last_wake_{};
    bool library_dirty_{false};
    std::chrono::steady_clock::time_point last_save_{};

    WakeCallback wake_cb_;
    CompletionCallback completion_cb_;
    PostActionCallback post_action_cb_;

    std::shared_ptr<IoOp> tick_op_;
    std::atomic<bool> stopping_{false};
};

} // namespace rdm
