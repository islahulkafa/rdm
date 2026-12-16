#include "ui/windows/skia_window_host.hpp"

#include "ui/widgets/widgets.hpp"

#include <algorithm>

namespace rdm {

SkiaWindowHost::~SkiaWindowHost() noexcept { Destroy(); }

bool SkiaWindowHost::Create(const std::wstring& title, int width, int height,
                            Win32Callbacks callbacks, HostRenderCallbacks render_cb,
                            Win32WindowOptions options) {
    Destroy();
    render_cb_ = std::move(render_cb);

    auto user_resize = std::move(callbacks.on_resize);
    auto user_dpi = std::move(callbacks.on_dpi_changed);
    auto user_anim = std::move(callbacks.on_animation_tick);

    auto scale_x = [this](float px) noexcept {
        return px / std::max(0.5F, window_.DpiScale());
    };

    auto user_move = std::move(callbacks.on_mouse_move);
    auto user_btn = std::move(callbacks.on_mouse_button);
    auto user_dbl = std::move(callbacks.on_mouse_double_click);
    auto user_wheel = std::move(callbacks.on_mouse_wheel);

    callbacks.on_paint = [this]() { RenderNow(); };
    callbacks.on_resize = [this, user_resize = std::move(user_resize)](int w, int h, bool min) {
        if (!min && w > 0 && h > 0) {
            (void)surface_.Resize(w, h);
        }
        if (render_cb_.on_logical_resize) {
            render_cb_.on_logical_resize(LogicalWidth(), LogicalHeight());
        }
        if (user_resize) {
            user_resize(w, h, min);
        }
        if (!min) {
            RenderNow();
        }
    };
    callbacks.on_dpi_changed = [this, user_dpi = std::move(user_dpi)](float scale) {
        if (render_cb_.on_logical_resize) {
            render_cb_.on_logical_resize(LogicalWidth(), LogicalHeight());
        }
        if (user_dpi) {
            user_dpi(scale);
        }
        RequestRedraw();
    };
    if (user_move) {
        callbacks.on_mouse_move = [scale_x, cb = std::move(user_move)](float x, float y) {
            cb(scale_x(x), scale_x(y));
        };
    }
    if (user_btn) {
        callbacks.on_mouse_button = [scale_x, cb = std::move(user_btn)](MouseButton b, bool down,
                                                                        float x, float y, bool ctrl,
                                                                        bool shift) {
            cb(b, down, scale_x(x), scale_x(y), ctrl, shift);
        };
    }
    if (user_dbl) {
        callbacks.on_mouse_double_click = [scale_x, cb = std::move(user_dbl)](MouseButton b,
                                                                              float x, float y) {
            cb(b, scale_x(x), scale_x(y));
        };
    }
    if (user_wheel) {
        callbacks.on_mouse_wheel = [scale_x, cb = std::move(user_wheel)](float d, float x, float y,
                                                                         bool ctrl) {
            cb(d, scale_x(x), scale_x(y), ctrl);
        };
    }
    callbacks.on_animation_tick = [this, user_anim = std::move(user_anim)]() {
        if (render_cb_.on_tick_16ms) {
            render_cb_.on_tick_16ms();
        }
        if (user_anim) {
            user_anim();
        }
        RenderNow();
    };

    if (!window_.Create(title, width, height, std::move(callbacks), options)) {
        return false;
    }
    if (!surface_.Initialize(window_.Hwnd(), window_.ClientWidth(), window_.ClientHeight())) {
        window_.Destroy();
        return false;
    }
    if (render_cb_.on_logical_resize) {
        render_cb_.on_logical_resize(LogicalWidth(), LogicalHeight());
    }
    RenderNow();
    return true;
}

void SkiaWindowHost::Destroy() noexcept {
    surface_.Shutdown();
    window_.Destroy();
}

void SkiaWindowHost::RenderNow() {
    if (window_.Hwnd() == nullptr || window_.IsMinimized()) {
        return;
    }
    SkCanvas* canvas = surface_.BeginFrame();
    if (canvas == nullptr) {
        return;
    }
    canvas->clear(ToSkColor(clear_color_));
    canvas->save();
    const float scale = std::max(0.5F, window_.DpiScale());
    canvas->scale(scale, scale);
    if (render_cb_.on_render) {
        render_cb_.on_render(canvas, LogicalWidth(), LogicalHeight());
    }
    canvas->restore();
    (void)surface_.EndFrame();
}

void SkiaWindowHost::RequestRedraw() noexcept { window_.RequestRedraw(); }

float SkiaWindowHost::LogicalWidth() const noexcept {
    return static_cast<float>(window_.ClientWidth()) / std::max(0.5F, window_.DpiScale());
}

float SkiaWindowHost::LogicalHeight() const noexcept {
    return static_cast<float>(window_.ClientHeight()) / std::max(0.5F, window_.DpiScale());
}

} // namespace rdm
