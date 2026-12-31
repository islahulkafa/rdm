#include "engine/engine.hpp"

#include "os/dpapi.hpp"

#include <algorithm>
#include <chrono>

#include "base/log.hpp"
#include "engine/file_naming.hpp"
#include "http/url.hpp"
#include "os/paths.hpp"

namespace rdm {

namespace {

std::int64_t NowEpochSec() noexcept {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

void ApplyRequestHeaders(DownloadConfig& cfg, std::string referer, std::string cookies,
                         std::string user_agent) {
    cfg.referer = std::move(referer);
    cfg.cookies = std::move(cookies);
    if (!user_agent.empty()) {
        cfg.user_agent = std::move(user_agent);
    }
}

void LogEngineError(std::string_view event, const Error& error) noexcept {
    TryLog(LogLevel::Warn, "engine", "{} code={} detail={}", event,
           static_cast<int>(error.code), error.detail_code);
}

} // namespace

Engine::Engine(std::filesystem::path state_dir, std::unique_ptr<IoContext> io,
               std::size_t buffer_pool_bytes, AppSettings settings)
    : state_dir_(std::move(state_dir)),
      io_(std::move(io)),
      dns_(*io_),
      pool_(buffer_pool_bytes),
      probe_pool_(*io_, dns_),
      global_limiter_(settings.global_speed_limit_bps),
      scheduler_(DefaultClock()),
      settings_(std::move(settings)),
      queue_(settings_.max_concurrent_downloads) {
    scheduler_.Configure(settings_.scheduler);
    snapshot_ = std::make_shared<EngineSnapshot>();
}

Engine::~Engine() noexcept {
    Stop();
}

Result<std::unique_ptr<Engine>> Engine::Create(std::filesystem::path state_dir,
                                               EngineOptions opts) {
    auto io = IoContext::Create(opts.io_workers);
    if (!io.has_value()) {
        LogEngineError("Engine initialization failed", io.error());
        return std::unexpected(io.error());
    }

    const std::filesystem::path dl_dir = opts.default_download_dir.empty()
                                             ? DefaultDownloadDirectory()
                                             : opts.default_download_dir;
    AppSettings settings = AppSettings::Defaults(dl_dir);
    if (opts.load_persisted_state) {
        auto s_res = LoadSettings(state_dir / L"settings.json", dl_dir);
        if (s_res.has_value()) {
            settings = std::move(*s_res);
        } else {
            LogEngineError("Settings load failed; using defaults", s_res.error());
        }
    }

    auto eng = std::unique_ptr<Engine>(
        new Engine(std::move(state_dir), std::move(*io), opts.buffer_pool_bytes,
                   std::move(settings)));

    if (opts.load_persisted_state) {
        auto lib_res = LoadLibraryWithQueue(eng->state_dir_ / L"downloads.json");
        if (lib_res.has_value()) {
            eng->RestoreLibrary(std::move(*lib_res));
        } else {
            LogEngineError("Library load failed; starting with an empty library", lib_res.error());
        }
    }

    TryLog(LogLevel::Info, "engine", "Engine initialized");
    eng->RebuildSnapshot(false);
    eng->ArmPeriodicTick();
    return eng;
}

void Engine::RestoreLibrary(LoadedLibrary library) {
    DownloadId max_id = 0;
    for (auto& rec : library.records) {
        const DownloadId id = rec.id;
        max_id = std::max(max_id, id);
        ManagedItem loaded_item;
        loaded_item.record = std::move(rec);
        items_.emplace(id, std::move(loaded_item));
    }

    std::set<DownloadId> restored;
    for (const auto id : library.queue_order) {
        const auto it = items_.find(id);
        if (it != items_.end() && it->second.record.state == TaskState::Queued) {
            queue_.Enqueue(id, it->second.record.priority);
            restored.insert(id);
        }
    }
    // Legacy and incomplete queue orders fall back to the map's ascending ID order.
    for (const auto& [id, item] : items_) {
        if (id != 0 && item.record.state == TaskState::Queued && !restored.contains(id)) {
            queue_.Enqueue(id, item.record.priority);
        }
    }

    next_id_ = max_id + 1;
    TryLog(LogLevel::Info, "engine", "Library loaded count={}", library.records.size());
}

void Engine::Stop() noexcept {
    bool expected = false;
    if (!stopping_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }

    std::vector<PendingLaunch> active_tasks;
    {
        std::scoped_lock lock(mutex_);
        if (tick_op_) {
            tick_op_->cancelled.store(true, std::memory_order_release);
        }
        for (auto& [id, item] : items_) {
            if (item.task && item.record.state != TaskState::Queued) {
                active_tasks.emplace_back(id, item.task, item.task->InvalidateLaunch());
            }
        }
    }
    for (const auto& stop : active_tasks) {
        stop.task->Pause(stop.epoch);
    }
    {
        std::scoped_lock lock(mutex_);
        for (auto& [id, item] : items_) {
            if (item.task && item.record.state != TaskState::Queued) {
                const auto snap = item.task->Snapshot();
                item.record.state = snap.state;
                if (!snap.part_path.empty()) {
                    item.record.downloaded_bytes = snap.downloaded_bytes;
                    item.record.total_size = snap.total_size;
                    item.record.part_path = snap.part_path;
                }
                item.record.final_path = snap.final_path;
                if (!snap.filename.empty()) {
                    item.record.filename = snap.filename;
                }
                item.task.reset();
            }
        }
    }
    probe_pool_.Clear();
    if (io_) {
        io_->Stop();
    }
    SaveLibraryNow();
}

void Engine::SetWakeCallback(WakeCallback cb) {
    std::scoped_lock lock(mutex_);
    wake_cb_ = std::move(cb);
}

void Engine::SetCompletionCallback(CompletionCallback cb) {
    std::scoped_lock lock(mutex_);
    completion_cb_ = std::move(cb);
}

void Engine::SetPostActionCallback(PostActionCallback cb) {
    std::scoped_lock lock(mutex_);
    post_action_cb_ = std::move(cb);
}

Result<DownloadId> Engine::AddDownload(AddDownloadRequest req) {
    if (req.cookies.size() > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Download cookies exceed the storage limit");
    }
    auto parsed = Url::Parse(req.url);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }

