#pragma once

#include "include/core/SkFont.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkTypeface.h"

namespace rdm {

struct UiFonts {
    SkFont ui;
    SkFont ui_bold;
    SkFont caption;
    SkFont title;
    SkFont mono;

    void Initialize(const sk_sp<SkFontMgr>& font_mgr) {
        auto make_tf = [&](const char* family, SkFontStyle style) -> sk_sp<SkTypeface> {
            if (!font_mgr) {
                return nullptr;
            }
            sk_sp<SkTypeface> tf = font_mgr->matchFamilyStyle(family, style);
            if (!tf) {
                tf = font_mgr->legacyMakeTypeface(family, style);
            }
            return tf;
        };

        sk_sp<SkTypeface> regular = make_tf("Segoe UI", SkFontStyle::Normal());
        sk_sp<SkTypeface> bold = make_tf("Segoe UI", SkFontStyle::Bold());
        sk_sp<SkTypeface> mono_tf = make_tf("Consolas", SkFontStyle::Normal());

        auto configure = [](SkFont& f, const sk_sp<SkTypeface>& tf, float size) {
            if (tf) {
                f.setTypeface(tf);
            }
            f.setSize(size);
            f.setSubpixel(true);
            f.setEdging(SkFont::Edging::kSubpixelAntiAlias);
            f.setHinting(SkFontHinting::kNormal);
        };

        configure(ui, regular, 12.0F);
        configure(ui_bold, bold ? bold : regular, 12.0F);
        configure(caption, regular, 11.0F);
        configure(title, bold ? bold : regular, 15.0F);
        configure(mono, mono_tf ? mono_tf : regular, 12.0F);
    }
};

} // namespace rdm
