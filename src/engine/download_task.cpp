#include "engine/download_task.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <thread>

#include "base/log.hpp"
#include "base/utf.hpp"
#include "engine/checksum.hpp"
#include "engine/file_naming.hpp"
#include "engine/resume_file.hpp"
#include "http/content_disposition.hpp"
#include "os/file_io.hpp"
#include "os/paths.hpp"

namespace rdm {

namespace {

constexpr std::uint64_t kMaxDrainOnStealBytes = 256ULL * 1024ULL;
constexpr std::size_t kStagingFlushBytes = 1024ULL * 1024ULL;

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

} // namespace

struct DownloadTask::ActiveWorker {
    Segment segment{};
    std::uint64_t epoch{0};
    std::size_t mirror_idx{0};
    bool is_probe_get{false};
    bool header_accepted{false};
    std::optional<int> http_status;
    std::optional<std::uint32_t> retry_after;
    bool resource_changed{false};
    bool if_match_request{false};
    bool retry_with_if_match{false};
    bool unusable_conditional_range{false};
    bool flushing{false};
    std::uint64_t write_offset{0};
    std::uint64_t excess_drained{0};
    std::vector<std::byte> staging;
    std::shared_ptr<HttpStreamRequest> request;
};

struct DownloadTask::LaunchTimer : IoOp {
    std::uint64_t epoch{0};
};

DownloadTask::DownloadTask(IoContext& ctx, AsyncDnsResolver& dns, BufferPool& pool,
                           DownloadConfig config)
    : ctx_(ctx),
      pool_(pool),
      conn_pool_(ctx, dns),
      config_(std::move(config)),
      rate_limiter_(config_.speed_limit_bps, DefaultClock(), config_.global_limiter),
      speed_meter_(DefaultClock()),
      validating_refresh_(config_.validate_refreshed_address),
      adaptive_max_conns_(std::clamp<std::uint32_t>(config_.max_connections, 1U, 32U)) {
    config_.max_connections = adaptive_max_conns_;
    final_url_ = config_.url;
}

DownloadTask::~DownloadTask() noexcept {
    alive_.store(false, std::memory_order_release);
    if (checkpoint_timer_op_) {
        checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
    }
    if (retry_timer_op_) {
        retry_timer_op_->cancelled.store(true, std::memory_order_release);
    }
    for (auto& w : workers_) {
        if (w && w->request) {
            w->request->Cancel();
        }
    }
    workers_.clear();
    if (disk_writer_) {
        disk_writer_->Close();
    }
    conn_pool_.Clear();
}

std::shared_ptr<DownloadTask> DownloadTask::Create(IoContext& ctx, AsyncDnsResolver& dns,
                                                   BufferPool& pool, DownloadConfig config) {
    return std::shared_ptr<DownloadTask>(
        new DownloadTask(ctx, dns, pool, std::move(config)));
}

void DownloadTask::Probe(IoContext& ctx, HttpConnectionPool& conn_pool, const DownloadConfig& config,
                         std::function<void(Result<ProbeResult>)> cb) {
    auto url_res = Url::Parse(config.url);
    if (!url_res.has_value()) {
        cb(std::unexpected(url_res.error()));
        return;
    }

    HttpStreamOptions opts;
    opts.method = "HEAD";
    opts.url = *url_res;
    opts.user_agent = config.user_agent;
    opts.referer = config.referer;
    opts.initial_cookies = config.cookies;
    opts.username = config.username;
    opts.password = config.password;
    opts.extra_headers = config.extra_headers;
    opts.proxy = config.proxy;
    opts.tls = config.tls;
    opts.stall_timeout = config.stall_timeout;

    auto result = std::make_shared<ProbeResult>();
    auto shared_cb = std::make_shared<std::function<void(Result<ProbeResult>)>>(std::move(cb));
    auto got_headers = std::make_shared<bool>(false);

    HttpStreamRequest::Start(
        ctx, conn_pool, std::move(opts),
        [result, got_headers](const HttpResponseHead& head, const Url& eff_url) -> bool {
            *got_headers = true;
            result->final_url = eff_url.Canonical();
            if (auto cd = ParseContentDisposition(head.Header("Content-Disposition"))) {
                result->suggested_filename = SanitizeFilename(*cd);
            } else {
                result->suggested_filename = SanitizeFilename(eff_url.SuggestedFilename());
            }
            result->total_size = head.content_length;
            const auto ar = ToLowerAscii(head.Header("Accept-Ranges"));
            result->resumable = (ar.find("bytes") != std::string::npos) || head.status_code == 206;
            result->etag = std::string(head.Header("ETag"));
            result->last_modified = std::string(head.Header("Last-Modified"));
            return true;
        },
        [](std::span<const std::byte>) { return FlowDecision::Stop; },
        [result, got_headers, shared_cb](Result<void> done) {
            if (!done.has_value()) {
                (*shared_cb)(std::unexpected(done.error()));
                return;
            }
            if (!*got_headers) {
                (*shared_cb)(MakeError(ErrorCode::ProtocolError, "Probe received no headers"));
                return;
            }
            (*shared_cb)(*result);
        });
}

std::string DownloadTask::ActiveUrl(std::size_t mirror_idx) const {
    if (mirror_idx == 0 || mirror_idx > config_.mirrors.size()) {
        return config_.url;
    }
    return config_.mirrors[mirror_idx - 1];
}

std::filesystem::path DownloadTask::CtlPathForPart(const std::filesystem::path& part) const {
    std::filesystem::path p = part;
    p += L".ctl";
    return p;
}

std::uint64_t DownloadTask::PrepareLaunch() noexcept {
    std::scoped_lock lock(mutex_);
    return ++launch_epoch_;
}

std::optional<std::uint64_t> DownloadTask::InvalidateForPause() noexcept {
    std::scoped_lock lock(mutex_);
    if (state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
        state_ == TaskState::Verifying) {
        return std::nullopt;
    }
    return ++launch_epoch_;
}

std::uint64_t DownloadTask::InvalidateLaunch() noexcept {
    std::scoped_lock lock(mutex_);
    return ++launch_epoch_;
}

bool DownloadTask::IsLaunchCurrent(std::uint64_t epoch) const noexcept {
    std::scoped_lock lock(mutex_);
    return launch_epoch_ == epoch;
}

bool DownloadTask::IsTransferCurrentLocked(std::uint64_t epoch) const noexcept {
    return launch_epoch_ == epoch &&
           (state_ == TaskState::Starting || state_ == TaskState::Downloading);
}

bool DownloadTask::Start(DoneCallback on_done, std::optional<std::uint64_t> expected_epoch) {
    std::uint64_t epoch = 0;
    {
        std::scoped_lock lock(mutex_);
        if (expected_epoch && *expected_epoch != launch_epoch_) {
            return false;
        }
        epoch = expected_epoch ? *expected_epoch : ++launch_epoch_;
        if (on_done) {
            done_cb_ = std::move(on_done);
        }
        state_ = TaskState::Starting;
        last_error_.reset();
        finalizing_ = false;
        consecutive_failures_ = 0;
        use_if_match_ = false;
        adaptive_max_conns_ = config_.max_connections;
        last_rate_limit_or_recovery_ = std::chrono::steady_clock::now();
        retry_not_before_ = {};
        speed_meter_.Reset();
    }
    ArmCheckpointTimer(epoch);
    StartFreshOrResume(epoch);
    return true;
}

void DownloadTask::Resume(DoneCallback on_done) {
    (void)Start(std::move(on_done));
}

void DownloadTask::Pause() {
    Pause(std::nullopt);
}

void DownloadTask::Pause(std::optional<std::uint64_t> stop_epoch) {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    std::vector<std::shared_ptr<ActiveWorker>> to_flush;
    {
        std::scoped_lock lock(mutex_);
        if (stop_epoch && *stop_epoch != launch_epoch_) {
            return;
        }
        if (state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
            state_ == TaskState::Verifying) {
            return;
        }
        const auto epoch = stop_epoch ? *stop_epoch : ++launch_epoch_;
        stop_epoch = epoch;
        if (state_ == TaskState::Paused) {
            return;
        }
        state_ = TaskState::Paused;
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        to_flush = workers_;
        for (auto& w : workers_) {
            if (w && w->request) {
                to_cancel.push_back(w->request);
            }
        }
        workers_.clear();
    }
    for (auto& w : to_flush) {
        if (w) {
            (void)FlushWorkerStaging(w, false);
        }
    }
    for (auto& req : to_cancel) {
        req->Cancel();
    }
    std::shared_ptr<DiskWriter> writer;
    {
        std::scoped_lock lock(mutex_);
        if (*stop_epoch != launch_epoch_) {
            return;
        }
        writer = std::move(disk_writer_);
    }
    if (writer) {
        (void)writer->FlushAndWait();
    }
    conn_pool_.Clear();
    SaveCheckpointNow();
    if (writer) {
        writer->Close();
    }
}

void DownloadTask::Cancel(bool delete_files) {
    Cancel(delete_files, std::nullopt);
}

void DownloadTask::Cancel(bool delete_files, std::optional<std::uint64_t> stop_epoch) {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    std::shared_ptr<DiskWriter> writer;
    DoneCallback cb;
    std::filesystem::path part_copy;
    {
        std::scoped_lock lock(mutex_);
        if (stop_epoch && *stop_epoch != launch_epoch_) {
            return;
        }
        if (!stop_epoch) {
            ++launch_epoch_;
        }
        cancel_delete_files_ = delete_files;
        state_ = TaskState::Cancelled;
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        for (auto& w : workers_) {
            if (w && w->request) {
                to_cancel.push_back(w->request);
            }
        }
        workers_.clear();
        part_copy = part_path_.empty() ? config_.resume_part_path : part_path_;
        writer = std::move(disk_writer_);
        cb = std::move(done_cb_);
    }
    for (auto& req : to_cancel) {
        req->Cancel();
    }
    if (writer) {
        (void)writer->FlushAndWait();
        writer->Close();
    }
    conn_pool_.Clear();
    if (delete_files && !part_copy.empty()) {
        std::error_code ec;
        std::filesystem::remove(part_copy, ec);
        std::filesystem::remove(CtlPathForPart(part_copy), ec);
    }
    if (cb) {
        cb(MakeError(ErrorCode::Cancelled, "Download cancelled"));
    }
}

Result<void> DownloadTask::RefreshUrl(std::string new_url) {
    auto parsed = Url::Parse(new_url);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    std::scoped_lock lock(mutex_);
    config_.url = std::move(new_url);
    final_url_ = config_.url;
    current_mirror_idx_ = 0;
    consecutive_failures_ = 0;
    return {};
}

Result<void> DownloadTask::UpdateTransferMetadata(std::string new_url, std::string referer,
                                                  std::string cookies, std::string checksum) {
    auto parsed = Url::Parse(new_url);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    std::scoped_lock lock(mutex_);
    if (config_.url != new_url) {
        config_.url = std::move(new_url);
        final_url_ = config_.url;
        current_mirror_idx_ = 0;
        consecutive_failures_ = 0;
    }
    config_.referer = std::move(referer);
    config_.cookies = std::move(cookies);
    config_.expected_checksum = std::move(checksum);
    return {};
}

void DownloadTask::RefreshAddress(std::string url, std::string referer, std::string cookies,
                                  std::string user_agent) {
    const auto next = Url::Parse(url);
    std::scoped_lock lock(mutex_);
    const auto previous = Url::Parse(config_.url);
    if (!previous || !next || !previous->SameOrigin(*next)) {
        config_.username.clear();
        config_.password.clear();
        config_.extra_headers.clear();
    }
    validating_refresh_ = true;
    config_.url = std::move(url);
    config_.referer = std::move(referer);
    config_.cookies = std::move(cookies);
    if (!user_agent.empty()) {
        config_.user_agent = std::move(user_agent);
    }
    final_url_ = config_.url;
    current_mirror_idx_ = 0;
    consecutive_failures_ = 0;
}

void DownloadTask::ConfigureTransfer(HttpStreamOptions& options) {
    std::scoped_lock lock(mutex_);
    const auto primary = Url::Parse(config_.url);
    if (primary && primary->SameOrigin(options.url)) {
        options.referer = config_.referer;
        options.initial_cookies = config_.cookies;
        options.username = config_.username;
        options.password = config_.password;
        options.extra_headers = config_.extra_headers;
    }
    options.user_agent = config_.user_agent;
    options.proxy = config_.proxy;
    options.tls = config_.tls;
    options.rate_limiter = &rate_limiter_;
    options.stall_timeout = config_.stall_timeout;
}

void DownloadTask::SetSpeedLimit(std::uint64_t bytes_per_sec) noexcept {
    rate_limiter_.SetRate(bytes_per_sec);
}

void DownloadTask::SetMaxConnections(std::uint32_t max_conns) noexcept {
    std::scoped_lock lock(mutex_);
    config_.max_connections = std::clamp<std::uint32_t>(max_conns, 1U, 32U);
    adaptive_max_conns_ = std::min(adaptive_max_conns_, config_.max_connections);
}

void DownloadTask::StartFreshOrResume(std::uint64_t epoch) {
    std::filesystem::path resume_path;
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        if (!config_.null_sink) {
            resume_path = !config_.resume_part_path.empty() ? config_.resume_part_path : part_path_;
        }
    }
    if (!resume_path.empty()) {
        const auto ctl = CtlPathForPart(resume_path);
        auto loaded = LoadResumeFile(ctl);
        if (loaded.has_value() && loaded->has_total_size && loaded->total_size > 0) {
            // A new address without a usable If-Range validator cannot prove byte identity.
            if (loaded->etag.starts_with("W/")) {
                loaded->etag.clear();
            }
            bool refreshed = false;
            {
                std::scoped_lock lock(mutex_);
                if (!IsTransferCurrentLocked(epoch)) {
                    return;
                }
                refreshed = validating_refresh_ || loaded->original_url != config_.url;
                validating_refresh_ = refreshed;
                part_path_ = resume_path;
            }
            std::error_code ec;
            const auto part_size = std::filesystem::file_size(resume_path, ec);
            const auto ranges = loaded->durable.Ranges();
            if (ec || (!ranges.empty() && ranges.back().end > part_size)) {
                FailTask(MakeError(ErrorCode::IoError,
                                   "Partial file is missing or shorter than its saved ranges")
                             .error(), epoch);
                return;
            }
            if (refreshed && loaded->etag.empty() && loaded->last_modified.empty()) {
                {
                    std::scoped_lock lock(mutex_);
                    if (!IsTransferCurrentLocked(epoch)) {
                        return;
                    }
                    total_size_ = loaded->total_size;
                    segments_ = std::make_unique<SegmentTable>(loaded->total_size,
                                                               std::move(loaded->durable));
                }
                FailTask(MakeError(ErrorCode::ResourceChanged,
                                   "Cannot validate the refreshed address for this partial file")
                             .error(), epoch);
                return;
            }
            // A sparse EOF and compressed durable ranges can exceed the space actually used.
            const auto allocated = std::min(AllocatedBytesOnDisk(ToExtendedLengthPath(resume_path)),
                                            loaded->durable.TotalBytes());
            if (auto space = CheckAvailableDiskSpace(resume_path, loaded->total_size, allocated);
                !space) {
                FailTask(space.error(), epoch);
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                if (!IsTransferCurrentLocked(epoch)) {
                    return;
                }
            }
            auto self = shared_from_this();
            auto dw = DiskWriter::Create(
                ctx_, pool_, resume_path, false,
                [self](std::uint64_t off, std::uint64_t len) {
                    bool check = false;
                    {
                        std::scoped_lock lock(self->mutex_);
                        if (self->segments_) {
                            self->segments_->MarkDurable(off, off + len);
                            check = self->segments_->IsDurableComplete();
                        }
                    }
                    if (check) {
                        self->CheckCompletion();
                    }
                },
                [self](Error err) { self->FailTask(std::move(err)); });
            if (!dw.has_value()) {
                FailTask(dw.error(), epoch);
                return;
            }
            if (auto pre = (*dw)->Preallocate(loaded->total_size); !pre.has_value()) {
                FailTask(pre.error(), epoch);
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                if (!IsTransferCurrentLocked(epoch)) {
                    return;
                }
                final_path_ = std::move(resume_path);
                final_path_.replace_extension(L"");
                filename_ = WideToUtf8(final_path_.filename().wstring()).value_or("download");
                total_size_ = loaded->total_size;
                etag_ = loaded->etag;
                last_modified_ = loaded->last_modified;
                final_url_ = !refreshed && !loaded->final_url.empty()
                                 ? loaded->final_url
                                 : config_.url;
                resumable_ = true;
                disk_writer_ = std::move(*dw);
                segments_ = std::make_unique<SegmentTable>(loaded->total_size,
                                                           std::move(loaded->durable));
                state_ = TaskState::Downloading;
            }
            CheckCompletion();
            SpawnSegmentedWorkers();
            return;
        }
    }

    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        validating_refresh_ = false;
    }
    LaunchInitialProbeGet(epoch);
}