    PendingLaunch launch;
    DownloadId id = 0;

    {
        std::scoped_lock lock(mutex_);
        id = next_id_++;

        std::string name = req.filename.empty() ? parsed->SuggestedFilename() : req.filename;
        name = SanitizeFilename(name);
        const std::string cat =
            req.category.empty() ? settings_.CategorizeFilename(name) : req.category;
        const std::filesystem::path save_dir =
            req.save_dir.empty() ? settings_.SaveDirForCategory(cat) : req.save_dir;

        DownloadRecord rec;
        rec.id = id;
        rec.url = req.url;
        rec.mirrors = req.mirrors;
        rec.filename = name;
        rec.category = cat;
        rec.save_dir = save_dir;
        rec.state = req.start_immediately ? TaskState::Starting : TaskState::Queued;
        rec.priority = req.priority;
        rec.max_connections = req.max_connections > 0
                                  ? std::clamp(req.max_connections, 1U, 32U)
                                  : settings_.default_connections_per_download;
        rec.speed_limit_bps = req.speed_limit_bps;
        rec.checksum = req.checksum;
        rec.referer = req.referer;
        rec.cookies = req.cookies;
        rec.user_agent = std::move(req.user_agent);
        rec.added_at_epoch_sec = NowEpochSec();
        rec.last_try_epoch_sec = rec.added_at_epoch_sec;

        ManagedItem item;
        item.record = std::move(rec);
        item.proxy_override = req.proxy_override;
        item.tls_override = std::move(req.tls_override);
        item.username = std::move(req.username);
        item.password = std::move(req.password);
        item.extra_headers = std::move(req.extra_headers);
        item.null_sink = req.null_sink;

        if (req.start_immediately) {
            DownloadConfig cfg;
            cfg.url = item.record.url;
            cfg.mirrors = item.record.mirrors;
            cfg.output_dir = item.record.save_dir;
            cfg.preferred_filename = req.filename;
            cfg.max_connections = item.record.max_connections;
            cfg.speed_limit_bps = item.record.speed_limit_bps;
            cfg.global_limiter = &global_limiter_;
            cfg.proxy = item.proxy_override.value_or(settings_.proxy);
            cfg.tls = item.tls_override;
            cfg.tls.check_revocation = settings_.check_revocation;
            ApplyRequestHeaders(cfg, item.record.referer, item.record.cookies,
                                item.record.user_agent);
            cfg.username = item.username;
            cfg.password = item.password;
            cfg.extra_headers = item.extra_headers;
            cfg.expected_checksum = item.record.checksum;
            cfg.null_sink = item.null_sink;
            item.task = DownloadTask::Create(*io_, dns_, pool_, std::move(cfg));
            launch = {id, item.task, item.task->PrepareLaunch()};
        } else {
            queue_.Enqueue(id, item.record.priority);
        }

        items_.emplace(id, std::move(item));
        library_dirty_ = true;
    }

