#pragma once

#include "ui/layout/theme.hpp"
#include "ui/platform/gpu_context.hpp"
#include "ui/platform/win32_window.hpp"
#include "ui/platform/window_surface.hpp"

#include "include/core/SkCanvas.h"

#include <functional>
#include <string>

namespace rdm {

struct HostRenderCallbacks {
    std::function<void(SkCanvas* canvas, float width, float height)> on_render;
    std::function<void(float width, float height)> on_logical_resize;
    std::function<void()> on_tick_16ms;
};

class SkiaWindowHost {
public:
    explicit SkiaWindowHost(GpuContext& gpu) noexcept
        : surface_(gpu) {}
    ~SkiaWindowHost() noexcept;

    SkiaWindowHost(const SkiaWindowHost&) = delete;
    SkiaWindowHost& operator=(const SkiaWindowHost&) = delete;

    [[nodiscard]] bool Create(const std::wstring& title, int width, int height,
                              Win32Callbacks callbacks, HostRenderCallbacks render_cb,
                              Win32WindowOptions options = {});
    void Destroy() noexcept;

    void RenderNow();
    void RequestRedraw() noexcept;
    void SetAnimationActive(bool active) noexcept { window_.SetAnimationActive(active); }
    void SetClearColor(ColorRgba color) noexcept { clear_color_ = color; }

    [[nodiscard]] Win32Window& Window() noexcept { return window_; }
    [[nodiscard]] const Win32Window& Window() const noexcept { return window_; }
    [[nodiscard]] float LogicalWidth() const noexcept;
    [[nodiscard]] float LogicalHeight() const noexcept;
    [[nodiscard]] float DpiScale() const noexcept { return window_.DpiScale(); }

private:
    Win32Window window_;
    WindowSurface surface_;
    HostRenderCallbacks render_cb_;
    ColorRgba clear_color_{28, 30, 34, 255};
};

} // namespace rdm
