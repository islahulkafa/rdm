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
#include "engine/file_naming.hpp"
#include "engine/resume_file.hpp"
#include "http/content_disposition.hpp"
#include "os/file_io.hpp"
#include "os/hash_cng.hpp"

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

Result<void> VerifyFileChecksum(const std::filesystem::path& path, std::string_view spec) {
    const std::size_t colon = spec.find(':');
    if (colon == std::string_view::npos) {
        return MakeError(ErrorCode::InvalidArgument, "Checksum must be alg:hex");
    }
    const std::string alg_str = ToLowerAscii(spec.substr(0, colon));
    const std::string expected = ToLowerAscii(spec.substr(colon + 1));

    HashAlgorithm alg = HashAlgorithm::Sha256;
    if (alg_str == "sha256") {
        alg = HashAlgorithm::Sha256;
    } else if (alg_str == "sha1") {
        alg = HashAlgorithm::Sha1;
    } else if (alg_str == "md5") {
        alg = HashAlgorithm::Md5;
    } else {
        return MakeError(ErrorCode::InvalidArgument, "Unsupported checksum algorithm: " + alg_str);
    }

    auto hasher = CngHash::Create(alg);
    if (!hasher.has_value()) {
        return std::unexpected(hasher.error());
    }

    const auto ext_path = ToExtendedLengthPath(path);
    HANDLE h = CreateFileW(ext_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return MakeError(ErrorCode::IoError, "Failed to open file for checksum verification",
                         static_cast<int>(GetLastError()));
    }

    std::vector<std::byte> buf(1024ULL * 1024ULL);
    for (;;) {
        DWORD rd = 0;
        if (!ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &rd, nullptr)) {
            const DWORD err = GetLastError();
            CloseHandle(h);
            return MakeError(ErrorCode::IoError, "Read error during checksum verification",
                             static_cast<int>(err));
        }
        if (rd == 0) {
            break;
        }
        auto u = hasher->Update(std::span<const std::byte>(buf.data(), rd));
        if (!u.has_value()) {
            CloseHandle(h);
            return std::unexpected(u.error());
        }
    }
    CloseHandle(h);

    auto actual = hasher->FinishHex();
    if (!actual.has_value()) {
        return std::unexpected(actual.error());
    }
    if (*actual != expected) {
        return MakeError(ErrorCode::HashMismatch,
                         std::format("Checksum mismatch: expected {}, got {}", expected, *actual));
    }
    return {};
}

} // namespace

struct DownloadTask::ActiveWorker {
    Segment segment{};
    std::size_t mirror_idx{0};
    bool is_probe_get{false};
    bool header_accepted{false};
    std::optional<int> http_status;
    std::optional<std::uint32_t> retry_after;
    bool resource_changed{false};
    bool flushing{false};
    std::uint64_t write_offset{0};
    std::uint64_t excess_drained{0};
    std::vector<std::byte> staging;
    std::shared_ptr<HttpStreamRequest> request;
};

DownloadTask::DownloadTask(IoContext& ctx, AsyncDnsResolver& dns, BufferPool& pool,
                           DownloadConfig config)
    : ctx_(ctx),
      pool_(pool),
      conn_pool_(ctx, dns),
      config_(std::move(config)),
      rate_limiter_(config_.speed_limit_bps, DefaultClock(), config_.global_limiter),
      speed_meter_(DefaultClock()),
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

void DownloadTask::Start(DoneCallback on_done) {
    {
        std::scoped_lock lock(mutex_);
        if (on_done) {
            done_cb_ = std::move(on_done);
        }
        state_ = TaskState::Starting;
        last_error_.reset();
        finalizing_ = false;
        consecutive_failures_ = 0;
        speed_meter_.Reset();
    }
    ArmCheckpointTimer();
    StartFreshOrResume();
}

void DownloadTask::Resume(DoneCallback on_done) {
    Start(std::move(on_done));
}