    TryLog(LogLevel::Info, "download", "Download added id={}", id);
    if (launch.task) {
        LaunchItemTask(launch);
    }
    RebuildSnapshot(true);
    return id;
}

void Engine::LaunchItemTask(const PendingLaunch& launch) {
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(launch.id);
        if (stopping_.load(std::memory_order_acquire) || it == items_.end() ||
            it->second.task != launch.task || it->second.record.state != TaskState::Starting) {
            return;
        }
    }
    TryLog(LogLevel::Info, "download", "Download starting id={}", launch.id);
    (void)launch.task->Start(
        [this, id = launch.id, weak = std::weak_ptr{launch.task}, epoch = launch.epoch]
        (Result<std::filesystem::path> res) {
            if (auto source = weak.lock()) {
                OnTaskDone(id, source, epoch, std::move(res));
            }
        },
        launch.epoch);
}

void Engine::OnTaskDone(DownloadId id, const std::shared_ptr<DownloadTask>& source,
                        std::uint64_t epoch, Result<std::filesystem::path> res) {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }

    CompletionCallback cb;
    std::vector<PendingLaunch> to_start;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end() || it->second.task != source || !source->IsLaunchCurrent(epoch)) {
            return;
        }
        {
            auto& item = it->second;
            if (item.task) {
                const auto snap = item.task->Snapshot();
                item.record.downloaded_bytes = snap.downloaded_bytes;
                item.record.total_size = snap.total_size;
                item.record.part_path = snap.part_path;
                if (!snap.filename.empty()) {
                    item.record.filename = snap.filename;
                }
            }
            if (res.has_value()) {
                item.record.state = TaskState::Completed;
                item.record.final_path = *res;
                item.record.completed_at_epoch_sec = NowEpochSec();
                item.record.error_message.clear();
                item.task.reset();
            } else if (res.error().code == ErrorCode::Cancelled) {
                if (item.record.state != TaskState::Paused) {
                    item.record.state = TaskState::Cancelled;
                }
            } else {
                item.record.state = TaskState::Failed;
                item.record.error_message = res.error().message;
            }
            library_dirty_ = true;
        }
        cb = completion_cb_;
        if (queue_running_) {
            PumpQueueLocked(to_start);
        }
    }

    if (res.has_value()) {
        TryLog(LogLevel::Info, "download", "Download completed id={}", id);
    } else if (res.error().code != ErrorCode::Cancelled) {
        TryLog(LogLevel::Warn, "download", "Download failed id={} code={} detail={}", id,
               static_cast<int>(res.error().code), res.error().detail_code);
    }

    for (const auto& launch : to_start) {
        LaunchItemTask(launch);
    }
    RebuildSnapshot(true);
    if (cb) {
        cb(id, std::move(res));
    }
}

