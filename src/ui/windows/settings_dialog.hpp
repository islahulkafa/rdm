#pragma once

#include "engine/engine.hpp"
#include "ui/layout/animation.hpp"
#include "ui/layout/settings_form.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/category_dialog.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include "include/core/SkCanvas.h"

#include <array>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace rdm {

class SettingsDialog {
public:
    using SavedCallback = std::function<void(const AppSettings&)>;
    using RegisterBrowserCallback = std::function<std::string()>;

    SettingsDialog(GpuContext& gpu, Engine& engine, const UiFonts& fonts,
                   const ThemePalette& palette) noexcept
        : engine_(engine), fonts_(fonts), palette_(palette), host_(gpu),
          category_dialog_(gpu, fonts, palette) {}

    bool Open(HWND owner, bool dark_title_bar, bool portable, SavedCallback on_saved,
              RegisterBrowserCallback on_register_browser = {});
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    void Save(bool close_after);
    void Focus(Setting field, bool select_all = false);
    void SelectPage(std::size_t page);
    void SelectOption(std::size_t index);
    void SelectCategory(std::size_t index);
    void OpenCategory(std::optional<std::size_t> index);
    [[nodiscard]] std::optional<std::size_t> CategoryAt(float x, float y) const;
    void Activate(Setting field);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void Arrow(bool forward);
    void MouseDown(float x, float y, bool shift);
    void PointerText(float x, float y, bool down, bool shift);
    void MouseUp(float x, float y);
    void EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift);
    void DrawInput(SkCanvas* canvas, Setting field, TextInputState& input);
    void DrawFolders(SkCanvas* canvas) const;
    void DrawField(SkCanvas* canvas, Setting field);
    void DrawPage(SkCanvas* canvas);
    [[nodiscard]] bool Enabled(Setting field) const;
    [[nodiscard]] TextInputState* Input(Setting field);

    Engine& engine_;
    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    bool portable_{false};
    SavedCallback on_saved_;
    RegisterBrowserCallback on_register_browser_;

    std::size_t active_tab_{0};
    SettingsForm form_{AppSettings{}};
    Setting focus_{Setting::Tabs};
    Setting pressed_{Setting::None};
    Setting invalid_{Setting::None};
    DropdownState dropdown_;
    bool reveal_{false};
    std::size_t selected_cat_{0};
    ScrollState scroll_;
    std::string integration_status_;
    std::string error_text_;

    bool cursor_visible_{true};
    bool keyboard_focus_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    AnimatedFloat tab_ind_x_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F};
    AnimatedFloat tab_ind_w_{0.0F, 0.0F, AnimTiming::kGlideLambda, 0.25F};
    std::chrono::steady_clock::time_point last_anim_tick_{};
    bool dark_title_bar_{false};
    CategoryDialog category_dialog_;
};

} // namespace rdm