void DownloadTask::LaunchInitialProbeGet(std::uint64_t epoch) {
    std::string url_str;
    std::size_t mirror_idx = 0;
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        mirror_idx = current_mirror_idx_;
        url_str = ActiveUrl(mirror_idx);
    }
    auto url_res = Url::Parse(url_str);
    if (!url_res.has_value()) {
        FailTask(url_res.error(), epoch);
        return;
    }

    auto w = std::make_shared<ActiveWorker>();
    w->is_probe_get = true;
    w->epoch = epoch;
    w->mirror_idx = mirror_idx;
    w->staging.reserve(kStagingFlushBytes);

    HttpStreamOptions opts;
    opts.method = "GET";
    opts.url = *url_res;
    opts.range = ByteRange{0, 0}; // Sends "Range: bytes=0-"
    ConfigureTransfer(opts);

    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        workers_.push_back(w);
    }

    auto self = shared_from_this();
    auto request = HttpStreamRequest::Start(
        ctx_, conn_pool_, std::move(opts),
        [self, w](const HttpResponseHead& head, const Url& eff_url) -> bool {
            w->http_status = head.status_code;
            w->retry_after = ParseRetryAfterSeconds(head.Header("Retry-After"));
            if (head.status_code != 200 && head.status_code != 206) {
                return false;
            }

            {
                std::scoped_lock lock(self->mutex_);
                if (!self->IsTransferCurrentLocked(w->epoch) ||
                    !std::ranges::contains(self->workers_, w)) {
                    return false;
                }
            }
            std::string chosen_name = self->config_.preferred_filename;
            if (chosen_name.empty()) {
                if (auto cd = ParseContentDisposition(head.Header("Content-Disposition"))) {
                    chosen_name = *cd;
                } else {
                    chosen_name = eff_url.SuggestedFilename();
                }
            }
            chosen_name = SanitizeFilename(chosen_name);
            const std::filesystem::path target =
                ResolveUniquePath(self->config_.output_dir, chosen_name);
            std::filesystem::path part = target;
            part += L".part";

            const auto declared_size = head.status_code == 206
                                           ? (head.content_range ? head.content_range->total
                                                                 : std::nullopt)
                                           : head.content_length;
            if (!self->config_.null_sink && declared_size) {
                if (auto space = CheckAvailableDiskSpace(part, *declared_size); !space) {
                    self->FailTask(space.error(), w->epoch);
                    return false;
                }
            }
            {
                std::scoped_lock lock(self->mutex_);
                if (!self->IsTransferCurrentLocked(w->epoch) ||
                    !std::ranges::contains(self->workers_, w)) {
                    return false;
                }
            }

            auto dw = DiskWriter::Create(
                self->ctx_, self->pool_, part, self->config_.null_sink,
                [self](std::uint64_t off, std::uint64_t len) {
                    bool check = false;
                    {
                        std::scoped_lock lock(self->mutex_);
                        if (self->segments_) {
                            self->segments_->MarkDurable(off, off + len);
                            check = self->segments_->IsDurableComplete();
                        }
                    }
                    if (check) {
                        self->CheckCompletion();
                    }
                },
                [self](Error err) { self->FailTask(std::move(err)); });
            if (!dw.has_value()) {
                self->FailTask(dw.error(), w->epoch);
                return false;
            }

            bool spawn_more = false;
            if (head.status_code == 206 && head.content_range.has_value() &&
                head.content_range->total.has_value()) {
                const std::uint64_t total = *head.content_range->total;
                if (total > 0) {
                    if (auto pre = (*dw)->Preallocate(total); !pre.has_value()) {
                        self->FailTask(pre.error(), w->epoch);
                        return false;
                    }
                }
                std::scoped_lock lock(self->mutex_);
                if (!self->IsTransferCurrentLocked(w->epoch) ||
                    !std::ranges::contains(self->workers_, w)) {
                    return false;
                }
                self->final_url_ = eff_url.Canonical();
                self->filename_ = chosen_name;
                self->final_path_ = target;
                self->part_path_ = part;
                self->total_size_ = total;
                self->etag_ = std::string(head.Header("ETag"));
                self->last_modified_ = std::string(head.Header("Last-Modified"));
                self->resumable_ = true;
                self->disk_writer_ = std::move(*dw);
                self->segments_ = std::make_unique<SegmentTable>(total);
                if (total > 0) {
                    if (auto seg = self->segments_->Acquire()) {
                        w->segment = *seg;
                        w->write_offset = seg->begin;
                    }
                }
                self->state_ = TaskState::Downloading;
                spawn_more = (total > 0 && self->adaptive_max_conns_ > 1);
            } else {
                if (head.content_length.has_value() && *head.content_length > 0) {
                    if (auto pre = (*dw)->Preallocate(*head.content_length); !pre.has_value()) {
                        self->FailTask(pre.error(), w->epoch);
                        return false;
                    }
                }
                std::scoped_lock lock(self->mutex_);
                if (!self->IsTransferCurrentLocked(w->epoch) ||
                    !std::ranges::contains(self->workers_, w)) {
                    return false;
                }
                self->final_url_ = eff_url.Canonical();
                self->filename_ = chosen_name;
                self->final_path_ = target;
                self->part_path_ = part;
                self->total_size_ = head.content_length;
                self->resumable_ = false;
                self->seq_written_offset_ = 0;
                self->disk_writer_ = std::move(*dw);
                self->state_ = TaskState::Downloading;
            }

            w->header_accepted = true;
            if (spawn_more) {
                self->SpawnSegmentedWorkers();
            }
            return true;
        },
        [self, w](std::span<const std::byte> data) -> FlowDecision {
            self->speed_meter_.AddBytes(data.size());
            bool need_flush = false;
            bool stop = false;
            {
                std::scoped_lock lock(self->mutex_);
                if (self->state_ != TaskState::Downloading ||
                    !self->IsTransferCurrentLocked(w->epoch)) {
                    return FlowDecision::Stop;
                }
                if (self->resumable_ && self->segments_) {
                    auto adv = self->segments_->Advance(w->segment.id, data.size());
                    const std::size_t accepted = static_cast<std::size_t>(adv.accepted_bytes);
                    if (accepted > 0) {
                        w->staging.insert(w->staging.end(), data.begin(),
                                          data.begin() + static_cast<std::ptrdiff_t>(accepted));
                    }
                    const std::size_t leftover = data.size() - accepted;
                    if (adv.finished) {
                        need_flush = !w->staging.empty();
                        if (leftover > 0) {
                            w->excess_drained += leftover;
                            if (w->excess_drained > kMaxDrainOnStealBytes) {
                                stop = true;
                            }
                        } else {
                            stop = true;
                        }
                    } else if (w->staging.size() >= kStagingFlushBytes) {
                        need_flush = true;
                    }
                } else {
                    w->staging.insert(w->staging.end(), data.begin(), data.end());
                    self->seq_written_offset_ += data.size();
                    if (w->staging.size() >= kStagingFlushBytes) {
                        need_flush = true;
                    }
                }
            }
            bool pause = false;
            if (need_flush) {
                if (!self->FlushWorkerStaging(w, !stop)) {
                    pause = !stop;
                }
            }
            if (stop) {
                return FlowDecision::Stop;
            }
            return pause ? FlowDecision::Pause : FlowDecision::Continue;
        },
        [self, w](Result<void> done) {
            self->OnWorkerFinished(w, std::move(done), w->http_status, w->retry_after);
        });
    PublishRequest(w, std::move(request));
}