Result<void> Engine::Pause(DownloadId id) {
    std::shared_ptr<DownloadTask> task;
    std::uint64_t stop_epoch = 0;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        task = it->second.task;
        if (task) {
            const auto epoch = task->InvalidateForPause();
            if (!epoch) {
                return MakeError(ErrorCode::InvalidArgument, "Download cannot be paused");
            }
            stop_epoch = *epoch;
            ++it->second.stops_in_flight;
        } else if (it->second.record.state == TaskState::Completed ||
                   it->second.record.state == TaskState::Verifying ||
                   it->second.record.state == TaskState::Cancelled) {
            return MakeError(ErrorCode::InvalidArgument, "Download cannot be paused");
        }
        queue_.Remove(id);
        it->second.record.state = TaskState::Paused;
        library_dirty_ = true;
    }
    TryLog(LogLevel::Info, "download", "Download paused id={}", id);
    if (task) {
        task->Pause(stop_epoch);
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it != items_.end() && it->second.task == task) {
            --it->second.stops_in_flight;
            if (task->IsLaunchCurrent(stop_epoch)) {
                const auto snap = task->Snapshot();
                if (!snap.part_path.empty()) {
                    it->second.record.downloaded_bytes = snap.downloaded_bytes;
                    it->second.record.total_size = snap.total_size;
                    it->second.record.part_path = snap.part_path;
                }
            }
        }
    }
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::Resume(DownloadId id) {
    PendingLaunch launch;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        auto& item = it->second;
        if (item.stops_in_flight != 0) {
            return MakeError(ErrorCode::InvalidArgument, "Download is still stopping");
        }
        if (item.record.state == TaskState::Completed || item.record.state == TaskState::Starting ||
            item.record.state == TaskState::Downloading || item.record.state == TaskState::Verifying) {
            return {};
        }
        queue_.Remove(id);
        item.record.last_try_epoch_sec = NowEpochSec();
        item.record.error_message.clear();
        item.record.state = TaskState::Starting;

        if (!item.task) {
            DownloadConfig cfg;
            cfg.url = item.record.url;
            cfg.mirrors = item.record.mirrors;
            cfg.output_dir = item.record.save_dir;
            cfg.preferred_filename = item.record.filename;
            cfg.resume_part_path = item.record.part_path;
            cfg.validate_refreshed_address = item.refresh_pending;
            cfg.max_connections = item.record.max_connections;
            cfg.speed_limit_bps = item.record.speed_limit_bps;
            cfg.global_limiter = &global_limiter_;
            cfg.proxy = item.proxy_override.value_or(settings_.proxy);
            cfg.tls = item.tls_override;
            cfg.tls.check_revocation = settings_.check_revocation;
            ApplyRequestHeaders(cfg, item.record.referer, item.record.cookies,
                                item.record.user_agent);
            cfg.username = item.username;
            cfg.password = item.password;
            cfg.extra_headers = item.extra_headers;
            cfg.expected_checksum = item.record.checksum;
            cfg.null_sink = item.null_sink;
            item.task = DownloadTask::Create(*io_, dns_, pool_, std::move(cfg));
        }
        launch = {id, item.task, item.task->PrepareLaunch()};
        library_dirty_ = true;
    }
    LaunchItemTask(launch);
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::Cancel(DownloadId id, bool delete_files) {
    std::shared_ptr<DownloadTask> task;
    std::uint64_t stop_epoch = 0;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        queue_.Remove(id);
        it->second.record.state = TaskState::Cancelled;
        task = it->second.task;
        if (task) {
            stop_epoch = task->InvalidateLaunch();
            ++it->second.stops_in_flight;
        }
        library_dirty_ = true;
    }
    if (task) {
        task->Cancel(delete_files, stop_epoch);
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it != items_.end() && it->second.task == task) {
            --it->second.stops_in_flight;
        }
    }
    DispatchQueue();
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::Remove(DownloadId id, bool delete_files) {
    std::shared_ptr<DownloadTask> task;
    std::uint64_t stop_epoch = 0;
    std::filesystem::path part_path;
    std::filesystem::path final_path;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        queue_.Remove(id);
        subscribed_ids_.erase(id);
        task = it->second.task;
        if (task) {
            stop_epoch = task->InvalidateLaunch();
        }
        part_path = it->second.record.part_path;
        final_path = it->second.record.final_path;
        items_.erase(it);
        library_dirty_ = true;
    }
    if (task) {
        task->Cancel(delete_files, stop_epoch);
    } else if (delete_files) {
        std::error_code ec;
        if (!part_path.empty()) {
            std::filesystem::remove(part_path, ec);
            std::filesystem::path ctl = part_path;
            ctl += L".ctl";
            std::filesystem::remove(ctl, ec);
        }
        if (!final_path.empty()) {
            std::filesystem::remove(final_path, ec);
        }
    }
    DispatchQueue();
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::RefreshUrl(DownloadId id, std::string new_url) {
    std::shared_ptr<DownloadTask> task;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        auto parsed = Url::Parse(new_url);
        if (!parsed.has_value()) {
            return std::unexpected(parsed.error());
        }
        it->second.record.url = new_url;
        task = it->second.task;
        library_dirty_ = true;
    }
    if (task) {
        if (auto result = task->RefreshUrl(std::move(new_url)); !result.has_value()) {
            return result;
        }
    }
    TryLog(LogLevel::Info, "download", "Download URL refreshed id={}", id);
    return {};
}

