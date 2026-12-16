#pragma once

#include "ui/platform/com_ptr.hpp"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <functional>
#include <vector>

#include "include/core/SkFontMgr.h"
#include "include/core/SkRefCnt.h"
#include "include/gpu/ganesh/GrDirectContext.h"

namespace rdm {

class GpuContext {
public:
    GpuContext() = default;
    ~GpuContext() noexcept;

    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;

    [[nodiscard]] bool Initialize();
    void Shutdown() noexcept;
    [[nodiscard]] bool RecoverDevice();

    void AddRecoveryObserver(void* token, std::function<void()> before_reset,
                             std::function<void()> after_recover);
    void RemoveRecoveryObserver(void* token) noexcept;

    [[nodiscard]] bool IsReady() const noexcept {
        return device_ && queue_ && gr_context_ && font_mgr_;
    }
    [[nodiscard]] IDXGIFactory4* Factory() const noexcept { return factory_.Get(); }
    [[nodiscard]] ID3D12Device* Device() const noexcept { return device_.Get(); }
    [[nodiscard]] ID3D12CommandQueue* Queue() const noexcept { return queue_.Get(); }
    [[nodiscard]] GrDirectContext* GrContext() const noexcept { return gr_context_.get(); }
    [[nodiscard]] const sk_sp<SkFontMgr>& FontMgr() const noexcept { return font_mgr_; }

    void WaitForGpuIdle() noexcept;

private:
    struct Observer {
        void* token{nullptr};
        std::function<void()> before_reset;
        std::function<void()> after_recover;
    };

    void ReleaseDeviceObjects() noexcept;
    [[nodiscard]] bool CreateDeviceAndSkia();

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    sk_sp<GrDirectContext> gr_context_;
    sk_sp<SkFontMgr> font_mgr_;
    std::vector<Observer> observers_;
};

} // namespace rdm
