#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "base/result.hpp"
#include "engine/buffer_pool.hpp"
#include "engine/disk_writer.hpp"
#include "engine/rate_limiter.hpp"
#include "engine/retry_policy.hpp"
#include "engine/segment_table.hpp"
#include "engine/speed_meter.hpp"
#include "http/connection.hpp"
#include "http/connection_pool.hpp"
#include "os/dns.hpp"
#include "os/iocp.hpp"

namespace rdm {

enum class TaskState : std::uint8_t {
    Queued = 0,
    Starting = 1,
    Downloading = 2,
    Paused = 3,
    Verifying = 4,
    Completed = 5,
    Failed = 6,
    Cancelled = 7
};

struct SegmentProgress {
    SegmentId id{0};
    std::uint64_t begin{0};
    std::uint64_t cursor{0};
    std::uint64_t end{0};
};

struct TaskSnapshot {
    TaskState state{TaskState::Queued};
    std::string final_url;
    std::string filename;
    std::filesystem::path part_path;
    std::filesystem::path final_path;
    std::optional<std::uint64_t> total_size;
    std::uint64_t downloaded_bytes{0};
    std::uint64_t durable_bytes{0};
    std::uint64_t speed_bps{0};
    std::optional<std::uint64_t> eta_seconds;
    bool resumable{false};
    std::uint32_t active_connections{0};
    std::uint32_t max_connections{0};
    std::vector<SegmentProgress> segments;
    std::optional<Error> last_error;
};

struct ProbeResult {
    std::string final_url;
    std::string suggested_filename;
    std::optional<std::uint64_t> total_size;
    bool resumable{false};
    std::string etag;
    std::string last_modified;
};

struct DownloadConfig {
    std::string url;
    std::vector<std::string> mirrors;
    std::filesystem::path output_dir;
    std::string preferred_filename;
    std::filesystem::path resume_part_path;
    std::uint32_t max_connections{8};
    std::uint64_t speed_limit_bps{0};
    RateLimiter* global_limiter{nullptr};
    ProxyConfig proxy;
    TlsConfig tls;
    RetryPolicy retry_policy;
    std::string user_agent{"RapidDownloadManager/0.0.1"};
    std::string referer;
    std::string cookies;
    std::string username;
    std::string password;
    std::vector<std::pair<std::string, std::string>> extra_headers;
    std::string expected_checksum; // e.g. "sha256:<hex>", "sha1:<hex>", "md5:<hex>"
    bool null_sink{false};
    bool restart_on_resource_change{true};
    bool validate_refreshed_address{false};
    std::chrono::milliseconds stall_timeout{std::chrono::seconds(15)};
    std::chrono::milliseconds rate_limit_recovery_interval{std::chrono::seconds(30)};
};

class DownloadTask : public std::enable_shared_from_this<DownloadTask> {
public:
    using DoneCallback = std::function<void(Result<std::filesystem::path>)>;

    ~DownloadTask() noexcept;

    [[nodiscard]] static std::shared_ptr<DownloadTask> Create(
        IoContext& ctx, AsyncDnsResolver& dns, BufferPool& pool, DownloadConfig config);

    static void Probe(IoContext& ctx, HttpConnectionPool& conn_pool, const DownloadConfig& config,
                      std::function<void(Result<ProbeResult>)> cb);

    [[nodiscard]] std::uint64_t PrepareLaunch() noexcept;
    bool Start(DoneCallback on_done = nullptr,
               std::optional<std::uint64_t> expected_epoch = std::nullopt);
    void Pause();
    void Resume(DoneCallback on_done = nullptr);
    void Cancel(bool delete_files = false);

    // Replaces URL (including mirrors) after link expiration (403/410) while keeping .part.
    [[nodiscard]] Result<void> RefreshUrl(std::string new_url);
    void RefreshAddress(std::string url, std::string referer, std::string cookies,
                        std::string user_agent);
    [[nodiscard]] Result<void> UpdateTransferMetadata(std::string new_url, std::string referer,
                                                      std::string cookies, std::string checksum);