Result<void> Engine::RefreshDownloadAddress(DownloadId id, std::string new_url,
                                            std::string referer, std::string cookies,
                                            std::string user_agent) {
    const auto parsed = Url::Parse(new_url);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (cookies.size() > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Download cookies exceed the storage limit");
    }
    for (const auto* header : {&referer, &cookies, &user_agent}) {
        if (header->find_first_of("\r\n\0", 0, 3) != std::string::npos) {
            return MakeError(ErrorCode::InvalidArgument, "Invalid browser request headers");
        }
    }
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        auto& item = it->second;
        auto& rec = item.record;
        if (rec.state == TaskState::Completed || rec.state == TaskState::Verifying ||
            rec.state == TaskState::Starting || rec.state == TaskState::Downloading) {
            return MakeError(ErrorCode::InvalidArgument,
                             "Refresh requires an inactive, incomplete download");
        }
        const auto previous = Url::Parse(rec.url);
        if (!previous || !previous->SameOrigin(*parsed)) {
            item.username.clear();
            item.password.clear();
            item.extra_headers.clear();
        }
        rec.url = std::move(new_url);
        rec.referer = std::move(referer);
        rec.cookies = std::move(cookies);
        if (!user_agent.empty()) {
            rec.user_agent = std::move(user_agent);
        }
        rec.error_message.clear();
        if (item.task) {
            item.task->RefreshAddress(rec.url, rec.referer, rec.cookies, rec.user_agent);
        } else {
            // A reloaded entry has no live task to remember a credentials-only refresh.
            item.refresh_pending = true;
        }
        library_dirty_ = true;
    }
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::UpdateDownloadProperties(DownloadId id, DownloadPropertiesPatch patch) {
    if (patch.cookies.size() > kMaxDpapiSecretBytes) {
        return MakeError(ErrorCode::OutOfRange, "Download cookies exceed the storage limit");
    }
    auto parsed = Url::Parse(patch.url);
    if (!parsed.has_value()) {
        return std::unexpected(parsed.error());
    }
    const std::uint32_t clamped_conns = std::clamp(patch.max_connections, 1U, 32U);
    std::shared_ptr<DownloadTask> task;
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        auto& rec = it->second.record;
        if (!patch.category.empty()) {
            rec.category = patch.category;
        }
        if (rec.state != TaskState::Completed) {
            rec.url = patch.url;
            rec.referer = patch.referer;
            rec.cookies = patch.cookies;
            rec.checksum = patch.checksum;
            rec.priority = patch.priority;
            rec.speed_limit_bps = patch.speed_limit_bps;
            rec.max_connections = clamped_conns;
            if (rec.state == TaskState::Queued) {
                (void)queue_.SetPriority(id, patch.priority);
            }
            task = it->second.task;
        }
        library_dirty_ = true;
    }
    if (task) {
        auto res = task->UpdateTransferMetadata(std::move(patch.url), std::move(patch.referer),
                                                std::move(patch.cookies),
                                                std::move(patch.checksum));
        if (!res.has_value()) {
            return res;
        }
        task->SetSpeedLimit(patch.speed_limit_bps);
        task->SetMaxConnections(clamped_conns);
    }
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::SetDownloadPriority(DownloadId id, DownloadPriority priority) {
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        it->second.record.priority = priority;
        if (it->second.record.state == TaskState::Queued) {
            (void)queue_.SetPriority(id, priority);
        }
        library_dirty_ = true;
    }
    RebuildSnapshot(true);
    return {};
}

Result<void> Engine::MoveQueuedToFront(DownloadId id) {
    return MoveQueued(id, &DownloadQueue::MoveToFront);
}

Result<void> Engine::MoveQueuedUp(DownloadId id) {
    return MoveQueued(id, &DownloadQueue::MoveUp);
}

Result<void> Engine::MoveQueuedDown(DownloadId id) {
    return MoveQueued(id, &DownloadQueue::MoveDown);
}

Result<void> Engine::MoveQueuedToBottom(DownloadId id) {
    return MoveQueued(id, &DownloadQueue::MoveToBottom);
}

Result<void> Engine::MoveQueued(DownloadId id, QueueMove move) {
    {
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(id);
        if (it == items_.end()) {
            return MakeError(ErrorCode::NotFound, "Download ID not found");
        }
        if (it->second.record.state != TaskState::Queued) {
            return MakeError(ErrorCode::InvalidArgument, "Download is not queued");
        }
        if ((queue_.*move)(id)) {
            library_dirty_ = true;
        }
    }
    RebuildSnapshot(true);
    return {};
}

std::optional<DownloadRecord> Engine::GetDownloadRecord(DownloadId id) const {
    std::scoped_lock lock(mutex_);
    const auto it = items_.find(id);
    if (it == items_.end()) {
        return std::nullopt;
    }
    return it->second.record;
}

Result<void> Engine::SetDownloadSpeedLimit(DownloadId id, std::uint64_t bps) {
    std::scoped_lock lock(mutex_);
    const auto it = items_.find(id);
    if (it == items_.end()) {
        return MakeError(ErrorCode::NotFound, "Download ID not found");
    }
    it->second.record.speed_limit_bps = bps;
    if (it->second.task) {
        it->second.task->SetSpeedLimit(bps);
    }
    library_dirty_ = true;
    return {};
}

