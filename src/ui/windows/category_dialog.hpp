#pragma once

#include "engine/settings.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include <array>
#include <functional>
#include <optional>
#include <string>

namespace rdm {

class CategoryDialog {
public:
    using SubmitCallback = std::function<std::string(CategoryRule)>;

    CategoryDialog(GpuContext& gpu, const UiFonts& fonts, const ThemePalette& palette) noexcept
        : fonts_(fonts), palette_(palette), host_(gpu) {}

    bool Open(HWND owner, bool dark_title_bar, const std::optional<CategoryRule>& rule,
              bool name_locked, SubmitCallback on_submit);
    void Close() noexcept;
    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    enum class Field { Name, Extensions, Folder, Browse, Accept, Cancel };
    static constexpr std::array kOrder{Field::Name,   Field::Extensions, Field::Folder,
                                       Field::Browse, Field::Accept,     Field::Cancel};

    [[nodiscard]] SkRect Bounds(Field field) const;
    [[nodiscard]] std::string_view Label(Field field) const;
    [[nodiscard]] TextInputState* Input(Field field);
    [[nodiscard]] bool Enabled(Field field) const;
    void Focus(Field field, bool select_all);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void MouseButtonChanged(bool down, float x, float y, bool shift);
    void MouseMove(float x, float y);
    void Activate(Field field);
    void Submit();

    const UiFonts& fonts_;
    ThemePalette palette_;
    TextInputState name_{"", ""};
    TextInputState extensions_{"", "zip, rar, 7z (comma-separated)"};
    TextInputState folder_{"", "Use the default folder"};
    std::vector<std::string> original_extensions_;
    SubmitCallback on_submit_;
    std::string error_;
    Field focus_{Field::Name};
    std::optional<Field> pressed_;
    bool name_locked_{false};
    bool cursor_visible_{true};
    bool keyboard_focus_{true};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};
    float width_{460.0F};
    float height_{268.0F};
    SkiaWindowHost host_;
};

} // namespace rdm
