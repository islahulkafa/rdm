#pragma once

#include "engine/engine.hpp"
#include "ui/layout/batch_form.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <filesystem>
#include <functional>
#include <string>

namespace rdm {

enum class BatchField : std::uint8_t {
    None = 0,
    Pattern,
    Expand,
    Paste,
    ImportFile,
    SelectAll,
    ClearAll,
    List,
    Category,
    SaveDir,
    Browse,
    Later,
    StartAll,
    Cancel,
};

class BatchDialog {
public:
    using SubmittedCallback = std::function<void(std::size_t added_count)>;

    BatchDialog(GpuContext& gpu, Engine& engine, const UiFonts& fonts,
                const ThemePalette& palette) noexcept
        : engine_(engine), fonts_(fonts), palette_(palette), host_(gpu) {}

    bool Open(HWND owner, bool dark_title_bar, std::string initial_text = {},
              SubmittedCallback on_submitted = {});
    bool LoadFromFile(const std::filesystem::path& path);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void SyncScroll();
    void Submit(bool start_immediately);
    void Focus(BatchField field, bool select_all = false);
    void Activate(BatchField field);
    void MouseDown(float x, float y, bool shift);
    void MouseUp(float x, float y);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void CycleFocus(bool shift);
    void EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift);
    void DrawList(SkCanvas* canvas) const;
    [[nodiscard]] bool Enabled(BatchField field) const noexcept;
    [[nodiscard]] TextInputState* Input(BatchField field) noexcept;
    [[nodiscard]] static SkRect FieldRect(BatchField field) noexcept;

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    SubmittedCallback on_submitted_;

    BatchForm form_{AppSettings{}};
    BatchField focus_{BatchField::Pattern};
    BatchField pressed_{BatchField::None};
    DropdownState dropdown_;
    ScrollState scroll_;
    std::string error_text_;
    bool cursor_visible_{true};
    bool keyboard_focus_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
};

} // namespace rdm