void DownloadTask::PublishRequest(const std::shared_ptr<ActiveWorker>& worker,
                                  std::shared_ptr<HttpStreamRequest> request) {
    {
        std::scoped_lock lock(mutex_);
        if (IsTransferCurrentLocked(worker->epoch) && std::ranges::contains(workers_, worker)) {
            worker->request = std::move(request);
            return;
        }
    }
    request->Cancel();
}

void DownloadTask::SpawnSegmentedWorkers(std::optional<std::uint64_t> expected_epoch) {
    std::vector<Segment> to_spawn;
    std::size_t mirror_idx = 0;
    std::uint64_t epoch = 0;
    {
        std::scoped_lock lock(mutex_);
        if ((expected_epoch && *expected_epoch != launch_epoch_) ||
            state_ != TaskState::Downloading || !resumable_ || !segments_ ||
            std::chrono::steady_clock::now() < retry_not_before_) {
            return;
        }
        mirror_idx = current_mirror_idx_;
        epoch = launch_epoch_;
        // Validate a replacement URL before allowing parallel writes to the partial file.
        const auto limit = validating_refresh_ ? 1U : adaptive_max_conns_;
        while (workers_.size() + to_spawn.size() < limit) {
            auto seg = segments_->AcquireOrSplit();
            if (!seg.has_value()) {
                break;
            }
            to_spawn.push_back(*seg);
        }
    }
    for (const auto& seg : to_spawn) {
        LaunchWorkerForSegment(seg, mirror_idx, epoch);
    }
}