Result<void> Engine::SetDownloadMaxConnections(DownloadId id, std::uint32_t conns) {
    std::scoped_lock lock(mutex_);
    const auto it = items_.find(id);
    if (it == items_.end()) {
        return MakeError(ErrorCode::NotFound, "Download ID not found");
    }
    it->second.record.max_connections = std::clamp(conns, 1U, 32U);
    if (it->second.task) {
        it->second.task->SetMaxConnections(conns);
    }
    library_dirty_ = true;
    return {};
}

void Engine::PauseAll() {
    std::vector<PendingLaunch> active;
    {
        std::scoped_lock lock(mutex_);
        queue_running_ = false;
        for (auto& [id, item] : items_) {
            if (!item.task || (item.record.state != TaskState::Downloading &&
                               item.record.state != TaskState::Starting)) {
                continue;
            }
            const auto epoch = item.task->InvalidateForPause();
            if (!epoch) {
                continue;
            }
            active.emplace_back(id, item.task, *epoch);
            ++item.stops_in_flight;
            item.record.state = TaskState::Paused;
            queue_.Remove(id);
            library_dirty_ = true;
        }
    }
    for (const auto& stop : active) {
        stop.task->Pause(stop.epoch);
        std::scoped_lock lock(mutex_);
        const auto it = items_.find(stop.id);
        if (it != items_.end() && it->second.task == stop.task) {
            --it->second.stops_in_flight;
            if (stop.task->IsLaunchCurrent(stop.epoch)) {
                const auto snap = stop.task->Snapshot();
                if (!snap.part_path.empty()) {
                    it->second.record.downloaded_bytes = snap.downloaded_bytes;
                    it->second.record.total_size = snap.total_size;
                    it->second.record.part_path = snap.part_path;
                }
            }
        }
    }
    RebuildSnapshot(true);
}

void Engine::StartQueue() {
    std::vector<PendingLaunch> to_start;
    {
        std::scoped_lock lock(mutex_);
        queue_running_ = true;
        PumpQueueLocked(to_start);
    }
    for (const auto& launch : to_start) {
        LaunchItemTask(launch);
    }
    RebuildSnapshot(true);
}

void Engine::StopQueue() {
    PauseAll();
}

void Engine::DispatchQueue() {
    std::vector<PendingLaunch> to_start;
    {
        std::scoped_lock lock(mutex_);
        if (queue_running_) {
            PumpQueueLocked(to_start);
        }
    }
    for (const auto& launch : to_start) {
        LaunchItemTask(launch);
    }
}

std::size_t Engine::RetryAllFailed() {
    std::vector<PendingLaunch> to_start;
    std::size_t requeued = 0;
    {
        std::scoped_lock lock(mutex_);
        for (auto& [id, item] : items_) {
            if (item.record.state != TaskState::Failed) {
                continue;
            }
            queue_.Enqueue(id, item.record.priority);
            // Keep the live task's refreshed-address validation state for when it restarts.
            item.record.state = TaskState::Queued;
            item.record.error_message.clear();
            ++requeued;
        }
        if (requeued == 0) {
            return 0;
        }
        library_dirty_ = true;
        if (queue_running_) {
            PumpQueueLocked(to_start);
        }
    }
    for (const auto& launch : to_start) {
        LaunchItemTask(launch);
    }
    RebuildSnapshot(true);
    return requeued;
}

void Engine::DeleteCompleted() {
    {
        std::scoped_lock lock(mutex_);
        std::erase_if(items_, [](const auto& kv) {
            return kv.second.record.state == TaskState::Completed;
        });
        library_dirty_ = true;
    }
    RebuildSnapshot(true);
}

