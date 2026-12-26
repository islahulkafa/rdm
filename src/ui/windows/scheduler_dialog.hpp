#pragma once

#include "engine/engine.hpp"
#include "ui/layout/scheduler_form.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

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
    void Save(bool close_after);
    void Focus(SchedField field, bool select_all = false);
    void Activate(SchedField field);
    void MouseDown(float x, float y, bool shift);
    void MouseUp(float x, float y);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void CycleFocus(bool shift);
    void EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift);
    void DrawSingleField(SkCanvas* canvas, SchedField id, SkRect rect, const char* label);
    [[nodiscard]] bool Enabled(SchedField field) const;
    [[nodiscard]] TextInputState* Input(SchedField field) noexcept;
    [[nodiscard]] static SkRect FieldRect(SchedField field) noexcept;

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;

    SchedulerForm form_{AppSettings{}};
    SchedField focus_{SchedField::Enable};
    SchedField pressed_{SchedField::None};
    SchedField invalid_{SchedField::None};
    DropdownState action_dd_;
    std::string error_text_;
    bool cursor_visible_{true};
    bool keyboard_focus_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
