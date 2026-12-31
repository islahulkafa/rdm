#include "ui/windows/app.hpp"

#include "base/log.hpp"
#include "base/utf.hpp"
#include "base/version.hpp"
#include "engine/batch_parser.hpp"
#include "host/native_messaging.hpp"
#include "http/url.hpp"
#include "os/crash_handler.hpp"
#include "os/paths.hpp"
#include "ui/platform/windows_integration.hpp"
#include "ui/windows/category_dialog.hpp"

#include "include/core/SkImageInfo.h"
#include "include/core/SkPixmap.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <format>
#include <fstream>
#include <shellapi.h>
#include <sstream>
#include <vector>

namespace rdm {
namespace {

[[nodiscard]] bool LooksLikeHttpUrl(std::string_view sv) noexcept {
    while (!sv.empty() &&
           (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1U);
    }
    while (!sv.empty() &&
           (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1U);
    }
    if (sv.size() < 10U || sv.size() > 4096U) {
        return false;
    }
    if (sv.find_first_of(" \t\r\n") != std::string_view::npos) {
        return false;
    }
    auto parsed = Url::Parse(sv);
    return parsed && (parsed->scheme == "http" || parsed->scheme == "https");
}

} // namespace

App::~App() noexcept { ShutdownAll(); }

bool App::IsDarkThemeActive() const noexcept {
    if (!engine_) {
        return SystemPrefersDarkTheme();
    }
    switch (engine_->Settings().theme_mode) {
    case ThemeMode::Dark:
        return true;
    case ThemeMode::Light:
        return false;
    case ThemeMode::System:
    default:
        return SystemPrefersDarkTheme();
    }
}

HWND App::DialogOwnerIfForeground() const noexcept {
    if (!main_window_ || !main_window_->Window().IsVisible() ||
        main_window_->Window().IsMinimized()) {
        return nullptr;
    }
    const HWND fg = GetForegroundWindow();
    if (fg == nullptr) {
        return nullptr;
    }
    DWORD fg_pid = 0;
    (void)GetWindowThreadProcessId(fg, &fg_pid);
    return (fg_pid == GetCurrentProcessId()) ? main_window_->Hwnd() : nullptr;
}

void App::RefreshTheme() {
    const bool dark = IsDarkThemeActive();
    palette_ = dark ? ThemePalette::Dark() : ThemePalette::Light();
    if (main_window_) {
        main_window_->UpdatePalette(dark);
    }
    for (auto& [id, pw] : progress_windows_) {
        if (pw) {
            pw->UpdatePalette(palette_, dark);
        }
    }
    if (add_url_dlg_) {
        add_url_dlg_->UpdatePalette(palette_, dark);
    }
    if (settings_dlg_) {
        settings_dlg_->UpdatePalette(palette_, dark);
    }
    if (scheduler_dlg_) {
        scheduler_dlg_->UpdatePalette(palette_, dark);
    }
    if (remove_dlg_) {
        remove_dlg_->UpdatePalette(palette_, dark);
    }
    if (about_dlg_) {
        about_dlg_->UpdatePalette(palette_, dark);
    }
    if (complete_dlg_) {
        complete_dlg_->UpdatePalette(palette_, dark);
    }
    if (checksum_dlg_) {
        checksum_dlg_->UpdatePalette(palette_, dark);
    }
    if (properties_dlg_) {
        properties_dlg_->UpdatePalette(palette_, dark);
    }
    if (batch_dlg_) {
        batch_dlg_->UpdatePalette(palette_, dark);
    }
}

bool App::InitEngineAndState(const AppStartupOptions& opts, bool load_state) {
    portable_ = opts.portable || IsPortableMode();
    state_dir_ = opts.state_dir_override.value_or(ResolveStateDirectory());
    ui_state_path_ = state_dir_ / "ui_state.json";

    if (load_state) {
        InstallCrashHandler(state_dir_, CoreVersion());
        crash_reporting_active_ = true;
        try {
            GlobalLogger().SetSink([](const LogEntry&) noexcept {
                try {
                    static std::mutex snapshot_mutex;
                    std::scoped_lock lock(snapshot_mutex);
                    UpdateCrashLogSnapshot(GlobalLogger().RedactedTail());
                } catch (...) {
                    return; // Preserve the last published snapshot.
                }
            });
            TryLog(LogLevel::Info, "ui", "Desktop session started");
        } catch (...) {
            OutputDebugStringW(L"RDM: crash log sink unavailable.\n");
        }
        if (auto loaded_ui = LoadUiState(ui_state_path_)) {
            ui_state_ = *loaded_ui;
        }
    }

    EngineOptions eopts;
    eopts.default_download_dir = DefaultDownloadDirectory();
    eopts.load_persisted_state = load_state;

    auto eng_res = Engine::Create(state_dir_, std::move(eopts));
    if (!eng_res) {
        const auto& error = eng_res.error();
        TryLog(LogLevel::Error, "ui", "Engine initialization failed (code {}, detail {})",
               static_cast<int>(error.code), error.detail_code);
        return false;
    }
    engine_ = std::move(*eng_res);

    if (!gpu_.Initialize()) {
        engine_->Stop();
        engine_.reset();
        return false;
    }
    fonts_.Initialize(gpu_.FontMgr());
    palette_ = IsDarkThemeActive() ? ThemePalette::Dark() : ThemePalette::Light();

    add_url_dlg_ = std::make_unique<AddUrlDialog>(gpu_, *engine_, fonts_, palette_);
    batch_dlg_ = std::make_unique<BatchDialog>(gpu_, *engine_, fonts_, palette_);
    properties_dlg_ = std::make_unique<PropertiesDialog>(gpu_, *engine_, fonts_, palette_);
    checksum_dlg_ = std::make_unique<VerifyChecksumDialog>(gpu_, fonts_, palette_);
    settings_dlg_ = std::make_unique<SettingsDialog>(gpu_, *engine_, fonts_, palette_);
    scheduler_dlg_ = std::make_unique<SchedulerDialog>(gpu_, *engine_, fonts_, palette_);
    remove_dlg_ = std::make_unique<RemoveDialog>(gpu_, fonts_, palette_);
    about_dlg_ = std::make_unique<AboutDialog>(gpu_, fonts_, palette_);
    complete_dlg_ = std::make_unique<DownloadCompleteDialog>(gpu_, fonts_, palette_);

    return true;
}

void App::ShutdownAll() noexcept {
    pipe_server_.Stop();
    progress_windows_.clear();
    add_url_dlg_.reset();
    batch_dlg_.reset();
    checksum_dlg_.reset();
    properties_dlg_.reset();
    settings_dlg_.reset();
    scheduler_dlg_.reset();
    remove_dlg_.reset();
    about_dlg_.reset();
    complete_dlg_.reset();

    if (main_window_) {
        main_window_->SyncUiStateToPlacement();
        main_window_->Destroy();
        main_window_.reset();
    }
    if (!ui_state_path_.empty()) {
        (void)SaveUiStateAtomic(ui_state_path_, ui_state_);
    }
    SetSystemSleepInhibited(false);
    if (engine_) {
        engine_->Stop();
        engine_.reset();
    }
    gpu_.Shutdown();
    if (crash_reporting_active_) {
        try {
            GlobalLogger().SetSink({});
        } catch (...) {
            OutputDebugStringW(L"RDM: crash log sink could not be cleared.\n");
        }
        UninstallCrashHandler();
        crash_reporting_active_ = false;
    }
    single_instance_.Release();
}

void App::OpenCrashDirectory() const {
    const auto directory = state_dir_ / L"crashes";
    std::error_code ec;
    (void)std::filesystem::create_directories(directory, ec);
    if (!ec) {
        const DWORD attributes = GetFileAttributesW(directory.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0U &&
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0U) {
            (void)ShellOpenFile(directory);
        }
    }
}

int App::Run(const AppStartupOptions& opts) {
    const bool effective_portable = opts.portable || IsPortableMode();
    if (const auto acq =
            single_instance_.Acquire(DefaultSingleInstanceMutexName(effective_portable));
        acq && !*acq) {
        PipeCommand cmd;
        if (opts.initial_url && LooksLikeHttpUrl(*opts.initial_url)) {
            cmd.kind = PipeCommand::Kind::Add;
            cmd.url = *opts.initial_url;
            cmd.auto_start = false;
        } else {
            cmd.kind = PipeCommand::Kind::Show;
        }
        (void)PipeClient::Send(DefaultPipeName(effective_portable), cmd, 2000);
        return 0;
    }

    if (!InitEngineAndState(opts, true)) {
        return 1;
    }

    MainWindowActions actions;
    actions.on_add_url = [this](std::string initial) {
        OpenAddUrlDialog(AddUrlPrefill{std::move(initial), {}, {}, {}, {}, {}, {}});
    };
    actions.on_open_batch = [this]() {
        batch_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive());
    };
    actions.on_import_urls = [this]() {
        if (const auto path = Win32Window::BrowseFileDialog(
                main_window_->Hwnd(), L"Import URL List", L"URL Lists (*.txt;*.ef2)",
                L"*.txt;*.ef2")) {
            batch_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive());
            (void)batch_dlg_->LoadFromFile(*path);
        }
    };
    actions.on_export_urls = [this](std::vector<DownloadId> ids) {
        std::vector<DownloadRecord> records;
        if (!ids.empty()) {
            for (DownloadId did : ids) {
                if (auto rec = engine_->GetDownloadRecord(did)) {
                    records.push_back(std::move(*rec));
                }
            }
        } else if (const auto snap = engine_->Snapshot()) {
            for (const auto& item : snap->items) {
                if (auto rec = engine_->GetDownloadRecord(item.id)) {
                    records.push_back(std::move(*rec));
                }
            }
        }
        if (records.empty()) {
            return;
        }
        if (const auto out_path = Win32Window::SaveFileDialog(
                main_window_->Hwnd(), L"Export URLs",
                L"IDM Export (*.ef2)\0*.ef2\0Text List (*.txt)\0*.txt\0", L"*.ef2;*.txt", L"ef2",
                L"downloads.ef2")) {
            const auto ext = out_path->extension();
            const std::string data =
                (ext == L".txt" || ext == L".TXT") ? ExportUrlsTxt(records) : ExportUrlsEf2(records);
            std::ofstream out(*out_path, std::ios::binary | std::ios::trunc);
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
    };
    actions.on_open_properties = [this](DownloadId id) {
        properties_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive(), id, {},
                              [this](DownloadId selected) {
                                  OpenChecksumDialog(selected, properties_dlg_->Hwnd());
                              });
    };
    actions.on_verify_checksum = [this](DownloadId id) {
        OpenChecksumDialog(id, main_window_->Hwnd());
    };
    actions.on_set_speed_limit = [this](std::uint64_t bps) {
        auto next = engine_->Settings();
        next.global_speed_limit_bps = bps;
        (void)engine_->UpdateSettings(std::move(next));
    };
    actions.on_open_settings = [this]() {
        settings_dlg_->Open(
            main_window_->Hwnd(), IsDarkThemeActive(), portable_,
            [this](const AppSettings& next) {
                RefreshTheme();
                if (main_window_) {
                    main_window_->OnSnapshot(engine_->Snapshot(), true);
                    main_window_->Window().SetTrayClipboardChecked(next.clipboard_monitor);
                    (void)main_window_->Window().SetClipboardWatcherEnabled(
                        next.clipboard_monitor);
                }
            },
            [this]() -> std::string {
                const auto host_exe = CurrentExeDirectory() / L"rdm_host.exe";
                const auto res = RegisterBrowserMessagingHosts(state_dir_, host_exe);
                return res ? "Registered Chrome, Edge, and Firefox native hosts."
                           : ("Registration failed: " + res.error().message);
            });
    };
    actions.on_open_scheduler = [this]() {
        scheduler_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive());
    };
    actions.on_open_about = [this]() {
        about_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive(),
                         AboutDialogInfo{
                             .portable = portable_,
                             .state_dir = state_dir_,
                             .on_open_crashes = [this] { OpenCrashDirectory(); },
                         });
    };
    actions.on_open_crashes = [this] { OpenCrashDirectory(); };
    actions.on_open_progress = [this](DownloadId id) { OpenProgressWindow(id); };
    actions.on_refresh_address = [this](DownloadId id) { StartAddressRefresh(id); };
    actions.on_cancel_refresh_address = [this] { CancelAddressRefresh(); };
    actions.on_request_remove = [this](std::vector<DownloadId> ids) {
        RemoveRequestInfo req;
        req.ids = std::move(ids);
        if (const auto snap = engine_->Snapshot()) {
            for (DownloadId did : req.ids) {
                const auto it = std::find_if(snap->items.begin(), snap->items.end(),
                                             [did](const DownloadItemSnapshot& s) {
                                                 return s.id == did;
                                             });
                if (it != snap->items.end()) {
                    req.filenames.push_back(it->filename.empty() ? it->url : it->filename);
                    if (it->state == TaskState::Downloading || it->state == TaskState::Starting ||
                        it->state == TaskState::Verifying) {
                        ++req.active_count;
                    }
                }
            }
        }
        remove_dlg_->Open(main_window_->Hwnd(), IsDarkThemeActive(), std::move(req),
                          [this](std::vector<DownloadId> confirmed, bool del_files) {
                              for (DownloadId did : confirmed) {
                                  progress_windows_.erase(did);
                                  (void)engine_->Remove(did, del_files);
                              }
                          });
    };
    actions.on_toggle_clipboard_monitor = [this]() {
        auto next = engine_->Settings();
        next.clipboard_monitor = !next.clipboard_monitor;
        (void)engine_->UpdateSettings(next);
        if (main_window_) {
            main_window_->Window().SetTrayClipboardChecked(next.clipboard_monitor);
            (void)main_window_->Window().SetClipboardWatcherEnabled(next.clipboard_monitor);
        }
    };
    actions.on_clipboard_update = [this]() {
        if (!engine_->Settings().clipboard_monitor || !main_window_) {
            return;
        }
        std::string txt = Win32Window::GetClipboardText(main_window_->Hwnd());
        while (!txt.empty() && (txt.front() == ' ' || txt.front() == '\r' || txt.front() == '\n' ||
                                txt.front() == '\t')) {
            txt.erase(txt.begin());
        }
        while (!txt.empty() && (txt.back() == ' ' || txt.back() == '\r' || txt.back() == '\n' ||
                                txt.back() == '\t')) {
            txt.pop_back();
        }
        if (LooksLikeHttpUrl(txt) && txt != last_clipboard_url_) {
            last_clipboard_url_ = txt;
            HandleDroppedOrClipboardUrl(std::move(txt));
        }
    };
    actions.on_system_settings_changed = [this]() { RefreshTheme(); };
    actions.on_drop_files = [this](std::vector<std::filesystem::path> files) {
        HandleDroppedFiles(files);
    };
    actions.on_drop_text = [this](std::string url) { HandleDroppedOrClipboardUrl(std::move(url)); };
    actions.on_wake = [this]() { ProcessWake(); };
    actions.on_exit = [this]() {
        if (main_window_) {
            main_window_->SyncUiStateToPlacement();
            main_window_->Window().RequestQuit();
        }
    };

    main_window_ = std::make_unique<MainWindow>(gpu_, *engine_, fonts_, palette_, ui_state_,
                                                std::move(actions));
    if (!main_window_->Create(opts.start_minimized, IsDarkThemeActive())) {
        ShutdownAll();
        return 1;
    }

    engine_->SetWakeCallback([this]() {
        if (main_window_) {
            main_window_->PostWake();
        }
    });
    engine_->SetCompletionCallback([this](DownloadId id, Result<std::filesystem::path> res) {
        {
            std::scoped_lock lk(pending_mutex_);
            pending_completions_.push_back(PendingCompletion{id, std::move(res)});
        }
        if (main_window_) {
            main_window_->PostWake();
        }
    });
    engine_->SetPostActionCallback([this](PostQueueAction act, std::string cmd) {
        {
            std::scoped_lock lk(pending_mutex_);
            pending_post_actions_.push_back(PendingPostAction{act, std::move(cmd)});
        }
        if (main_window_) {
            main_window_->PostWake();
        }
    });

    main_window_->OnSnapshot(engine_->Snapshot(), true);
    main_window_->SetCrashNotice(ConsumeNewCrashNotice(state_dir_));

    const auto host_exe = CurrentExeDirectory() / L"rdm_host.exe";
    if (std::filesystem::exists(host_exe)) {
        (void)RegisterBrowserMessagingHosts(state_dir_, host_exe);
    }

    (void)pipe_server_.Start(DefaultPipeName(portable_), [this](PipeCommand cmd) {
        {
            std::scoped_lock lk(pending_mutex_);
            pending_pipe_cmds_.push_back(std::move(cmd));
        }
        if (main_window_) {
            main_window_->PostWake();
        }
    });

    if (opts.initial_url && LooksLikeHttpUrl(*opts.initial_url)) {
        OpenAddUrlDialog(AddUrlPrefill{*opts.initial_url, {}, {}, {}, {}, {}, {}});
    }

    const int exit_code = Win32Window::RunMessageLoop();
    ShutdownAll();
    return exit_code;
}