void DownloadTask::LaunchWorkerForSegment(Segment seg, std::size_t mirror_idx,
                                          std::uint64_t epoch) {
    std::string url_str;
    {
        std::scoped_lock lock(mutex_);
        url_str = ActiveUrl(mirror_idx);
    }
    auto url_res = Url::Parse(url_str);
    if (!url_res.has_value()) {
        std::scoped_lock lock(mutex_);
        if (segments_) {
            segments_->Release(seg.id);
        }
        return;
    }

    auto w = std::make_shared<ActiveWorker>();
    w->segment = seg;
    w->epoch = epoch;
    w->mirror_idx = mirror_idx;
    w->write_offset = seg.cursor;
    w->staging.reserve(kStagingFlushBytes);

    HttpStreamOptions opts;
    opts.method = "GET";
    opts.url = *url_res;
    opts.range = ByteRange{seg.cursor, seg.end};
    ConfigureTransfer(opts);

    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        if (state_ != TaskState::Downloading) {
            if (segments_) {
                segments_->Release(seg.id);
            }
            return;
        }
        if (use_if_match_ && !etag_.empty()) {
            w->if_match_request = true;
            std::erase_if(opts.extra_headers, [](const auto& header) {
                const auto name = ToLowerAscii(header.first);
                return name == "if-range" || name == "if-match";
            });
            opts.extra_headers.emplace_back("If-Match", etag_);
        } else if (!etag_.empty() && !etag_.starts_with("W/")) {
            opts.if_range = etag_;
        } else if (!last_modified_.empty()) {
            opts.if_range = last_modified_;
        }
        workers_.push_back(w);
    }

    auto self = shared_from_this();
    auto request = HttpStreamRequest::Start(
        ctx_, conn_pool_, std::move(opts),
        [self, w](const HttpResponseHead& head, const Url&) -> bool {
            w->http_status = head.status_code;
            w->retry_after = ParseRetryAfterSeconds(head.Header("Retry-After"));
            if (head.status_code == 200 || head.status_code == 416 ||
                (head.status_code == 412 && w->if_match_request)) {
                std::scoped_lock lock(self->mutex_);
                const auto& tag = self->etag_;
                // Some servers ignore Range with If-Range even when the strong ETag matches.
                const bool same_file = head.status_code == 200 && tag.size() >= 2 &&
                    tag.front() == '"' && tag.back() == '"' && head.Header("ETag") == tag &&
                    head.content_length && head.content_length == self->total_size_;
                w->retry_with_if_match = same_file && !w->if_match_request;
                w->unusable_conditional_range = w->if_match_request;
                w->resource_changed = !same_file;
                return false;
            }
            if (head.status_code != 206) {
                return false;
            }
            bool validated = false;
            {
                std::scoped_lock lock(self->mutex_);
                if (self->state_ != TaskState::Downloading ||
                    !self->IsTransferCurrentLocked(w->epoch) ||
                    !std::ranges::contains(self->workers_, w)) {
                    return false;
                }
                const bool use_tag = !self->etag_.empty();
                const auto actual = head.Header(use_tag ? "ETag" : "Last-Modified");
                const auto& expected = use_tag ? self->etag_ : self->last_modified_;
                if (!head.content_range || head.content_range->begin != w->segment.cursor ||
                    head.content_range->total != self->total_size_ ||
                    ((!actual.empty() || self->validating_refresh_ || w->if_match_request) &&
                     !expected.empty() && actual != expected) ||
                    (w->if_match_request && head.content_range->end != w->segment.end)) {
                    w->resource_changed = true;
                    w->unusable_conditional_range = w->if_match_request;
                    return false;
                }
                validated = self->validating_refresh_;
                self->validating_refresh_ = false;
                w->header_accepted = true;
            }
            if (validated) {
                self->SpawnSegmentedWorkers();
            }
            return true;
        },
        [self, w](std::span<const std::byte> data) -> FlowDecision {
            self->speed_meter_.AddBytes(data.size());
            bool need_flush = false;
            bool stop = false;
            {
                std::scoped_lock lock(self->mutex_);
                if (self->state_ != TaskState::Downloading || !self->segments_ ||
                    !self->IsTransferCurrentLocked(w->epoch)) {
                    return FlowDecision::Stop;
                }
                auto adv = self->segments_->Advance(w->segment.id, data.size());
                const std::size_t accepted = static_cast<std::size_t>(adv.accepted_bytes);
                if (accepted > 0) {
                    w->staging.insert(w->staging.end(), data.begin(),
                                      data.begin() + static_cast<std::ptrdiff_t>(accepted));
                }
                const std::size_t leftover = data.size() - accepted;
                if (adv.finished) {
                    need_flush = !w->staging.empty();
                    if (leftover > 0) {
                        w->excess_drained += leftover;
                        if (w->excess_drained > kMaxDrainOnStealBytes) {
                            stop = true;
                        }
                    } else {
                        stop = true;
                    }
                } else if (w->staging.size() >= kStagingFlushBytes) {
                    need_flush = true;
                }
            }
            bool pause = false;
            if (need_flush) {
                if (!self->FlushWorkerStaging(w, !stop)) {
                    pause = !stop;
                }
            }
            if (stop) {
                return FlowDecision::Stop;
            }
            return pause ? FlowDecision::Pause : FlowDecision::Continue;
        },
        [self, w](Result<void> done) {
            self->OnWorkerFinished(w, std::move(done), w->http_status, w->retry_after);
        });
    PublishRequest(w, std::move(request));
}

