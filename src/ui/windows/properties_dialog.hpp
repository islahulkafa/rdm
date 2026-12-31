#pragma once

#include "engine/engine.hpp"
#include "ui/layout/properties_form.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <functional>
#include <optional>
#include <string>

namespace rdm {

class PropertiesDialog {
public:
    using DoneCallback = std::function<void()>;
    using VerifyCallback = std::function<void(DownloadId)>;

    PropertiesDialog(GpuContext& gpu, Engine& engine, const UiFonts& fonts,
                     const ThemePalette& palette) noexcept
        : engine_(engine), fonts_(fonts), palette_(palette), host_(gpu) {}

    bool Open(HWND owner, bool dark_title_bar, DownloadId id, DoneCallback on_done = {},
              VerifyCallback on_verify = {});
    void Close() noexcept;
    [[nodiscard]] HWND Hwnd() const noexcept { return host_.Window().Hwnd(); }
    [[nodiscard]] bool IsOpen() const noexcept { return Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Save(bool resume_after);
    void Focus(PropField field, bool select_all = false);
    void SelectDropdownOption(std::size_t index);
    void Activate(PropField field);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void Enter();
    void MouseDown(float x, float y, bool shift);
    void MouseUp(float x, float y);
    void EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift);
    void CycleFocus(bool shift);
    void DrawSingleField(SkCanvas* canvas, PropField id, SkRect rect);
    void DrawFields(SkCanvas* canvas);
    [[nodiscard]] bool Enabled(PropField field) const noexcept;
    [[nodiscard]] bool Visible(PropField field) const noexcept;
    [[nodiscard]] TextInputState* Input(PropField field) noexcept;
    [[nodiscard]] static SkRect FieldRect(PropField field) noexcept;

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    DoneCallback on_done_;
    VerifyCallback on_verify_;

    PropertiesForm form_{DownloadRecord{}, AppSettings{}};
    PropField focus_{PropField::Url};
    PropField pressed_{PropField::None};
    PropField invalid_{PropField::None};
    PropField dropdown_field_{PropField::None};
    DropdownState dropdown_;
    std::string error_text_;
    bool cursor_visible_{true};
    bool keyboard_focus_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