void Engine::PumpQueueLocked(std::vector<PendingLaunch>& to_start) {
    std::uint32_t active = 0;
    for (const auto& [id, item] : items_) {
        if (item.record.state == TaskState::Downloading ||
            item.record.state == TaskState::Starting || item.record.state == TaskState::Verifying) {
            ++active;
        }
    }
    const auto selected = queue_.SelectToStart(active);
    for (const auto id : selected) {
        const auto it = items_.find(id);
        if (it == items_.end()) {
            continue;
        }
        auto& item = it->second;
        item.record.state = TaskState::Starting;
        item.record.last_try_epoch_sec = NowEpochSec();
        if (!item.task) {
            DownloadConfig cfg;
            cfg.url = item.record.url;
            cfg.mirrors = item.record.mirrors;
            cfg.output_dir = item.record.save_dir;
            cfg.preferred_filename = item.record.filename;
            cfg.resume_part_path = item.record.part_path;
            cfg.validate_refreshed_address = item.refresh_pending;
            cfg.max_connections = item.record.max_connections;
            cfg.speed_limit_bps = item.record.speed_limit_bps;
            cfg.global_limiter = &global_limiter_;
            cfg.proxy = item.proxy_override.value_or(settings_.proxy);
            cfg.tls = item.tls_override;
            cfg.tls.check_revocation = settings_.check_revocation;
            ApplyRequestHeaders(cfg, item.record.referer, item.record.cookies,
                                item.record.user_agent);
            cfg.username = item.username;
            cfg.password = item.password;
            cfg.extra_headers = item.extra_headers;
            cfg.expected_checksum = item.record.checksum;
            cfg.null_sink = item.null_sink;
            item.task = DownloadTask::Create(*io_, dns_, pool_, std::move(cfg));
        }
        to_start.emplace_back(id, item.task, item.task->PrepareLaunch());
        library_dirty_ = true;
    }
}

void Engine::SubscribeDetail(DownloadId id, bool subscribe) {
    std::scoped_lock lock(mutex_);
    if (subscribe) {
        subscribed_ids_.insert(id);
    } else {
        subscribed_ids_.erase(id);
    }
}

void Engine::ProbeUrl(std::string url, TlsConfig tls, std::function<void(Result<ProbeResult>)> cb,
                      std::string referer, std::string cookies, std::string user_agent) {
    DownloadConfig cfg;
    ApplyRequestHeaders(cfg, std::move(referer), std::move(cookies), std::move(user_agent));
    cfg.url = std::move(url);
    cfg.tls = std::move(tls);
    {
        std::scoped_lock lock(mutex_);
        cfg.proxy = settings_.proxy;
        cfg.tls.check_revocation = settings_.check_revocation;
    }
    DownloadTask::Probe(*io_, probe_pool_, cfg, std::move(cb));
}

AppSettings Engine::Settings() const {
    std::scoped_lock lock(mutex_);
    return settings_;
}

Result<void> Engine::UpdateSettings(AppSettings next) {
    AppSettings prev;
    {
        std::scoped_lock lock(mutex_);
        prev = settings_;
        settings_ = next;
        global_limiter_.SetRate(settings_.global_speed_limit_bps);
        queue_.SetMaxConcurrent(settings_.max_concurrent_downloads);
        scheduler_.Configure(settings_.scheduler);
    }
    auto res = SaveSettingsAtomic(state_dir_ / L"settings.json", next);
    if (!res.has_value()) {
        {
            std::scoped_lock lock(mutex_);
            settings_ = std::move(prev);
            global_limiter_.SetRate(settings_.global_speed_limit_bps);
            queue_.SetMaxConcurrent(settings_.max_concurrent_downloads);
            scheduler_.Configure(settings_.scheduler);
        }
        LogEngineError("Settings save failed", res.error());
        return res;
    }
    return {};
}

std::shared_ptr<const EngineSnapshot> Engine::Snapshot() const {
    std::scoped_lock lock(mutex_);
    return snapshot_;
}