void App::OpenChecksumDialog(DownloadId id, HWND owner) {
    const auto record = engine_->GetDownloadRecord(id);
    if (record && record->state == TaskState::Completed && !record->final_path.empty()) {
        checksum_dlg_->Open(owner, IsDarkThemeActive(), *record);
    }
}

void App::StartAddressRefresh(DownloadId id) {
    const auto record = engine_->GetDownloadRecord(id);
    if (!record || record->state == TaskState::Completed) {
        return;
    }
    const auto state = record->state;
    if (state == TaskState::Verifying) {
        main_window_->Window().ShowTrayBalloon(L"Refresh Download Address",
                                               L"Wait for file verification to finish.");
        return;
    }
    if ((state == TaskState::Starting || state == TaskState::Downloading ||
         state == TaskState::Queued) && !engine_->Pause(id)) {
        main_window_->Window().ShowTrayBalloon(L"Refresh Download Address",
                                               L"Could not pause the download.");
        return;
    }
    pending_refresh_id_ = id;
    main_window_->SetRefreshNotice(record->filename.empty() ? "this download" : record->filename);

    const auto page = Url::Parse(record->referer);
    if (!page || (page->scheme != "http" && page->scheme != "https") ||
        !page->username.empty() || !page->password.empty() ||
        record->referer.find_first_of(" \"\t\\") != std::string::npos) {
        return;
    }
    const auto address = Utf8ToWide(record->referer);
    SHELLEXECUTEINFOW open{};
    open.cbSize = sizeof(open);
    open.fMask = SEE_MASK_FLAG_NO_UI;
    open.hwnd = main_window_->Hwnd();
    open.lpVerb = L"open";
    open.lpFile = address ? address->c_str() : nullptr;
    open.nShow = SW_SHOWNORMAL;
    if (!address || ShellExecuteExW(&open) == FALSE) {
        main_window_->Window().ShowTrayBalloon(L"Refresh Download Address",
                                               L"Open the download page in your browser.");
    }
}

