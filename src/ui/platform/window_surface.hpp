#pragma once

#include "ui/platform/com_ptr.hpp"
#include "ui/platform/gpu_context.hpp"

#include <cstdint>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <windows.h>

#include "include/core/SkCanvas.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkSurface.h"

namespace rdm {

class WindowSurface {
public:
    static constexpr std::uint32_t kBufferCount = 3U;

    explicit WindowSurface(GpuContext& gpu) noexcept : gpu_(gpu) {}
    ~WindowSurface() noexcept;

    WindowSurface(const WindowSurface&) = delete;
    WindowSurface& operator=(const WindowSurface&) = delete;

    [[nodiscard]] bool Initialize(HWND hwnd, int width, int height);
    void Shutdown() noexcept;
    [[nodiscard]] bool Resize(int width, int height);

    [[nodiscard]] SkCanvas* BeginFrame();
    [[nodiscard]] bool EndFrame();

    [[nodiscard]] int Width() const noexcept { return width_; }
    [[nodiscard]] int Height() const noexcept { return height_; }
    [[nodiscard]] bool IsReady() const noexcept { return swap_chain_ && fence_; }

private:
    void ReleaseSwapChainResources() noexcept;
    void WaitForFrameFence(std::uint64_t value) noexcept;
    [[nodiscard]] bool CreateSwapChainAndSurfaces();
    [[nodiscard]] bool WrapBackBuffers();

    GpuContext& gpu_;
    HWND hwnd_{nullptr};
    int width_{1};
    int height_{1};
    UINT current_buffer_index_{0};
    bool in_frame_{false};

    ComPtr<IDXGISwapChain3> swap_chain_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_{nullptr};
    std::uint64_t next_fence_value_{1};
    std::uint64_t frame_fences_[kBufferCount]{};
    ComPtr<ID3D12Resource> backbuffers_[kBufferCount];
    sk_sp<SkSurface> surfaces_[kBufferCount];
};

} // namespace rdm
