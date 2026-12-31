#pragma once

#include "engine/engine.hpp"
#include "os/pipe.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
#include "ui/platform/gpu_context.hpp"
#include "ui/windows/about_dialog.hpp"
#include "ui/windows/add_url_dialog.hpp"
#include "ui/windows/batch_dialog.hpp"
#include "ui/windows/checksum_dialog.hpp"
#include "ui/windows/download_complete_dialog.hpp"
#include "ui/windows/main_window.hpp"
#include "ui/windows/progress_window.hpp"
#include "ui/windows/properties_dialog.hpp"
#include "ui/windows/remove_dialog.hpp"
#include "ui/windows/scheduler_dialog.hpp"
#include "ui/windows/settings_dialog.hpp"
#include "ui/windows/ui_fonts.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rdm {

struct AppStartupOptions {
    bool portable{false};
    bool start_minimized{false};
    std::optional<std::filesystem::path> state_dir_override;
    std::optional<std::string> initial_url;
};

class App {
public:
    App() = default;
    ~App() noexcept;

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    [[nodiscard]] int Run(const AppStartupOptions& opts);
    [[nodiscard]] int RunSelfTest();

private:
    struct PendingCompletion {
        DownloadId id{0};
        Result<std::filesystem::path> result{std::filesystem::path{}};
    };

    struct PendingPostAction {
        PostQueueAction action{PostQueueAction::None};
        std::string command;
    };

    [[nodiscard]] bool InitEngineAndState(const AppStartupOptions& opts, bool load_state);
    void ShutdownAll() noexcept;
    void RefreshTheme();
    void OpenCrashDirectory() const;
    [[nodiscard]] bool IsDarkThemeActive() const noexcept;
    [[nodiscard]] HWND DialogOwnerIfForeground() const noexcept;

    void ProcessWake();
    void StartAddressRefresh(DownloadId id);
    void CancelAddressRefresh();
    bool ConsumeAddressRefresh(const PipeCommand& cmd);
    void OpenAddUrlDialog(AddUrlPrefill prefill);
    void OpenProgressWindow(DownloadId id);
    void OpenChecksumDialog(DownloadId id, HWND owner);
    void HandleDroppedFiles(const std::vector<std::filesystem::path>& files);
    void HandleDroppedOrClipboardUrl(std::string url);
    void ExecutePostAction(PostQueueAction action, const std::string& command);

    bool portable_{false};
    bool crash_reporting_active_{false};
    std::filesystem::path state_dir_;
    std::filesystem::path ui_state_path_;

    GpuContext gpu_;
    SingleInstanceMutex single_instance_;
    PipeServer pipe_server_;
    UiFonts fonts_;
    ThemePalette palette_{ThemePalette::Dark()};
    UiState ui_state_;
    std::unique_ptr<Engine> engine_;
    std::unique_ptr<MainWindow> main_window_;
    std::unordered_map<DownloadId, std::unique_ptr<ProgressWindow>> progress_windows_;

    std::unique_ptr<AddUrlDialog> add_url_dlg_;
    std::unique_ptr<BatchDialog> batch_dlg_;
    std::unique_ptr<PropertiesDialog> properties_dlg_;
    std::unique_ptr<VerifyChecksumDialog> checksum_dlg_;
    std::unique_ptr<SettingsDialog> settings_dlg_;
    std::unique_ptr<SchedulerDialog> scheduler_dlg_;
    std::unique_ptr<RemoveDialog> remove_dlg_;
    std::unique_ptr<AboutDialog> about_dlg_;
    std::unique_ptr<DownloadCompleteDialog> complete_dlg_;

    std::optional<DownloadId> pending_refresh_id_;
    std::string last_clipboard_url_;
    std::mutex pending_mutex_;
    std::vector<PendingCompletion> pending_completions_;
    std::vector<PendingPostAction> pending_post_actions_;
    std::vector<PipeCommand> pending_pipe_cmds_;
};

} // namespace rdm
