#include "ui/platform/window_surface.hpp"

#include "base/log.hpp"

#include "include/core/SkColorSpace.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/d3d/GrD3DBackendSurface.h"
#include "include/gpu/ganesh/d3d/GrD3DTypes.h"

#include <algorithm>

namespace rdm {

WindowSurface::~WindowSurface() noexcept { Shutdown(); }

bool WindowSurface::Initialize(HWND hwnd, int width, int height) {
    Shutdown();
    hwnd_ = hwnd;
    width_ = std::max(1, width);
    height_ = std::max(1, height);
    if (hwnd_ == nullptr || !gpu_.IsReady()) {
        return false;
    }

    gpu_.AddRecoveryObserver(
        this,
        [this]() { ReleaseSwapChainResources(); },
        [this]() { (void)CreateSwapChainAndSurfaces(); });

    if (!CreateSwapChainAndSurfaces()) {
        gpu_.RemoveRecoveryObserver(this);
        return false;
    }
    return true;
}

void WindowSurface::Shutdown() noexcept {
    gpu_.RemoveRecoveryObserver(this);
    ReleaseSwapChainResources();
    hwnd_ = nullptr;
}

bool WindowSurface::Resize(int width, int height) {
    const int target_w = std::max(1, width);
    const int target_h = std::max(1, height);
    if (target_w == width_ && target_h == height_ && swap_chain_) {
        return true;
    }
    width_ = target_w;
    height_ = target_h;
    if (!swap_chain_ || !gpu_.IsReady()) {
        return false;
    }

    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        surfaces_[i].reset();
    }
    if (gpu_.GrContext() != nullptr) {
        gpu_.GrContext()->flushAndSubmit(GrSyncCpu::kYes);
        gpu_.GrContext()->freeGpuResources();
    }
    if (fence_ && gpu_.Queue() != nullptr) {
        const std::uint64_t idle_val = next_fence_value_++;
        if (SUCCEEDED(gpu_.Queue()->Signal(fence_.Get(), idle_val))) {
            WaitForFrameFence(idle_val);
        }
    }
    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        backbuffers_[i].Reset();
        frame_fences_[i] = 0;
    }

    const HRESULT hr = swap_chain_->ResizeBuffers(kBufferCount, static_cast<UINT>(width_),
                                                  static_cast<UINT>(height_),
                                                  DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return gpu_.RecoverDevice();
    }
    if (FAILED(hr)) {
        GlobalLogger().Log(LogLevel::Error, "ui", "ResizeBuffers failed");
        return false;
    }
    return WrapBackBuffers();
}

SkCanvas* WindowSurface::BeginFrame() {
    if (!swap_chain_ || !gpu_.IsReady() || hwnd_ == nullptr) {
        return nullptr;
    }
    current_buffer_index_ = swap_chain_->GetCurrentBackBufferIndex();
    WaitForFrameFence(frame_fences_[current_buffer_index_]);
    auto& surface = surfaces_[current_buffer_index_];
    if (!surface) {
        return nullptr;
    }
    in_frame_ = true;
    return surface->getCanvas();
}

bool WindowSurface::EndFrame() {
    if (!in_frame_) {
        return false;
    }
    in_frame_ = false;
    if (!swap_chain_ || !gpu_.IsReady()) {
        return false;
    }

    auto& surface = surfaces_[current_buffer_index_];
    if (surface && gpu_.GrContext() != nullptr) {
        gpu_.GrContext()->flush(surface.get(), SkSurfaces::BackendSurfaceAccess::kPresent,
                                GrFlushInfo{});
        gpu_.GrContext()->submit(GrSyncCpu::kNo);
    }

    const HRESULT hr = swap_chain_->Present(1, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        (void)gpu_.RecoverDevice();
        return false;
    }

    if (fence_ && gpu_.Queue() != nullptr) {
        const std::uint64_t signal_val = next_fence_value_++;
        if (SUCCEEDED(gpu_.Queue()->Signal(fence_.Get(), signal_val))) {
            frame_fences_[current_buffer_index_] = signal_val;
        }
    }
    return SUCCEEDED(hr);
}