    void SetSpeedLimit(std::uint64_t bytes_per_sec) noexcept;
    void SetMaxConnections(std::uint32_t max_conns) noexcept;

    [[nodiscard]] TaskSnapshot Snapshot() const;

private:
    friend class Engine;
    struct ActiveWorker;
    struct LaunchTimer;

    [[nodiscard]] std::optional<std::uint64_t> InvalidateForPause() noexcept;
    [[nodiscard]] std::uint64_t InvalidateLaunch() noexcept;
    [[nodiscard]] bool IsLaunchCurrent(std::uint64_t epoch) const noexcept;
    [[nodiscard]] bool IsTransferCurrentLocked(std::uint64_t epoch) const noexcept;
    void Pause(std::optional<std::uint64_t> stop_epoch);
    void Cancel(bool delete_files, std::optional<std::uint64_t> stop_epoch);

    DownloadTask(IoContext& ctx, AsyncDnsResolver& dns, BufferPool& pool, DownloadConfig config);

    void StartFreshOrResume(std::uint64_t epoch);
    void LaunchInitialProbeGet(std::uint64_t epoch);
    void PublishRequest(const std::shared_ptr<ActiveWorker>& worker,
                        std::shared_ptr<HttpStreamRequest> request);
    void RestartChangedResource(std::uint64_t epoch);
    void ConfigureTransfer(HttpStreamOptions& options);
    void SpawnSegmentedWorkers(std::optional<std::uint64_t> expected_epoch = std::nullopt);
    void LaunchWorkerForSegment(Segment seg, std::size_t mirror_idx, std::uint64_t epoch);
    [[nodiscard]] bool FlushWorkerStaging(const std::shared_ptr<ActiveWorker>& w,
                                          bool wait_if_full);
    void OnWorkerFinished(const std::shared_ptr<ActiveWorker>& w, Result<void> res,
                          std::optional<int> http_status, std::optional<std::uint32_t> retry_after);
    void ScheduleRetry(std::optional<std::uint32_t> retry_after, std::uint64_t epoch);
    void ArmCheckpointTimer(std::uint64_t epoch);
    void SaveCheckpointNow(std::optional<std::uint64_t> expected_epoch = std::nullopt);
    void CheckCompletion();
    void FinalizeDownload();
    void FailTask(Error err, std::optional<std::uint64_t> expected_epoch = std::nullopt);

    std::string ActiveUrl(std::size_t mirror_idx) const;
    std::filesystem::path CtlPathForPart(const std::filesystem::path& part) const;

    IoContext& ctx_;
    BufferPool& pool_;
    HttpConnectionPool conn_pool_;
    DownloadConfig config_;
    RateLimiter rate_limiter_;
    SpeedMeter speed_meter_;

    mutable std::mutex mutex_;
    TaskState state_{TaskState::Queued};
    std::uint64_t launch_epoch_{0};
    std::string final_url_;
    std::string filename_;
    std::filesystem::path part_path_;
    std::filesystem::path final_path_;
    std::optional<std::uint64_t> total_size_;
    std::string etag_;
    std::string last_modified_;
    bool resumable_{false};
    bool validating_refresh_{false};
    bool use_if_match_{false};
    std::uint32_t adaptive_max_conns_{8};
    std::chrono::steady_clock::time_point last_rate_limit_or_recovery_{};
    std::chrono::steady_clock::time_point retry_not_before_{};
    std::uint32_t consecutive_failures_{0};
    std::size_t current_mirror_idx_{0};
    std::uint64_t seq_written_offset_{0};

    std::unique_ptr<SegmentTable> segments_;
    std::shared_ptr<DiskWriter> disk_writer_;
    std::vector<std::shared_ptr<ActiveWorker>> workers_;
    std::optional<Error> last_error_;
    DoneCallback done_cb_;
    bool finalizing_{false};
    bool cancel_delete_files_{false};

    std::shared_ptr<IoOp> checkpoint_timer_op_;
    std::shared_ptr<IoOp> retry_timer_op_;
    std::atomic<bool> alive_{true};
};

} // namespace rdm
