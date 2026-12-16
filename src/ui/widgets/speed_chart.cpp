#include "ui/widgets/speed_chart.hpp"

#include "ui/layout/widget_state.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"

#include <algorithm>

namespace rdm {

void SpeedChart::Clear() { samples_.clear(); }

void SpeedChart::PushSample(std::uint64_t download_bps) {
    if (samples_.size() >= kMaxSamples) {
        samples_.pop_front();
    }
    samples_.push_back(download_bps);
}

void SpeedChart::Draw(SkCanvas* canvas, SkRect rect, const SkFont& font,
                      const ThemePalette& palette) const {
    if (canvas == nullptr || rect.width() <= 24.0F || rect.height() <= 24.0F) {
        return;
    }

    const SkRRect frame = SkRRect::MakeRectXY(rect, 2.0F, 2.0F);
    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(ToSkColor(palette.bg_canvas));
    canvas->drawRRect(frame, bg);

    SkRect border_rect = rect;
    border_rect.inset(0.5F, 0.5F);
    SkPaint border;
    border.setAntiAlias(true);
    border.setStyle(SkPaint::kStroke_Style);
    border.setStrokeWidth(1.0F);
    border.setColor(ToSkColor(palette.border_subtle));
    canvas->drawRRect(SkRRect::MakeRectXY(border_rect, 2.0F, 2.0F), border);

    const float hdr_y = rect.top() + 8.0F;
    DrawTextBox(canvas, "Speed history", font, palette.text_secondary,
                SkRect::MakeXYWH(rect.left() + 12.0F, hdr_y, 100.0F, 16.0F));
    const auto peak = samples_.empty() ? 0ULL : std::ranges::max(samples_);
    if (peak != 0) {
        DrawTextBox(canvas, "Peak " + FormatSpeed(peak), font, palette.text_secondary,
                    SkRect::MakeLTRB(rect.left() + 120.0F, hdr_y, rect.right() - 12.0F, hdr_y + 16.0F),
                    TextAlign::Right);
    }

    const SkRect plot = SkRect::MakeLTRB(rect.left() + 12.0F, rect.top() + 32.0F,
                                         rect.right() - 12.0F, rect.bottom() - 12.0F);
    if (plot.height() <= 8.0F) {
        return;
    }

    SkPaint grid;
    grid.setColor(ToSkColor(palette.border_subtle, 140));
    grid.setStrokeWidth(1.0F);
    canvas->drawLine(plot.left(), plot.top(), plot.right(), plot.top(), grid);
    canvas->drawLine(plot.left(), plot.centerY(), plot.right(), plot.centerY(), grid);
    canvas->drawLine(plot.left(), plot.bottom(), plot.right(), plot.bottom(), grid);

    if (samples_.size() < 2U || peak == 0ULL) {
        DrawTextBox(canvas, "Waiting for transfer activity", font, palette.text_muted, plot,
                    TextAlign::Center, true);
        return;
    }

    const float dx = plot.width() / static_cast<float>(kMaxSamples - 1U);
    std::size_t index = kMaxSamples - samples_.size();
    SkPathBuilder line_pb;
    for (const auto sample : samples_) {
        const auto fraction = static_cast<float>(sample) / static_cast<float>(peak);
        const float x = plot.left() + (static_cast<float>(index) * dx);
        const float y = plot.bottom() - (fraction * plot.height());
        if (index == kMaxSamples - samples_.size()) {
            line_pb.moveTo(x, y);
        } else {
            line_pb.lineTo(x, y);
        }
        ++index;
    }
    canvas->save();
    canvas->clipRect(plot.makeOutset(0.0F, 1.5F));

    SkPaint line_paint;
    line_paint.setAntiAlias(true);
    line_paint.setStyle(SkPaint::kStroke_Style);
    line_paint.setStrokeWidth(1.75F);
    line_paint.setStrokeCap(SkPaint::kRound_Cap);
    line_paint.setStrokeJoin(SkPaint::kRound_Join);
    line_paint.setColor(ToSkColor(palette.status_downloading));
    canvas->drawPath(line_pb.detach(), line_paint);

    canvas->restore();
}

} // namespace rdm