bool DownloadTask::FlushWorkerStaging(const std::shared_ptr<ActiveWorker>& w, bool wait_if_full) {
    std::shared_ptr<DiskWriter> dw;
    std::vector<std::byte> to_write;
    std::uint64_t off = 0;
    {
        std::scoped_lock lock(mutex_);
        if (!disk_writer_ || w->staging.empty() || w->flushing) {
            return true;
        }
        w->flushing = true;
        dw = disk_writer_;
        off = w->write_offset;
        to_write.swap(w->staging);
    }

    const bool submitted = dw->Submit(off, to_write);
    {
        std::scoped_lock lock(mutex_);
        w->flushing = false;
        if (submitted) {
            w->write_offset += to_write.size();
            return true;
        }
        if (w->staging.empty()) {
            w->staging.swap(to_write);
        } else {
            to_write.insert(to_write.end(), w->staging.begin(), w->staging.end());
            w->staging.swap(to_write);
        }
    }

    if (wait_if_full) {
        auto self = shared_from_this();
        dw->NotifyOnDrain([self, w]() {
            std::shared_ptr<HttpStreamRequest> request;
            {
                std::scoped_lock lock(self->mutex_);
                if (!self->IsTransferCurrentLocked(w->epoch)) {
                    return;
                }
                request = w->request;
            }
            (void)self->FlushWorkerStaging(w, true);
            if (request) {
                request->Resume();
            }
        });
    }
    return false;
}