void App::CancelAddressRefresh() {
    pending_refresh_id_.reset();
    main_window_->SetRefreshNotice(std::nullopt);
}

bool App::ConsumeAddressRefresh(const PipeCommand& cmd) {
    if (!pending_refresh_id_ || !cmd.browser_capture) {
        return false;
    }
    const auto id = *pending_refresh_id_;
    CancelAddressRefresh();
    // Keep the capture intact for the normal Add URL flow if the target is no longer eligible.
    if (!engine_->RefreshDownloadAddress(id, cmd.url, cmd.referer, cmd.cookies, cmd.user_agent)) {
        return false;
    }
    auto& window = main_window_->Window();
    window.ShowAndRestore();
    if (!engine_->Resume(id)) {
        window.ShowTrayBalloon(L"Refresh Download Address",
                               L"Address updated, but the download could not resume.");
    } else if (engine_->Settings().show_progress_windows) {
        OpenProgressWindow(id);
    }
    return true;
}

void App::ProcessWake() {
    if (!engine_ || !main_window_) {
        return;
    }
    const auto snap = engine_->Snapshot();
    main_window_->OnSnapshot(snap);
    if (pending_refresh_id_ && snap &&
        std::ranges::none_of(snap->items, [this](const DownloadItemSnapshot& item) {
            return item.id == *pending_refresh_id_ &&
                   (item.state == TaskState::Paused || item.state == TaskState::Failed ||
                    item.state == TaskState::Cancelled);
        })) {
        CancelAddressRefresh();
    }
    SetSystemSleepInhibited(snap && snap->active_count > 0U);

    if (snap) {
        for (auto it = progress_windows_.begin(); it != progress_windows_.end();) {
            if (!it->second || !it->second->IsOpen()) {
                it = progress_windows_.erase(it);
                continue;
            }
            const auto item_it = std::find_if(snap->items.begin(), snap->items.end(),
                                              [id = it->first](const DownloadItemSnapshot& s) {
                                                  return s.id == id;
                                              });
            if (item_it != snap->items.end()) {
                it->second->UpdateFromSnapshot(*item_it);
            }
            ++it;
        }
    }

    std::vector<PendingCompletion> completions;
    std::vector<PendingPostAction> post_actions;
    std::vector<PipeCommand> pipe_cmds;
    {
        std::scoped_lock lk(pending_mutex_);
        completions.swap(pending_completions_);
        post_actions.swap(pending_post_actions_);
        pipe_cmds.swap(pending_pipe_cmds_);
    }

    for (auto& cmd : pipe_cmds) {
        if (cmd.kind == PipeCommand::Kind::Show) {
            main_window_->Window().ShowAndRestore();
        } else if (cmd.kind == PipeCommand::Kind::Batch && !cmd.batch_text.empty() && batch_dlg_) {
            batch_dlg_->Open(DialogOwnerIfForeground(), IsDarkThemeActive(),
                             std::move(cmd.batch_text));
        } else if (cmd.kind == PipeCommand::Kind::Add && LooksLikeHttpUrl(cmd.url)) {
            if (ConsumeAddressRefresh(cmd)) {
                continue;
            }
            AddUrlPrefill prefill;
            prefill.url = std::move(cmd.url);
            prefill.user_agent = std::move(cmd.user_agent);
            prefill.filename = std::move(cmd.filename);
            prefill.referer = std::move(cmd.referer);
            prefill.cookies = std::move(cmd.cookies);
            prefill.category = std::move(cmd.category);
            prefill.save_dir = std::move(cmd.save_dir);
            OpenAddUrlDialog(std::move(prefill));
        }
    }

    for (const auto& c : completions) {
        if (!c.result) {
            continue;
        }
        if (auto pw_it = progress_windows_.find(c.id); pw_it != progress_windows_.end()) {
            pw_it->second->Close();
            progress_windows_.erase(pw_it);
        }
        const auto settings = engine_->Settings();
        if (!settings.show_progress_windows) {
            continue;
        }
        if (snap) {
            const auto item_it = std::find_if(snap->items.begin(), snap->items.end(),
                                              [id = c.id](const DownloadItemSnapshot& s) {
                                                  return s.id == id;
                                              });
            if (item_it != snap->items.end()) {
                if (main_window_->Window().IsVisible()) {
                    CompletedDownloadInfo info;
                    info.filename = item_it->filename;
                    info.url = item_it->url;
                    info.final_path = *c.result;
                    info.total_size = item_it->total_size.value_or(item_it->downloaded_bytes);
                    info.added_at_epoch_sec = item_it->added_at_epoch_sec;
                    info.completed_at_epoch_sec = item_it->completed_at_epoch_sec;
                    complete_dlg_->Open(DialogOwnerIfForeground(), IsDarkThemeActive(),
                                        std::move(info));
                } else {
                    main_window_->Window().ShowTrayBalloon(
                        L"Download Complete", Utf8ToWide(item_it->filename).value_or(L"File saved"));
                }
            }
        }
    }

    for (const auto& pa : post_actions) {
        ExecutePostAction(pa.action, pa.command);
    }
}

