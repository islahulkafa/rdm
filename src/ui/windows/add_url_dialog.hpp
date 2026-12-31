#pragma once

#include "engine/engine.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace rdm {

struct AddUrlPrefill {
    std::string url;
    std::string filename;
    std::string referer;
    std::string cookies;
    std::string category;
    std::string save_dir;
    std::string user_agent;
};

class AddUrlDialog {
public:
    using SubmitCallback = std::function<void(AddDownloadRequest)>;

    AddUrlDialog(GpuContext& gpu, Engine& engine, const UiFonts& fonts,
                 const ThemePalette& palette) noexcept
        : engine_(engine), fonts_(fonts), palette_(palette), host_(gpu) {}
    ~AddUrlDialog() noexcept;

    bool Open(HWND owner, bool dark_title_bar, AddUrlPrefill prefill, SubmitCallback on_submit);
    void Close() noexcept;
    [[nodiscard]] HWND Hwnd() const noexcept { return host_.Window().Hwnd(); }
    [[nodiscard]] bool IsOpen() const noexcept { return Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    struct SharedProbeState {
        std::mutex mutex;
        bool alive{true};
        bool done{false};
        std::optional<Result<ProbeResult>> result;
    };

    void Layout(float width, float height) noexcept;
    void ToggleAdvanced() noexcept;
    void DropMismatchedCapture();
    void SelectCategory(std::size_t index, const AppSettings& settings);
    void LayoutCategoryPopup();
    void TriggerProbe();
    void PollProbeResult();
    void Submit(bool start_immediately);

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    SubmitCallback on_submit_;

    TextInputState url_input_{"", "https://example.com/archive.zip"};
    TextInputState filename_input_{"", "Auto-detected from URL or server"};
    TextInputState save_dir_input_{"", ""};
    TextInputState checksum_input_{"", "Optional: sha256:... or md5:..."};
    TextInputState user_input_{"", "Username (optional)"};
    TextInputState pass_input_{"", "Password (optional)"};

    DropdownState category_dd_;
    std::vector<std::string> category_options_;
    std::size_t selected_category_{0};
    std::size_t category_offset_{0};
    DropdownState conns_dd_;

    std::string probe_size_text_;
    std::string probe_resume_text_;
    std::string probe_error_text_;
    bool probe_resumable_{false};
    bool probing_{false};
    bool advanced_open_{false};
    std::string error_text_;
    std::string captured_url_;
    std::string user_agent_;
    std::string referer_;
    std::string cookies_;
    std::shared_ptr<SharedProbeState> probe_state_;

    SkRect url_rect_{SkRect::MakeEmpty()};
    SkRect probe_btn_{SkRect::MakeEmpty()};
    SkRect filename_rect_{SkRect::MakeEmpty()};
    SkRect save_dir_rect_{SkRect::MakeEmpty()};
    SkRect browse_btn_{SkRect::MakeEmpty()};
    SkRect cat_dd_rect_{SkRect::MakeEmpty()};
    SkRect preview_rect_{SkRect::MakeEmpty()};
    SkRect adv_group_rect_{SkRect::MakeEmpty()};
    SkRect conn_dd_rect_{SkRect::MakeEmpty()};
    SkRect checksum_rect_{SkRect::MakeEmpty()};
    SkRect user_rect_{SkRect::MakeEmpty()};
    SkRect pass_rect_{SkRect::MakeEmpty()};
    SkRect adv_btn_{SkRect::MakeEmpty()};
    SkRect download_btn_{SkRect::MakeEmpty()};
    SkRect queue_btn_{SkRect::MakeEmpty()};
    SkRect cancel_btn_{SkRect::MakeEmpty()};

    bool cursor_visible_{true};
    bool popup_click_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