void DownloadTask::OnWorkerFinished(const std::shared_ptr<ActiveWorker>& w, Result<void> res,
                                    std::optional<int> http_status,
                                    std::optional<std::uint32_t> retry_after) {
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(w->epoch) || !std::ranges::contains(workers_, w)) {
            return;
        }
    }
    if (w->header_accepted) {
        (void)FlushWorkerStaging(w, true);
    }

    bool resource_changed = false;
    bool need_retry = false;
    bool fatal_error = false;
    std::optional<Error> fatal_err;
    bool seq_complete = false;

    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(w->epoch) || std::erase(workers_, w) == 0) {
            return;
        }

        if (resumable_ && segments_) {
            segments_->Release(w->segment.id);
        }

        if (w->retry_with_if_match) {
            use_if_match_ = true;
        } else if (w->unusable_conditional_range) {
            fatal_error = true;
            fatal_err = MakeError(ErrorCode::ResourceChanged,
                                  "Server did not return a matching byte range; partial file kept")
                            .error();
        } else if (w->resource_changed && validating_refresh_) {
            fatal_error = true;
            fatal_err = MakeError(ErrorCode::ResourceChanged,
                                  "Refreshed address does not match the partial file")
                            .error();
        } else if (w->resource_changed) {
            resource_changed = true;
        } else if (!w->header_accepted && http_status.has_value()) {
            const int st = *http_status;
            if (st == 429 || st == 503) {
                adaptive_max_conns_ = std::max<std::uint32_t>(1U, adaptive_max_conns_ / 2U);
                last_rate_limit_or_recovery_ = std::chrono::steady_clock::now();
                retry_not_before_ = std::max(retry_not_before_, last_rate_limit_or_recovery_ +
                    std::chrono::seconds(retry_after.value_or(0)));
                need_retry = true;
            } else if (RetryPolicy::IsRetryableHttpStatus(st)) {
                need_retry = true;
            } else {
                // Non-retryable HTTP status (e.g. 404, 403, 410). Try next mirror if available.
                if (current_mirror_idx_ < config_.mirrors.size()) {
                    ++current_mirror_idx_;
                    need_retry = true;
                } else {
                    fatal_error = true;
                    fatal_err = MakeError(ErrorCode::HttpStatus,
                                          std::format("HTTP status {}", st), st)
                                    .error();
                }
            }
        } else if (!res.has_value() && res.error().code != ErrorCode::Cancelled) {
            if (res.error().code == ErrorCode::TlsError ||
                res.error().code == ErrorCode::DiskFull ||
                res.error().code == ErrorCode::InvalidArgument) {
                fatal_error = true;
                fatal_err = res.error();
            } else {
                need_retry = true;
                fatal_err = res.error();
            }
        } else if (!resumable_ && w->header_accepted && res.has_value()) {
            if (total_size_.has_value() && seq_written_offset_ < *total_size_) {
                need_retry = true;
            } else {
                seq_complete = true;
            }
        }
    }

    if (resource_changed) {
        RestartChangedResource(w->epoch);
        return;
    }

    if (fatal_error && fatal_err.has_value()) {
        FailTask(std::move(*fatal_err), w->epoch);
        return;
    }

    if (seq_complete) {
        FinalizeDownload();
        return;
    }

    if (resumable_) {
        bool downloaded_done = false;
        bool durable_done = false;
        {
            std::scoped_lock lock(mutex_);
            if (segments_) {
                downloaded_done = segments_->IsDownloaded();
                durable_done = segments_->IsDurableComplete();
            }
        }
        if (durable_done) {
            CheckCompletion();
            return;
        }
        if (!downloaded_done && !need_retry) {
            // Work-steal or grab next gap immediately!
            SpawnSegmentedWorkers();
            return;
        }
        if (!downloaded_done && need_retry) {
            ScheduleRetry(retry_after, w->epoch);
            return;
        }
        CheckCompletion();
        return;
    }

    if (need_retry) {
        ScheduleRetry(retry_after, w->epoch);
    }
}