void App::OpenAddUrlDialog(AddUrlPrefill prefill) {
    if (!main_window_ || !add_url_dlg_) {
        return;
    }
    add_url_dlg_->Open(DialogOwnerIfForeground(), IsDarkThemeActive(), std::move(prefill),
                       [this](AddDownloadRequest req) {
                           const bool start_now = req.start_immediately;
                           const auto added = engine_->AddDownload(std::move(req));
                           if (added && start_now && engine_->Settings().show_progress_windows) {
                               OpenProgressWindow(*added);
                           }
                       });
}

void App::OpenProgressWindow(DownloadId id) {
    if (!main_window_ || !engine_) {
        return;
    }
    if (auto it = progress_windows_.find(id); it != progress_windows_.end() && it->second) {
        if (it->second->IsOpen()) {
            return;
        }
        progress_windows_.erase(it);
    }
    const auto snap = engine_->Snapshot();
    if (!snap) {
        return;
    }
    const auto item_it = std::find_if(snap->items.begin(), snap->items.end(),
                                      [id](const DownloadItemSnapshot& s) { return s.id == id; });
    if (item_it == snap->items.end()) {
        return;
    }
    auto pw = std::make_unique<ProgressWindow>(gpu_, *engine_, id, fonts_, palette_);
    if (pw->Open(DialogOwnerIfForeground(), IsDarkThemeActive(), *item_it, [](DownloadId) {})) {
        progress_windows_.emplace(id, std::move(pw));
    }
}