void WindowSurface::ReleaseSwapChainResources() noexcept {
    if (fence_ && gpu_.Queue() != nullptr) {
        const std::uint64_t idle_val = next_fence_value_++;
        if (SUCCEEDED(gpu_.Queue()->Signal(fence_.Get(), idle_val))) {
            WaitForFrameFence(idle_val);
        }
    }
    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        surfaces_[i].reset();
        backbuffers_[i].Reset();
        frame_fences_[i] = 0;
    }
    if (gpu_.GrContext() != nullptr) {
        gpu_.GrContext()->flushAndSubmit(GrSyncCpu::kYes);
    }
    swap_chain_.Reset();
    fence_.Reset();
    if (fence_event_ != nullptr) {
        CloseHandle(fence_event_);
        fence_event_ = nullptr;
    }
    in_frame_ = false;
}

void WindowSurface::WaitForFrameFence(std::uint64_t value) noexcept {
    if (value == 0ULL || !fence_ || fence_event_ == nullptr) {
        return;
    }
    if (fence_->GetCompletedValue() < value) {
        if (SUCCEEDED(fence_->SetEventOnCompletion(value, fence_event_))) {
            WaitForSingleObject(fence_event_, 2000);
        }
    }
}

bool WindowSurface::CreateSwapChainAndSurfaces() {
    if (hwnd_ == nullptr || !gpu_.IsReady()) {
        return false;
    }

    if (FAILED(gpu_.Device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence,
                                          fence_.PutVoid()))) {
        return false;
    }
    fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (fence_event_ == nullptr) {
        ReleaseSwapChainResources();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(width_);
    desc.Height = static_cast<UINT>(height_);
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kBufferCount;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = gpu_.Factory()->CreateSwapChainForHwnd(gpu_.Queue(), hwnd_, &desc, nullptr, nullptr,
                                                        sc1.Put());
    if (FAILED(hr)) {
        GlobalLogger().Log(LogLevel::Error, "ui", "CreateSwapChainForHwnd failed");
        ReleaseSwapChainResources();
        return false;
    }
    (void)gpu_.Factory()->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);

    if (FAILED(sc1->QueryInterface(IID_IDXGISwapChain3, swap_chain_.PutVoid()))) {
        ReleaseSwapChainResources();
        return false;
    }
    return WrapBackBuffers();
}

bool WindowSurface::WrapBackBuffers() {
    if (!swap_chain_ || gpu_.GrContext() == nullptr) {
        return false;
    }
    for (std::uint32_t i = 0; i < kBufferCount; ++i) {
        if (FAILED(swap_chain_->GetBuffer(i, IID_ID3D12Resource, backbuffers_[i].PutVoid()))) {
            ReleaseSwapChainResources();
            return false;
        }
        GrD3DTextureResourceInfo info{};
        info.fResource.retain(backbuffers_[i].Get());
        info.fResourceState = D3D12_RESOURCE_STATE_PRESENT;
        info.fFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
        info.fSampleCount = 1;
        info.fLevelCount = 1;
        info.fSampleQualityPattern = DXGI_STANDARD_MULTISAMPLE_QUALITY_PATTERN;

        const GrBackendRenderTarget rt =
            GrBackendRenderTargets::MakeD3D(width_, height_, info);
        const SkSurfaceProps surface_props(0, kRGB_H_SkPixelGeometry);
        surfaces_[i] = SkSurfaces::WrapBackendRenderTarget(
            gpu_.GrContext(), rt, kTopLeft_GrSurfaceOrigin, kRGBA_8888_SkColorType, nullptr,
            &surface_props);
        if (!surfaces_[i]) {
            GlobalLogger().Log(LogLevel::Error, "ui",
                               "SkSurfaces::WrapBackendRenderTarget failed");
            ReleaseSwapChainResources();
            return false;
        }
    }
    return true;
}

} // namespace rdm