void DownloadTask::RestartChangedResource(std::uint64_t epoch) {
    if (!config_.restart_on_resource_change) {
        FailTask(MakeError(ErrorCode::ResourceChanged, "Remote file changed since download started")
                     .error(), epoch);
        return;
    }
    std::vector<std::shared_ptr<ActiveWorker>> workers;
    std::shared_ptr<DiskWriter> writer;
    std::filesystem::path part;
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        state_ = TaskState::Starting;
        workers.swap(workers_);
        writer = std::move(disk_writer_);
        part = part_path_;
        segments_.reset();
        resumable_ = false;
        use_if_match_ = false;
        config_.resume_part_path.clear();
    }
    for (const auto& worker : workers) {
        if (worker->request) {
            worker->request->Cancel();
        }
    }
    if (writer) {
        writer->Close();
    }
    if (!part.empty() && !config_.null_sink) {
        std::error_code ec;
        std::filesystem::remove(part, ec);
        std::filesystem::remove(CtlPathForPart(part), ec);
    }
    LaunchInitialProbeGet(epoch);
}

void DownloadTask::ScheduleRetry(std::optional<std::uint32_t> retry_after,
                                 std::uint64_t epoch) {
    std::chrono::milliseconds delay{0};
    bool exhausted = false;
    std::optional<Error> err_to_report;
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            return;
        }
        if (consecutive_failures_ >= config_.retry_policy.max_attempts) {
            exhausted = true;
            err_to_report = last_error_.value_or(
                MakeError(ErrorCode::NetworkError, "Exceeded maximum retry attempts").error());
        } else {
            delay = config_.retry_policy.NextDelay(consecutive_failures_++, retry_after,
                                                   static_cast<std::uint64_t>(
                                                       reinterpret_cast<std::uintptr_t>(this)));
        }
    }

    if (exhausted && err_to_report.has_value()) {
        FailTask(std::move(*err_to_report), epoch);
        return;
    }

    auto self = shared_from_this();
    auto timer_op = std::make_shared<LaunchTimer>();
    timer_op->epoch = epoch;
    timer_op->user_data = this;
    timer_op->owner_ref = std::make_shared<std::pair<std::shared_ptr<DownloadTask>, std::shared_ptr<IoOp>>>(self, timer_op);
    timer_op->complete = [](IoOp* op, DWORD, DWORD) {
        auto* task = static_cast<DownloadTask*>(op->user_data);
        bool resumable = false;
        const auto epoch = static_cast<LaunchTimer*>(op)->epoch;
        {
            std::scoped_lock lock(task->mutex_);
            if (task->retry_timer_op_.get() != op || !task->IsTransferCurrentLocked(epoch)) {
                return;
            }
            resumable = task->resumable_;
        }
        if (resumable) {
            task->SpawnSegmentedWorkers(epoch);
        } else {
            task->LaunchInitialProbeGet(epoch);
        }
    };
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            timer_op->owner_ref.reset();
            return;
        }
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        retry_timer_op_ = timer_op;
        delay = std::max(delay, std::chrono::ceil<std::chrono::milliseconds>(
                                    retry_not_before_ - std::chrono::steady_clock::now()));
    }
    ctx_.ScheduleAfter(delay, timer_op.get());
    TryLog(LogLevel::Info, "download", "Download retry scheduled delay_ms={}", delay.count());
}

void DownloadTask::ArmCheckpointTimer(std::uint64_t epoch) {
    auto self = shared_from_this();
    auto timer_op = std::make_shared<LaunchTimer>();
    timer_op->epoch = epoch;
    timer_op->user_data = this;
    timer_op->owner_ref = std::make_shared<std::pair<std::shared_ptr<DownloadTask>, std::shared_ptr<IoOp>>>(self, timer_op);
    timer_op->complete = [](IoOp* op, DWORD, DWORD) {
        auto* task = static_cast<DownloadTask*>(op->user_data);
        if (!task->alive_.load(std::memory_order_acquire)) {
            return;
        }
        bool recover = false;
        TaskState st = TaskState::Queued;
        const auto epoch = static_cast<LaunchTimer*>(op)->epoch;
        {
            std::scoped_lock lock(task->mutex_);
            if (task->checkpoint_timer_op_.get() != op || !task->IsTransferCurrentLocked(epoch)) {
                return;
            }
            st = task->state_;
            const auto now = std::chrono::steady_clock::now();
            if (st == TaskState::Downloading && now >= task->retry_not_before_ &&
                task->adaptive_max_conns_ < task->config_.max_connections &&
                now - task->last_rate_limit_or_recovery_ >=
                    task->config_.rate_limit_recovery_interval) {
                ++task->adaptive_max_conns_;
                task->last_rate_limit_or_recovery_ = now;
                recover = true;
            }
        }
        if (recover) {
            task->SpawnSegmentedWorkers(epoch);
        }
        if (st == TaskState::Downloading) {
            task->SaveCheckpointNow(epoch);
        }
        if (st == TaskState::Downloading || st == TaskState::Starting) {
            task->ArmCheckpointTimer(epoch);
        }
    };
    {
        std::scoped_lock lock(mutex_);
        if (!IsTransferCurrentLocked(epoch)) {
            timer_op->owner_ref.reset();
            return;
        }
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        checkpoint_timer_op_ = timer_op;
    }
    ctx_.ScheduleAfter(std::chrono::seconds(5), timer_op.get());
}