void App::HandleDroppedFiles(const std::vector<std::filesystem::path>& files) {
    for (const auto& p : files) {
        std::ifstream in(p);
        if (!in.is_open()) {
            continue;
        }
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("URL=", 0) == 0) {
                line.erase(0, 4);
            }
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
                line.pop_back();
            }
            if (LooksLikeHttpUrl(line)) {
                AddDownloadRequest req;
                req.url = line;
                (void)engine_->AddDownload(std::move(req));
            }
        }
    }
}

void App::HandleDroppedOrClipboardUrl(std::string url) {
    OpenAddUrlDialog(AddUrlPrefill{std::move(url), {}, {}, {}, {}, {}, {}});
}

void App::ExecutePostAction(PostQueueAction action, const std::string& command) {
    switch (action) {
    case PostQueueAction::Sleep:
        (void)ExecuteSystemPowerAction(SystemPowerAction::Sleep);
        break;
    case PostQueueAction::Hibernate:
        (void)ExecuteSystemPowerAction(SystemPowerAction::Hibernate);
        break;
    case PostQueueAction::Shutdown:
        (void)ExecuteSystemPowerAction(SystemPowerAction::Shutdown);
        break;
    case PostQueueAction::RunCommand:
        if (!command.empty()) {
            (void)RunPostDownloadCommand(command, "", state_dir_);
        }
        break;
    case PostQueueAction::None:
    default:
        break;
    }
}

