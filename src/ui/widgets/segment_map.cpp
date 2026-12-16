#include "ui/widgets/segment_map.hpp"

#include "ui/widgets/widgets.hpp"

#include "include/core/SkRRect.h"

#include <algorithm>
#include <format>

namespace rdm {

void DrawSegmentMap(SkCanvas* canvas, SkRect rect, std::uint64_t total_size,
                    std::span<const SegmentProgress> segments, const ThemePalette& palette,
                    const SkFont* label_font) {
    if (canvas == nullptr || rect.width() <= 8.0F || rect.height() <= 8.0F) {
        return;
    }

    SkRect bar_rect = rect;
    if (label_font != nullptr && rect.height() >= 40.0F) {
        std::size_t active_segs = 0;
        for (const auto& seg : segments) {
            if (seg.cursor < seg.end) {
                ++active_segs;
            }
        }
        const std::string cap =
            total_size == 0ULL
                ? "Single stream (unknown length)"
                : std::format("{} segments ({} active)", segments.size(), active_segs);
        DrawTextBox(canvas, cap, *label_font, palette.text_muted,
                    SkRect::MakeXYWH(rect.left(), rect.top(), rect.width() * 0.56F, 16.0F),
                    TextAlign::Left, true);

        if (rect.width() >= 220.0F) {
            float rx = rect.right();
            auto draw_key = [&](std::string_view text, ColorRgba col) {
                const float tw =
                    label_font->measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
                rx -= tw;
                DrawTextBox(canvas, text, *label_font, palette.text_muted,
                            SkRect::MakeXYWH(rx, rect.top(), tw + 2.0F, 16.0F), TextAlign::Left,
                            false);
                rx -= 9.0F;
                SkPaint dp;
                dp.setAntiAlias(true);
                dp.setColor(ToSkColor(col));
                canvas->drawCircle(rx + 2.5F, rect.top() + 8.0F, 2.5F, dp);
                rx -= 10.0F;
            };
            draw_key("Remaining", palette.bg_elevated);
            draw_key("Active", palette.status_downloading);
            draw_key("Done", palette.status_completed);
        }
        bar_rect = SkRect::MakeLTRB(rect.left(), rect.top() + 20.0F, rect.right(), rect.bottom());
    }

    const SkRRect frame = SkRRect::MakeRectXY(bar_rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkRect border_rect = bar_rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), border);

    if (total_size == 0ULL || segments.empty()) {
        return;
    }

    const SkRect inner = SkRect::MakeLTRB(bar_rect.left() + 3.0F, bar_rect.top() + 3.0F,
                                          bar_rect.right() - 3.0F, bar_rect.bottom() - 3.0F);
    const double total_d = static_cast<double>(total_size);

    canvas->save();
    canvas->clipRRect(SkRRect::MakeRectXY(inner, 2.0F, 2.0F), true);

    SkPaint track_paint;
    track_paint.setColor(ToSkColor(palette.bg_elevated));
    canvas->drawRect(inner, track_paint);

    for (const auto& seg : segments) {
        if (seg.end <= seg.begin) {
            continue;
        }
        const float x0 = inner.left() +
                         static_cast<float>(static_cast<double>(seg.begin) / total_d) * inner.width();
        const float x1 = inner.left() +
                         static_cast<float>(static_cast<double>(seg.end) / total_d) * inner.width();
        const std::uint64_t clamped_cur = std::clamp(seg.cursor, seg.begin, seg.end);
        const float xc =
            inner.left() + static_cast<float>(static_cast<double>(clamped_cur) / total_d) * inner.width();

        if (xc > x0) {
            SkPaint done_paint;
            done_paint.setColor(ToSkColor(palette.status_completed));
            canvas->drawRect(
                SkRect::MakeLTRB(x0, inner.top(), std::max(x0 + 1.0F, xc), inner.bottom()),
                done_paint);
        }

        if (seg.cursor < seg.end && x1 > xc) {
            const float head_w = std::min(x1 - xc, 6.0F);
            SkPaint head_paint;
            head_paint.setColor(ToSkColor(palette.status_downloading));
            canvas->drawRect(
                SkRect::MakeLTRB(xc, inner.top(), std::min(x1, xc + head_w), inner.bottom()),
                head_paint);
        }
    }

    canvas->restore();
}

} // namespace rdm
