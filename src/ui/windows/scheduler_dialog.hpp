#pragma once

#include "engine/engine.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <array>
#include <string>

namespace rdm {

class SchedulerDialog {
public:
    SchedulerDialog(GpuContext& gpu, Engine& engine, const UiFonts& fonts,
                    const ThemePalette& palette) noexcept
        : engine_(engine), fonts_(fonts), palette_(palette), host_(gpu) {}

    bool Open(HWND owner, bool dark_title_bar);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Layout(float width, float height) noexcept;
    void Save();

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;

    bool enabled_{false};
    std::uint8_t days_mask_{0x7F};
    TextInputState start_input_{"00:00", "HH:MM"};
    TextInputState stop_input_{"06:00", "HH:MM"};
    TextInputState cmd_input_{"", "Optional executable or command with {file}"};
    DropdownState action_dd_;
    std::string error_text_;

    SkRect enabled_rect_{SkRect::MakeEmpty()};
    SkRect start_rect_{SkRect::MakeEmpty()};
    SkRect stop_rect_{SkRect::MakeEmpty()};
    std::array<SkRect, 7> day_rects_{};
    SkRect action_rect_{SkRect::MakeEmpty()};
    SkRect cmd_rect_{SkRect::MakeEmpty()};
    SkRect start_queue_btn_{SkRect::MakeEmpty()};
    SkRect stop_queue_btn_{SkRect::MakeEmpty()};
    SkRect save_btn_{SkRect::MakeEmpty()};
    SkRect cancel_btn_{SkRect::MakeEmpty()};

    bool cursor_visible_{true};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