int App::RunSelfTest() {
    std::error_code ec;
    const auto unique_tag = std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const auto temp_dir = std::filesystem::temp_directory_path(ec) / ("rdm_selftest_" + unique_tag);
    std::filesystem::create_directories(temp_dir, ec);

    AppStartupOptions opts;
    opts.portable = true;
    opts.state_dir_override = temp_dir;
    if (!InitEngineAndState(opts, false)) {
        std::filesystem::remove_all(temp_dir, ec);
        return 2;
    }

    auto render_check = [&](int w, int h, auto&& draw_fn,
                            std::optional<bool> warning_banner = std::nullopt,
                            bool refresh_banner = false) -> bool {
        const SkImageInfo info = SkImageInfo::MakeN32Premul(w, h);
        sk_sp<SkSurface> surf =
            SkSurfaces::RenderTarget(gpu_.GrContext(), skgpu::Budgeted::kNo, info);
        if (!surf) {
            return false;
        }
        SkCanvas* canvas = surf->getCanvas();
        if (canvas == nullptr) {
            return false;
        }
        canvas->clear(ToSkColor(palette_.bg_surface));
        draw_fn(canvas, static_cast<float>(w), static_cast<float>(h));
        gpu_.GrContext()->flushAndSubmit(surf.get(), GrSyncCpu::kYes);

        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
        if (!surf->readPixels(info, pixels.data(), static_cast<std::size_t>(w) * 4U, 0, 0)) {
            return false;
        }
        if (warning_banner.has_value()) {
            const SkPixmap image(info, pixels.data(), static_cast<std::size_t>(w) * 4U);
            const bool warning_accent = image.getColor(1, 100) == ToSkColor(palette_.status_warning);
            const int refresh_y = *warning_banner ? 132 : 100;
            const bool refresh_accent =
                image.getColor(1, refresh_y) == ToSkColor(palette_.accent_primary);
            return warning_accent == *warning_banner && refresh_accent == refresh_banner;
        }
        const std::uint32_t bg = pixels.front();
        return std::any_of(pixels.begin(), pixels.end(), [bg](std::uint32_t p) { return p != bg; });
    };

    MainWindow mw(gpu_, *engine_, fonts_, palette_, ui_state_, MainWindowActions{});
    mw.OnSnapshot(engine_->Snapshot(), false);

    DownloadItemSnapshot sample_item;
    sample_item.id = 1;
    sample_item.url = "https://example.com/payload.bin";
    sample_item.filename = "payload.bin";
    sample_item.category = "General";
    sample_item.save_dir = temp_dir;
    sample_item.state = TaskState::Downloading;
    sample_item.total_size = 4096ULL * 1024ULL;
    sample_item.downloaded_bytes = 2048ULL * 1024ULL;
    sample_item.speed_bps = 1024ULL * 1024ULL;
    sample_item.eta_seconds = 2;
    sample_item.active_connections = 4;
    sample_item.max_connections = 8;
    sample_item.segments = {
        {1, 0, 512ULL * 1024ULL, 1024ULL * 1024ULL},
        {2, 1024ULL * 1024ULL, 1536ULL * 1024ULL, 2048ULL * 1024ULL},
    };
    ProgressWindow pw(gpu_, *engine_, 1, fonts_, palette_);
    pw.UpdateFromSnapshot(sample_item, false);

    bool ok = true;
    const auto render_main = [&mw](SkCanvas* c, float w, float h) { mw.RenderOffscreen(c, w, h); };
    ok &= render_check(1160, 680, render_main);
    ok &= render_check(1160, 680, render_main, false);
    mw.SetCrashNotice(CrashNotice{});
    ok &= render_check(1160, 680, render_main, true);
    mw.SetRefreshNotice("test.zip");
    ok &= render_check(1160, 680, render_main, true, true);
    mw.SetCrashNotice(std::nullopt);
    ok &= render_check(1160, 680, render_main, false, true);
    mw.SetRefreshNotice(std::nullopt);
    ok &= render_check(1160, 680, render_main, false);
    ok &= render_check(520, 252, [&](SkCanvas* c, float w, float h) { pw.RenderOffscreen(c, w, h); });
    ok &= render_check(560, 226, [&](SkCanvas* c, float w, float h) { add_url_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(520, 288, [&](SkCanvas* c, float w, float h) { checksum_dlg_->RenderOffscreen(c, w, h); });
    CategoryDialog category(gpu_, fonts_, palette_);
    ok &= render_check(460, 268, [&](SkCanvas* c, float w, float h) { category.RenderOffscreen(c, w, h); });
    ok &= render_check(540, 416, [&](SkCanvas* c, float w, float h) { properties_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(580, 440, [&](SkCanvas* c, float w, float h) { batch_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(580, 372, [&](SkCanvas* c, float w, float h) { settings_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(500, 360, [&](SkCanvas* c, float w, float h) { scheduler_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(500, 216, [&](SkCanvas* c, float w, float h) { complete_dlg_->RenderOffscreen(c, w, h); });
    ok &= render_check(440, 208, [&](SkCanvas* c, float w, float h) { remove_dlg_->RenderOffscreen(c, w, h); });

    const std::string long_probe = "2.45 GiB | Resumable (Range)";
    const float full_probe_w =
        fonts_.ui.measureText(long_probe.data(), long_probe.size(), SkTextEncoding::kUTF8);
    const std::string ell_near =
        EllipsizeText(long_probe, fonts_.ui, std::max(24.0F, full_probe_w - 1.0F));
    const std::string ell_narrow = EllipsizeText(long_probe, fonts_.ui, 48.0F);
    const std::string ell_utf8 = EllipsizeText("Professor-Layton-\xC3\xA9-World.zip", fonts_.ui, 60.0F);
    ok &= !ell_near.empty() && !ell_narrow.empty() && !ell_utf8.empty();

    // Exercise real Win32Window + WindowSurface creation/destruction for MainWindow, AddUrlDialog, ProgressWindow
    int open_crashes_count = 0;
    MainWindowActions actions;
    actions.on_open_crashes = [&open_crashes_count] { ++open_crashes_count; };
    int cancel_count = 0;
    actions.on_cancel_refresh_address = [this, &cancel_count] {
        ++cancel_count;
        main_window_->SetRefreshNotice(std::nullopt);
    };
    main_window_ = std::make_unique<MainWindow>(gpu_, *engine_, fonts_, palette_, ui_state_,
                                                std::move(actions));
    if (!main_window_->Create(true, true)) {
        ok = false;
    } else {
        Win32Window::PumpPendingMessages();
        const HWND hwnd = main_window_->Hwnd();
        main_window_->SetCrashNotice(CrashNotice{});
        main_window_->SetRefreshNotice("test.zip");
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
        ok &= open_crashes_count == 1;
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_RETURN, 0);
        const auto render_live_main = [this](SkCanvas* c, float w, float h) {
            main_window_->RenderOffscreen(c, w, h);
        };
        ok &= render_check(1160, 680, render_live_main, false, true);
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
        (void)SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
        ok &= cancel_count == 1;
        PipeCommand add;
        add.kind = PipeCommand::Kind::Add;
        add.url = "https://example.com/file.zip";
        pending_refresh_id_ = 42;
        ok &= !ConsumeAddressRefresh(add) && pending_refresh_id_ == 42;
        add.browser_capture = true;
        ok &= !ConsumeAddressRefresh(add) && !pending_refresh_id_ && !add.url.empty();
        AddDownloadRequest queued;
        queued.url = add.url;
        queued.start_immediately = false;
        const auto target = engine_->AddDownload(std::move(queued));
        if (target) {
            StartAddressRefresh(*target);
            add.cookies.assign(65537, 'x');
            ok &= !ConsumeAddressRefresh(add) && !pending_refresh_id_ && !add.url.empty();
            ok &= engine_->Remove(*target).has_value();
        } else {
            ok = false;
        }
        ok &= render_check(1160, 680, render_live_main, false);

        ok &= about_dlg_->Open(hwnd, true, AboutDialogInfo{
                                               .portable = true,
                                               .state_dir = temp_dir,
                                               .on_open_crashes = [] {},
                                           });
        Win32Window::PumpPendingMessages();
        ok &= render_check(480, 396, [this](SkCanvas* c, float w, float h) {
            about_dlg_->RenderOffscreen(c, w, h);
        });
        about_dlg_->Close();
        Win32Window::PumpPendingMessages();

        ok &= add_url_dlg_->Open(nullptr, true, {}, [](AddDownloadRequest) {});
        Win32Window::PumpPendingMessages();
        if (const HWND dialog = add_url_dlg_->Hwnd()) {
            const auto dpi = static_cast<int>(GetDpiForWindow(dialog));
            const auto pointer = [dialog, dpi](UINT msg, int x, int y) {
                (void)SendMessageW(dialog, msg, msg == WM_LBUTTONDOWN ? MK_LBUTTON : 0,
                                   MAKELPARAM(MulDiv(x, dpi, 96), MulDiv(y, dpi, 96)));
            };
            const auto cursor_is = [dialog](LPCWSTR resource) {
                (void)SendMessageW(dialog, WM_SETCURSOR, 0, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
                return GetCursor() == LoadCursorW(nullptr, resource);
            };
            const auto click = [&pointer](int x, int y) {
                pointer(WM_LBUTTONDOWN, x, y);
                pointer(WM_LBUTTONUP, x, y);
            };
            pointer(WM_MOUSEMOVE, 100, 95);
            ok &= cursor_is(IDC_IBEAM);
            click(100, 62); // Open Category over the file-name field.
            pointer(WM_MOUSEMOVE, 100, 95);
            ok &= cursor_is(IDC_ARROW);
            click(510, 203); // Dismiss the popup without activating Cancel behind it.
            ok &= add_url_dlg_->IsOpen();
            if (add_url_dlg_->IsOpen()) {
                pointer(WM_MOUSEMOVE, 100, 95);
                ok &= cursor_is(IDC_IBEAM);
                click(510, 203);
                ok &= !add_url_dlg_->IsOpen();
            }
        }
        add_url_dlg_->Close();
        Win32Window::PumpPendingMessages();

        ProgressWindow real_pw(gpu_, *engine_, 1, fonts_, palette_);
        (void)real_pw.Open(nullptr, true, sample_item, [](DownloadId) {});
        Win32Window::PumpPendingMessages();
        real_pw.Close();
        Win32Window::PumpPendingMessages();
    }

    ShutdownAll();
    std::filesystem::remove_all(temp_dir, ec);
    return ok ? 0 : 3;
}

} // namespace rdm
