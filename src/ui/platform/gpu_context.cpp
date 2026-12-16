#include "ui/platform/gpu_context.hpp"

#include "base/log.hpp"

#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/d3d/GrD3DBackendContext.h"
#include "include/gpu/ganesh/d3d/GrD3DDirectContext.h"
#include "include/ports/SkTypeface_win.h"

#include <algorithm>
#include <d3d12sdklayers.h>

namespace rdm {

GpuContext::~GpuContext() noexcept { Shutdown(); }

bool GpuContext::Initialize() {
    if (IsReady()) {
        return true;
    }
    if (!font_mgr_) {
        font_mgr_ = SkFontMgr_New_DirectWrite();
        if (!font_mgr_) {
            GlobalLogger().Log(LogLevel::Error, "ui",
                               "Failed to create Skia DirectWrite font manager");
            return false;
        }
    }
    return CreateDeviceAndSkia();
}

void GpuContext::Shutdown() noexcept {
    WaitForGpuIdle();
    for (auto& obs : observers_) {
        if (obs.before_reset) {
            obs.before_reset();
        }
    }
    ReleaseDeviceObjects();
    font_mgr_.reset();
}

bool GpuContext::RecoverDevice() {
    GlobalLogger().Log(LogLevel::Warn, "ui", "Recovering D3D12 GPU context after device removal");
    for (auto& obs : observers_) {
        if (obs.before_reset) {
            obs.before_reset();
        }
    }
    ReleaseDeviceObjects();
    if (!CreateDeviceAndSkia()) {
        return false;
    }
    for (auto& obs : observers_) {
        if (obs.after_recover) {
            obs.after_recover();
        }
    }
    return true;
}

void GpuContext::AddRecoveryObserver(void* token, std::function<void()> before_reset,
                                     std::function<void()> after_recover) {
    RemoveRecoveryObserver(token);
    observers_.push_back(Observer{token, std::move(before_reset), std::move(after_recover)});
}

void GpuContext::RemoveRecoveryObserver(void* token) noexcept {
    std::erase_if(observers_, [token](const Observer& obs) { return obs.token == token; });
}

void GpuContext::WaitForGpuIdle() noexcept {
    if (!device_ || !queue_) {
        return;
    }
    ComPtr<ID3D12Fence> fence;
    if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, fence.PutVoid()))) {
        return;
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr) {
        return;
    }
    if (SUCCEEDED(queue_->Signal(fence.Get(), 1))) {
        if (fence->GetCompletedValue() < 1) {
            if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
                WaitForSingleObject(event, 2000);
            }
        }
    }
    CloseHandle(event);
}

void GpuContext::ReleaseDeviceObjects() noexcept {
    if (gr_context_) {
        gr_context_->abandonContext();
        gr_context_.reset();
    }
    queue_.Reset();
    device_.Reset();
    adapter_.Reset();
    factory_.Reset();
}

bool GpuContext::CreateDeviceAndSkia() {
    UINT factory_flags = 0;
#if !defined(NDEBUG)
    ComPtr<ID3D12Debug> debug_ctrl;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_ID3D12Debug, debug_ctrl.PutVoid()))) {
        debug_ctrl->EnableDebugLayer();
        factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
    }
#endif

    if (FAILED(CreateDXGIFactory2(factory_flags, IID_IDXGIFactory4, factory_.PutVoid()))) {
        if (FAILED(CreateDXGIFactory2(0, IID_IDXGIFactory4, factory_.PutVoid()))) {
            GlobalLogger().Log(LogLevel::Error, "ui", "CreateDXGIFactory2 failed");
            return false;
        }
    }

    for (UINT idx = 0; factory_->EnumAdapters1(idx, adapter_.Put()) != DXGI_ERROR_NOT_FOUND;
         ++idx) {
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter_->GetDesc1(&desc))) {
            adapter_.Reset();
            continue;
        }
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0U) {
            adapter_.Reset();
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter_.Get(), D3D_FEATURE_LEVEL_11_0, IID_ID3D12Device,
                                        device_.PutVoid()))) {
            break;
        }
        adapter_.Reset();
    }

    if (!device_) {
        ComPtr<IDXGIAdapter1> warp;
        if (SUCCEEDED(factory_->EnumWarpAdapter(IID_IDXGIAdapter1, warp.PutVoid()))) {
            if (SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_ID3D12Device,
                                            device_.PutVoid()))) {
                adapter_ = std::move(warp);
            }
        }
    }

    if (!device_) {
        GlobalLogger().Log(LogLevel::Error, "ui", "Unable to create D3D12 device");
        ReleaseDeviceObjects();
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qdesc{};
    qdesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qdesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qdesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    if (FAILED(device_->CreateCommandQueue(&qdesc, IID_ID3D12CommandQueue, queue_.PutVoid()))) {
        GlobalLogger().Log(LogLevel::Error, "ui", "CreateCommandQueue failed");
        ReleaseDeviceObjects();
        return false;
    }

    GrD3DBackendContext backend{};
    backend.fAdapter.retain(adapter_.Get());
    backend.fDevice.retain(device_.Get());
    backend.fQueue.retain(queue_.Get());
    gr_context_ = GrDirectContexts::MakeD3D(backend);
    if (!gr_context_) {
        GlobalLogger().Log(LogLevel::Error, "ui", "GrDirectContexts::MakeD3D failed");
        ReleaseDeviceObjects();
        return false;
    }
    return true;
}

} // namespace rdm