void Engine::RebuildSnapshot(bool force_notify) {
    auto next = std::make_shared<EngineSnapshot>();
    WakeCallback wake;
    bool should_wake = false;
    std::filesystem::path disk_probe;

    {
        std::scoped_lock lock(mutex_);
        next->seq = snapshot_seq_++;
        next->queue_running = queue_running_;
        disk_probe = settings_.default_save_dir;

        for (const auto& [id, item] : items_) {
            DownloadItemSnapshot s;
            s.id = id;
            s.url = item.record.url;
            s.filename = item.record.filename;
            s.category = item.record.category;
            s.save_dir = item.record.save_dir;
            s.part_path = item.record.part_path;
            s.final_path = item.record.final_path;
            s.state = item.record.state;
            s.priority = item.record.priority;
            s.total_size = item.record.total_size;
            s.downloaded_bytes = item.record.downloaded_bytes;
            s.max_connections = item.record.max_connections;
            s.speed_limit_bps = item.record.speed_limit_bps;
            s.added_at_epoch_sec = item.record.added_at_epoch_sec;
            s.completed_at_epoch_sec = item.record.completed_at_epoch_sec;
            s.last_try_epoch_sec = item.record.last_try_epoch_sec;
            s.error_message = item.record.error_message;

            if (item.task && s.state != TaskState::Queued) {
                const auto ts = item.task->Snapshot();
                s.state = ts.state;
                if (!ts.filename.empty()) {
                    s.filename = ts.filename;
                }
                s.part_path = ts.part_path;
                s.final_path = ts.final_path;
                s.total_size = ts.total_size;
                s.downloaded_bytes = ts.downloaded_bytes;
                s.speed_bps = ts.speed_bps;
                s.eta_seconds = ts.eta_seconds;
                s.resumable = ts.resumable;
                s.active_connections = ts.active_connections;
                s.max_connections = ts.max_connections;
                if (ts.last_error.has_value()) {
                    s.error_message = ts.last_error->message;
                }
                if (subscribed_ids_.contains(id)) {
                    s.segments = ts.segments;
                }
            }

            if (s.state == TaskState::Downloading || s.state == TaskState::Starting ||
                s.state == TaskState::Verifying) {
                ++next->active_count;
                next->total_speed_bps += s.speed_bps;
            } else if (s.state == TaskState::Queued) {
                ++next->queued_count;
            }
            next->items.push_back(std::move(s));
        }

        const auto now = std::chrono::steady_clock::now();
        if (force_notify || now - last_wake_ >= std::chrono::milliseconds(100)) {
            last_wake_ = now;
            wake = wake_cb_;
            should_wake = static_cast<bool>(wake);
        }
        snapshot_ = next;
    }

    if (const auto disk = QueryDiskSpace(disk_probe)) {
        next->free_disk_bytes = disk->available_bytes;
    }
    if (should_wake) {
        wake();
    }
}

void Engine::SaveLibraryNow() {
    std::vector<DownloadRecord> recs;
    std::vector<DownloadId> queue_order;
    {
        std::scoped_lock lock(mutex_);
        recs.reserve(items_.size());
        for (const auto& [id, item] : items_) {
            recs.push_back(item.record);
        }
        queue_order = queue_.OrderedIds();
        library_dirty_ = false;
        last_save_ = std::chrono::steady_clock::now();
    }
    if (const auto saved = SaveLibraryAtomic(state_dir_ / L"downloads.json", recs, queue_order);
        !saved.has_value()) {
        LogEngineError("Library save failed", saved.error());
    }
}

void Engine::ArmPeriodicTick() {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }
    tick_op_ = std::make_shared<IoOp>();
    tick_op_->user_data = this;
    tick_op_->owner_ref = tick_op_;
    tick_op_->complete = [](IoOp* op, DWORD, DWORD) {
        auto* eng = static_cast<Engine*>(op->user_data);
        if (eng->stopping_.load(std::memory_order_acquire)) {
            return;
        }
        bool has_active = false;
        bool need_save = false;
        SchedulerDecision sched_dec;
        PostActionCallback post_cb;
        std::string post_cmd;
        {
            std::scoped_lock lock(eng->mutex_);
            std::size_t active = 0;
            std::size_t queued = 0;
            for (const auto& [id, item] : eng->items_) {
                if (item.record.state == TaskState::Downloading ||
                    item.record.state == TaskState::Starting) {
                    ++active;
                } else if (item.record.state == TaskState::Queued) {
                    ++queued;
                }
            }
            has_active = (active > 0);
            if (eng->library_dirty_ &&
                std::chrono::steady_clock::now() - eng->last_save_ >= std::chrono::seconds(1)) {
                need_save = true;
            }
            sched_dec = eng->scheduler_.Evaluate(active, queued);
            post_cb = eng->post_action_cb_;
            post_cmd = eng->settings_.scheduler.post_command;
        }

        if (sched_dec.start_queue) {
            TryLog(LogLevel::Info, "scheduler", "Scheduler window started");
            eng->StartQueue();
        } else if (sched_dec.stop_queue) {
            TryLog(LogLevel::Info, "scheduler", "Scheduler window ended");
            eng->StopQueue();
        }
        if (sched_dec.post_action != PostQueueAction::None && post_cb) {
            TryLog(LogLevel::Info, "scheduler", "Post-queue action dispatched action={}",
                   static_cast<int>(sched_dec.post_action));
            post_cb(sched_dec.post_action, post_cmd);
        }
        if (need_save) {
            eng->SaveLibraryNow();
        }
        if (has_active) {
            eng->RebuildSnapshot(false);
        }
        eng->ArmPeriodicTick();
    };
    io_->ScheduleAfter(std::chrono::milliseconds(150), tick_op_.get());
}

} // namespace rdm