void DownloadTask::SaveCheckpointNow(std::optional<std::uint64_t> expected_epoch) {
    ResumeState rs;
    std::shared_ptr<DiskWriter> writer;
    std::filesystem::path part;
    {
        std::scoped_lock lock(mutex_);
        if ((expected_epoch && !IsTransferCurrentLocked(*expected_epoch)) || validating_refresh_ ||
            !resumable_ || !segments_ || config_.null_sink ||
            part_path_.empty()) {
            return;
        }
        part = part_path_;
        rs.total_size = segments_->TotalSize();
        rs.has_total_size = true;
        rs.etag = etag_;
        rs.last_modified = last_modified_;
        rs.final_url = final_url_;
        rs.original_url = config_.url;
        rs.durable = segments_->Durable();
        writer = disk_writer_;
    }
    if (writer && !writer->FlushAndWait()) {
        return;
    }
    (void)SaveResumeFileAtomic(CtlPathForPart(part), rs);
}

void DownloadTask::CheckCompletion() {
    bool ready = false;
    {
        std::scoped_lock lock(mutex_);
        if (finalizing_ || state_ != TaskState::Downloading) {
            return;
        }
        if (resumable_ && segments_ && segments_->IsDurableComplete()) {
            ready = true;
        }
    }
    if (ready) {
        FinalizeDownload();
    }
}

void DownloadTask::FinalizeDownload() {
    std::shared_ptr<DiskWriter> dw;
    std::filesystem::path part;
    std::filesystem::path final_dst;
    std::string checksum;
    bool null_sink = false;
    std::uint64_t epoch = 0;
    {
        std::scoped_lock lock(mutex_);
        if (finalizing_ || state_ != TaskState::Downloading) {
            return;
        }
        finalizing_ = true;
        state_ = TaskState::Verifying;
        epoch = launch_epoch_;
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        dw = disk_writer_;
        part = part_path_;
        final_dst = final_path_;
        checksum = config_.expected_checksum;
        null_sink = config_.null_sink;
    }

    auto self = shared_from_this();
    self->conn_pool_.Clear();
    std::jthread([self, dw, part, final_dst, checksum, null_sink, epoch]() mutable {
        if (dw) {
            if (auto fl = dw->FlushAndWait(); !fl.has_value()) {
                self->FailTask(fl.error(), epoch);
                return;
            }
            dw->Close();
        }

        if (!null_sink) {
            if (!checksum.empty()) {
                if (auto vr = VerifyFileChecksum(part, checksum); !vr.has_value()) {
                    self->FailTask(vr.error(), epoch);
                    return;
                }
            }
            if (!self->IsLaunchCurrent(epoch)) {
                return;
            }
            const std::filesystem::path unique_dst =
                ResolveUniquePath(self->config_.output_dir, self->filename_);
            const auto ext_src = ToExtendedLengthPath(part);
            const auto ext_dst = ToExtendedLengthPath(unique_dst);
            if (!MoveFileExW(ext_src.c_str(), ext_dst.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                self->FailTask(MakeError(ErrorCode::IoError, "Failed to rename .part to final file",
                                         static_cast<int>(GetLastError()))
                                   .error(), epoch);
                return;
            }
            std::error_code ec;
            std::filesystem::remove(self->CtlPathForPart(part), ec);
            final_dst = unique_dst;
        }

        DoneCallback cb;
        {
            std::scoped_lock lock(self->mutex_);
            if (self->launch_epoch_ != epoch || self->state_ != TaskState::Verifying) {
                return;
            }
            self->final_path_ = final_dst;
            self->state_ = TaskState::Completed;
            cb = std::move(self->done_cb_);
        }
        if (cb) {
            cb(final_dst);
        }
    }).detach();
}

void DownloadTask::FailTask(Error err, std::optional<std::uint64_t> expected_epoch) {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    DoneCallback cb;
    {
        std::scoped_lock lock(mutex_);
        if ((expected_epoch && *expected_epoch != launch_epoch_) ||
            state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
            state_ == TaskState::Paused || state_ == TaskState::Failed) {
            return;
        }
        state_ = TaskState::Failed;
        last_error_ = err;
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        for (auto& w : workers_) {
            if (w && w->request) {
                to_cancel.push_back(w->request);
            }
        }
        workers_.clear();
        cb = std::move(done_cb_);
    }
    for (auto& req : to_cancel) {
        req->Cancel();
    }
    SaveCheckpointNow();
    if (disk_writer_) {
        disk_writer_->Close();
    }
    conn_pool_.Clear();
    if (cb) {
        cb(std::unexpected(std::move(err)));
    }
}

TaskSnapshot DownloadTask::Snapshot() const {
    std::scoped_lock lock(mutex_);
    TaskSnapshot snap;
    snap.state = state_;
    snap.final_url = final_url_;
    snap.filename = filename_;
    snap.part_path = part_path_;
    snap.final_path = final_path_;
    snap.total_size = total_size_;
    snap.resumable = resumable_;
    snap.active_connections = static_cast<std::uint32_t>(workers_.size());
    snap.max_connections = adaptive_max_conns_;
    snap.last_error = last_error_;

    if (segments_) {
        snap.downloaded_bytes = segments_->Downloaded().TotalBytes();
        snap.durable_bytes = segments_->Durable().TotalBytes();
        for (const auto& s : segments_->ActiveSegments()) {
            snap.segments.push_back(
                SegmentProgress{.id = s.id, .begin = s.begin, .cursor = s.cursor, .end = s.end});
        }
    } else {
        snap.downloaded_bytes = seq_written_offset_;
        snap.durable_bytes = seq_written_offset_;
    }

    snap.speed_bps = speed_meter_.BytesPerSecond();
    if (total_size_.has_value() && *total_size_ >= snap.downloaded_bytes) {
        snap.eta_seconds = speed_meter_.EtaSeconds(*total_size_ - snap.downloaded_bytes);
    }
    return snap;
}

} // namespace rdm
