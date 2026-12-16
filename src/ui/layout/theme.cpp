#include "ui/layout/theme.hpp"

#include <algorithm>
#include <cmath>

namespace rdm {

namespace {

[[nodiscard]] double RelativeLuminance(ColorRgba c) noexcept {
    auto linearize = [](std::uint8_t channel) -> double {
        const double s = static_cast<double>(channel) / 255.0;
        return s <= 0.04045 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linearize(c.r) + 0.7152 * linearize(c.g) + 0.0722 * linearize(c.b);
}

} // namespace

ThemePalette ThemePalette::Dark() noexcept {
    return ThemePalette{.bg_sidebar = {25, 25, 25, 255},
                        .bg_canvas = {25, 25, 25, 255},
                        .bg_surface = {32, 32, 32, 255},
                        .bg_elevated = {45, 45, 45, 255},
                        .bg_selected = {0, 95, 184, 255},
                        .border_subtle = {56, 56, 56, 255},
                        .border_strong = {82, 82, 82, 255},
                        .text_primary = {242, 242, 242, 255},
                        .text_secondary = {196, 196, 196, 255},
                        .text_muted = {156, 156, 156, 255},
                        .accent_primary = {0, 103, 192, 255},
                        .text_on_accent = {255, 255, 255, 255},
                        .status_downloading = {78, 201, 105, 255},
                        .status_completed = {96, 180, 245, 255},
                        .status_warning = {240, 184, 72, 255},
                        .status_paused = {160, 160, 160, 255},
                        .status_error = {242, 104, 96, 255},
                        .icon_blue = {88, 174, 242, 255},
                        .icon_green = {78, 201, 105, 255},
                        .icon_orange = {228, 176, 68, 255},
                        .icon_red = {236, 102, 94, 255},
                        .icon_teal = {68, 186, 196, 255}};
}

ThemePalette ThemePalette::Light() noexcept {
    return ThemePalette{.bg_sidebar = {255, 255, 255, 255},
                        .bg_canvas = {255, 255, 255, 255},
                        .bg_surface = {242, 242, 242, 255},
                        .bg_elevated = {232, 234, 238, 255},
                        .bg_selected = {0, 102, 204, 255},
                        .border_subtle = {212, 212, 212, 255},
                        .border_strong = {160, 160, 160, 255},
                        .text_primary = {20, 20, 20, 255},
                        .text_secondary = {68, 68, 68, 255},
                        .text_muted = {94, 94, 94, 255},
                        .accent_primary = {0, 103, 192, 255},
                        .text_on_accent = {255, 255, 255, 255},
                        .status_downloading = {16, 124, 16, 255},
                        .status_completed = {0, 103, 192, 255},
                        .status_warning = {157, 93, 0, 255},
                        .status_paused = {96, 96, 96, 255},
                        .status_error = {196, 43, 28, 255},
                        .icon_blue = {0, 103, 192, 255},
                        .icon_green = {16, 124, 65, 255},
                        .icon_orange = {196, 124, 16, 255},
                        .icon_red = {196, 43, 28, 255},
                        .icon_teal = {14, 122, 138, 255}};
}

double ContrastRatio(ColorRgba fg, ColorRgba bg) noexcept {
    const double l1 = RelativeLuminance(fg);
    const double l2 = RelativeLuminance(bg);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

} // namespace rdm
