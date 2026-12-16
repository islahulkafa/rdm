#pragma once

#include "ui/layout/theme.hpp"

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkRect.h"

#include <cstdint>
#include <deque>

namespace rdm {

class SpeedChart {
public:
    static constexpr std::size_t kMaxSamples = 90;

    void Clear();
    void PushSample(std::uint64_t download_bps);
    void Draw(SkCanvas* canvas, SkRect rect, const SkFont& font, const ThemePalette& palette) const;

private:
    std::deque<std::uint64_t> samples_;
};

} // namespace rdm