void DownloadTask::Pause() {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    std::vector<std::shared_ptr<ActiveWorker>> to_flush;
    {
        std::scoped_lock lock(mutex_);
        if (state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
            state_ == TaskState::Paused) {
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
    if (disk_writer_) {
        (void)disk_writer_->FlushAndWait();
    }
    conn_pool_.Clear();
    SaveCheckpointNow();
    if (disk_writer_) {
        disk_writer_->Close();
        disk_writer_.reset();
    }
}

void DownloadTask::Cancel(bool delete_files) {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    DoneCallback cb;
    std::filesystem::path part_copy;
    {
        std::scoped_lock lock(mutex_);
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
        part_copy = part_path_;
        cb = std::move(done_cb_);
    }
    for (auto& req : to_cancel) {
        req->Cancel();
    }
    if (disk_writer_) {
        (void)disk_writer_->FlushAndWait();
        disk_writer_->Close();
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

void DownloadTask::SetSpeedLimit(std::uint64_t bytes_per_sec) noexcept {
    rate_limiter_.SetRate(bytes_per_sec);
}

void DownloadTask::SetMaxConnections(std::uint32_t max_conns) noexcept {
    std::scoped_lock lock(mutex_);
    config_.max_connections = std::clamp<std::uint32_t>(max_conns, 1U, 32U);
    adaptive_max_conns_ = std::min(adaptive_max_conns_, config_.max_connections);
}

void DownloadTask::StartFreshOrResume() {
    std::filesystem::path resume_path;
    {
        std::scoped_lock lock(mutex_);
        if (!config_.null_sink) {
            resume_path = !config_.resume_part_path.empty() ? config_.resume_part_path : part_path_;
        }
    }
    if (!resume_path.empty()) {
        const auto ctl = CtlPathForPart(resume_path);
        auto loaded = LoadResumeFile(ctl);
        if (loaded.has_value() && loaded->has_total_size && loaded->total_size > 0) {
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
                FailTask(dw.error());
                return;
            }
            if (auto pre = (*dw)->Preallocate(loaded->total_size); !pre.has_value()) {
                FailTask(pre.error());
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                part_path_ = resume_path;
                final_path_ = resume_path;
                final_path_.replace_extension(L"");
                filename_ = WideToUtf8(final_path_.filename().wstring()).value_or("download");
                total_size_ = loaded->total_size;
                etag_ = loaded->etag;
                last_modified_ = loaded->last_modified;
                if (!loaded->final_url.empty()) {
                    final_url_ = loaded->final_url;
                }
                resumable_ = true;
                disk_writer_ = std::move(*dw);
                segments_ = std::make_unique<SegmentTable>(loaded->total_size,
                                                           std::move(loaded->durable));
                state_ = TaskState::Downloading;
                if (segments_->IsDurableComplete()) {
                    CheckCompletion();
                    return;
                }
            }
            SpawnSegmentedWorkers();
            return;
        }
    }

    LaunchInitialProbeGet();
}

void DownloadTask::LaunchInitialProbeGet() {
    std::string url_str;
    std::size_t mirror_idx = 0;
    {
        std::scoped_lock lock(mutex_);
        if (state_ == TaskState::Paused || state_ == TaskState::Cancelled ||
            state_ == TaskState::Failed) {
            return;
        }
        mirror_idx = current_mirror_idx_;
        url_str = ActiveUrl(mirror_idx);
    }
    auto url_res = Url::Parse(url_str);
    if (!url_res.has_value()) {
        FailTask(url_res.error());
        return;
    }

    auto w = std::make_shared<ActiveWorker>();
    w->is_probe_get = true;
    w->mirror_idx = mirror_idx;
    w->staging.reserve(kStagingFlushBytes);

    HttpStreamOptions opts;
    opts.method = "GET";
    opts.url = *url_res;
    opts.range = ByteRange{0, 0}; // Sends "Range: bytes=0-"
    opts.user_agent = config_.user_agent;
    opts.referer = config_.referer;
    opts.initial_cookies = config_.cookies;
    opts.username = config_.username;
    opts.password = config_.password;
    opts.extra_headers = config_.extra_headers;
    opts.proxy = config_.proxy;
    opts.tls = config_.tls;
    opts.rate_limiter = &rate_limiter_;
    opts.stall_timeout = config_.stall_timeout;

    {
        std::scoped_lock lock(mutex_);
        workers_.push_back(w);
    }

    auto self = shared_from_this();
    w->request = HttpStreamRequest::Start(
        ctx_, conn_pool_, std::move(opts),
        [self, w](const HttpResponseHead& head, const Url& eff_url) -> bool {
            w->http_status = head.status_code;
            w->retry_after = ParseRetryAfterSeconds(head.Header("Retry-After"));
            if (head.status_code != 200 && head.status_code != 206) {
                return false;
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
                self->FailTask(dw.error());
                return false;
            }

            bool spawn_more = false;
            if (head.status_code == 206 && head.content_range.has_value() &&
                head.content_range->total.has_value()) {
                const std::uint64_t total = *head.content_range->total;
                if (total > 0) {
                    if (auto pre = (*dw)->Preallocate(total); !pre.has_value()) {
                        self->FailTask(pre.error());
                        return false;
                    }
                }
                std::scoped_lock lock(self->mutex_);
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
                        self->FailTask(pre.error());
                        return false;
                    }
                }
                std::scoped_lock lock(self->mutex_);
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
                if (self->state_ != TaskState::Downloading) {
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
}

void DownloadTask::SpawnSegmentedWorkers() {
    std::vector<Segment> to_spawn;
    std::size_t mirror_idx = 0;
    {
        std::scoped_lock lock(mutex_);
        if (state_ != TaskState::Downloading || !resumable_ || !segments_) {
            return;
        }
        mirror_idx = current_mirror_idx_;
        while (workers_.size() + to_spawn.size() < adaptive_max_conns_) {
            auto seg = segments_->AcquireOrSplit();
            if (!seg.has_value()) {
                break;
            }
            to_spawn.push_back(*seg);
        }
    }
    for (const auto& seg : to_spawn) {
        LaunchWorkerForSegment(seg, mirror_idx);
    }
}

void DownloadTask::LaunchWorkerForSegment(Segment seg, std::size_t mirror_idx) {
    const std::string url_str = ActiveUrl(mirror_idx);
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
    w->mirror_idx = mirror_idx;
    w->write_offset = seg.cursor;
    w->staging.reserve(kStagingFlushBytes);

    HttpStreamOptions opts;
    opts.method = "GET";
    opts.url = *url_res;
    opts.range = ByteRange{seg.cursor, seg.end};
    if (!etag_.empty()) {
        opts.if_range = etag_;
    } else if (!last_modified_.empty()) {
        opts.if_range = last_modified_;
    }
    opts.user_agent = config_.user_agent;
    opts.referer = config_.referer;
    opts.initial_cookies = config_.cookies;
    opts.username = config_.username;
    opts.password = config_.password;
    opts.extra_headers = config_.extra_headers;
    opts.proxy = config_.proxy;
    opts.tls = config_.tls;
    opts.rate_limiter = &rate_limiter_;
    opts.stall_timeout = config_.stall_timeout;

    {
        std::scoped_lock lock(mutex_);
        if (state_ != TaskState::Downloading) {
            if (segments_) {
                segments_->Release(seg.id);
            }
            return;
        }
        workers_.push_back(w);
    }

    auto self = shared_from_this();
    w->request = HttpStreamRequest::Start(
        ctx_, conn_pool_, std::move(opts),
        [self, w](const HttpResponseHead& head, const Url&) -> bool {
            w->http_status = head.status_code;
            w->retry_after = ParseRetryAfterSeconds(head.Header("Retry-After"));
            if (head.status_code == 200) {
                // Server ignored Range or If-Range failed (resource changed).
                w->resource_changed = true;
                return false;
            }
            if (head.status_code != 206) {
                return false;
            }
            w->header_accepted = true;
            return true;
        },
        [self, w](std::span<const std::byte> data) -> FlowDecision {
            self->speed_meter_.AddBytes(data.size());
            bool need_flush = false;
            bool stop = false;
            {
                std::scoped_lock lock(self->mutex_);
                if (self->state_ != TaskState::Downloading || !self->segments_) {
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
            (void)self->FlushWorkerStaging(w, true);
            if (w->request) {
                w->request->Resume();
            }
        });
    }
    return false;
}

void DownloadTask::OnWorkerFinished(const std::shared_ptr<ActiveWorker>& w, Result<void> res,
                                    std::optional<int> http_status,
                                    std::optional<std::uint32_t> retry_after) {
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
        std::erase(workers_, w);
        if (state_ == TaskState::Paused || state_ == TaskState::Cancelled ||
            state_ == TaskState::Failed || state_ == TaskState::Completed) {
            return;
        }

        if (resumable_ && segments_) {
            segments_->Release(w->segment.id);
        }

        if (w->resource_changed) {
            resource_changed = true;
        } else if (!w->header_accepted && http_status.has_value()) {
            const int st = *http_status;
            if (st == 429 || st == 503) {
                adaptive_max_conns_ = std::max<std::uint32_t>(1U, adaptive_max_conns_ / 2U);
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
        if (config_.restart_on_resource_change) {
            {
                std::scoped_lock lock(mutex_);
                for (auto& ow : workers_) {
                    if (ow && ow->request) {
                        ow->request->Cancel();
                    }
                }
                workers_.clear();
                segments_.reset();
                if (disk_writer_) {
                    disk_writer_->Close();
                    disk_writer_.reset();
                }
                std::error_code ec;
                if (!part_path_.empty()) {
                    std::filesystem::remove(part_path_, ec);
                    std::filesystem::remove(CtlPathForPart(part_path_), ec);
                }
            }
            LaunchInitialProbeGet();
        } else {
            FailTask(MakeError(ErrorCode::ResourceChanged,
                               "Remote file changed since download started")
                         .error());
        }
        return;
    }

    if (fatal_error && fatal_err.has_value()) {
        FailTask(std::move(*fatal_err));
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
            ScheduleRetry(retry_after);
            return;
        }
        CheckCompletion();
        return;
    }

    if (need_retry) {
        ScheduleRetry(retry_after);
    }
}

void DownloadTask::ScheduleRetry(std::optional<std::uint32_t> retry_after) {
    std::chrono::milliseconds delay{0};
    bool exhausted = false;
    std::optional<Error> err_to_report;
    {
        std::scoped_lock lock(mutex_);
        if (state_ != TaskState::Downloading && state_ != TaskState::Starting) {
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
        FailTask(std::move(*err_to_report));
        return;
    }

    auto self = shared_from_this();
    auto timer_op = std::make_shared<IoOp>();
    timer_op->user_data = this;
    timer_op->owner_ref = std::make_shared<std::pair<std::shared_ptr<DownloadTask>, std::shared_ptr<IoOp>>>(self, timer_op);
    timer_op->complete = [](IoOp* op, DWORD, DWORD) {
        auto* task = static_cast<DownloadTask*>(op->user_data);
        bool resumable = false;
        {
            std::scoped_lock lock(task->mutex_);
            if (task->state_ != TaskState::Downloading && task->state_ != TaskState::Starting) {
                return;
            }
            resumable = task->resumable_;
        }
        if (resumable) {
            task->SpawnSegmentedWorkers();
        } else {
            task->LaunchInitialProbeGet();
        }
    };
    {
        std::scoped_lock lock(mutex_);
        if (retry_timer_op_) {
            retry_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        retry_timer_op_ = timer_op;
    }
    ctx_.ScheduleAfter(delay, timer_op.get());
    TryLog(LogLevel::Info, "download", "Download retry scheduled delay_ms={}", delay.count());
}

void DownloadTask::ArmCheckpointTimer() {
    auto self = shared_from_this();
    auto timer_op = std::make_shared<IoOp>();
    timer_op->user_data = this;
    timer_op->owner_ref = std::make_shared<std::pair<std::shared_ptr<DownloadTask>, std::shared_ptr<IoOp>>>(self, timer_op);
    timer_op->complete = [](IoOp* op, DWORD, DWORD) {
        auto* task = static_cast<DownloadTask*>(op->user_data);
        if (!task->alive_.load(std::memory_order_acquire)) {
            return;
        }
        TaskState st = TaskState::Queued;
        {
            std::scoped_lock lock(task->mutex_);
            st = task->state_;
        }
        if (st == TaskState::Downloading) {
            task->SaveCheckpointNow();
            task->ArmCheckpointTimer();
        }
    };
    {
        std::scoped_lock lock(mutex_);
        if (checkpoint_timer_op_) {
            checkpoint_timer_op_->cancelled.store(true, std::memory_order_release);
        }
        checkpoint_timer_op_ = timer_op;
    }
    ctx_.ScheduleAfter(std::chrono::seconds(5), timer_op.get());
}

void DownloadTask::SaveCheckpointNow() {
    ResumeState rs;
    std::filesystem::path part;
    {
        std::scoped_lock lock(mutex_);
        if (!resumable_ || !segments_ || config_.null_sink || part_path_.empty()) {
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
    }
    if (disk_writer_) {
        (void)disk_writer_->FlushAndWait();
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
    {
        std::scoped_lock lock(mutex_);
        if (finalizing_ || state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
            state_ == TaskState::Failed) {
            return;
        }
        finalizing_ = true;
        state_ = TaskState::Verifying;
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
    std::jthread([self, dw, part, final_dst, checksum, null_sink]() mutable {
        if (dw) {
            if (auto fl = dw->FlushAndWait(); !fl.has_value()) {
                self->FailTask(fl.error());
                return;
            }
            dw->Close();
        }

        if (!null_sink) {
            if (!checksum.empty()) {
                if (auto vr = VerifyFileChecksum(part, checksum); !vr.has_value()) {
                    self->FailTask(vr.error());
                    return;
                }
            }
            const std::filesystem::path unique_dst =
                ResolveUniquePath(self->config_.output_dir, self->filename_);
            const auto ext_src = ToExtendedLengthPath(part);
            const auto ext_dst = ToExtendedLengthPath(unique_dst);
            if (!MoveFileExW(ext_src.c_str(), ext_dst.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                self->FailTask(MakeError(ErrorCode::IoError, "Failed to rename .part to final file",
                                         static_cast<int>(GetLastError()))
                                   .error());
                return;
            }
            std::error_code ec;
            std::filesystem::remove(self->CtlPathForPart(part), ec);
            final_dst = unique_dst;
        }

        DoneCallback cb;
        {
            std::scoped_lock lock(self->mutex_);
            self->final_path_ = final_dst;
            self->state_ = TaskState::Completed;
            cb = std::move(self->done_cb_);
        }
        if (cb) {
            cb(final_dst);
        }
    }).detach();
}

void DownloadTask::FailTask(Error err) {
    std::vector<std::shared_ptr<HttpStreamRequest>> to_cancel;
    DoneCallback cb;
    {
        std::scoped_lock lock(mutex_);
        if (state_ == TaskState::Completed || state_ == TaskState::Cancelled ||
            state_ == TaskState::Failed) {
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
