#pragma once

#include "engine/download_task.hpp"
#include "ui/layout/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>
#include <span>

namespace rdm {

void DrawSegmentMap(SkCanvas* canvas, SkRect rect, std::uint64_t total_size,
                    std::span<const SegmentProgress> segments, const ThemePalette& palette,
                    const SkFont* label_font = nullptr);

} // namespace rdm
