#pragma once

#include "engine/engine.hpp"
#include "ui/layout/progress_layout.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/speed_chart.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <chrono>
#include <functional>

namespace rdm {

class ProgressWindow {
public:
    using ClosedCallback = std::function<void(DownloadId)>;

    ProgressWindow(GpuContext& gpu, Engine& engine, DownloadId id, const UiFonts& fonts,
                   const ThemePalette& palette) noexcept
        : engine_(engine), id_(id), fonts_(fonts), palette_(palette), host_(gpu) {}
    ~ProgressWindow() noexcept;

    bool Open(HWND owner, bool dark_title_bar, const DownloadItemSnapshot& initial,
              ClosedCallback on_closed);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }
    [[nodiscard]] DownloadId Id() const noexcept { return id_; }

    void UpdateFromSnapshot(const DownloadItemSnapshot& item, bool force = false);
    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Activate(ProgressControl control);
    void HandleKey(std::uint32_t key, bool shift);
    void DrawSummary(SkCanvas* canvas, float width) const;
    void DrawDetails(SkCanvas* canvas, float width) const;
    void DrawButton(SkCanvas* canvas, ProgressControl control, std::string_view text) const;

    Engine& engine_;
    DownloadId id_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    ClosedCallback on_closed_;

    DownloadItemSnapshot item_;
    SpeedChart chart_;
    std::chrono::steady_clock::time_point last_paint_{};
    bool subscribed_{false};

    ProgressLayout layout_;
    ProgressControl pressed_{ProgressControl::None};
    ProgressControl focus_{ProgressControl::None};
    bool keyboard_focus_{false};
    std::string_view action_feedback_;
    std::chrono::steady_clock::time_point action_feedback_until_{};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
