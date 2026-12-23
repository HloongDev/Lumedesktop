#include "platform/windows/stage_manager/wgc_live_capture.h"
#include "platform/windows/stage_manager/stage_card_renderer.h"

#include <d3d11.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <wrl/client.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <set>
#include <thread>
#include <utility>

namespace lume::platform::windows::stage_manager {
namespace {

using Microsoft::WRL::ComPtr;
using winrt::Windows::Foundation::AsyncStatus;
using winrt::Windows::Foundation::Metadata::ApiInformation;
using winrt::Windows::Graphics::SizeInt32;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
using winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
using winrt::Windows::Graphics::Capture::GraphicsCaptureAccess;
using winrt::Windows::Graphics::Capture::GraphicsCaptureAccessKind;
using winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
using winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapability;
using winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus;

constexpr ULONGLONG HoverIntervalMs = 33;          // ~30 fps for hovered card
constexpr ULONGLONG IdleIntervalMs = 80;           // ~12.5 fps for idle visible cards
constexpr ULONGLONG RetryFailureMs = 4000;
constexpr ULONGLONG IdleHiddenKeepMs = 45000;      // Reuse sessions for 45s to avoid Win11 26300 reopen leak
constexpr unsigned MaxLiveTextureWidth = 512;      // ~0.85 MB mipmapped vs ~22 MB at full 2.5K
constexpr unsigned MaxLiveTextureHeight = 340;
constexpr std::size_t MaxRetainedGpuTextures = 10;
constexpr std::size_t MaxConcurrentSessions = 4;

bool BorderlessApiSupported() noexcept {
    try {
        return GraphicsCaptureSession::IsSupported() &&
               ApiInformation::IsPropertyPresent(
                   L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired");
    } catch (...) {
        return false;
    }
}

enum class BorderlessPermission { Allowed, Promptable, Denied, Unsupported };

BorderlessPermission QueryBorderlessPermission() noexcept {
    if (!BorderlessApiSupported()) return BorderlessPermission::Unsupported;
    try {
        if (!ApiInformation::IsTypePresent(L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability")) {
            return BorderlessPermission::Allowed;
        }
        const auto access = AppCapability::Create(L"graphicsCaptureWithoutBorder").CheckAccess();
        switch (access) {
        case AppCapabilityAccessStatus::Allowed:
            return BorderlessPermission::Allowed;
        case AppCapabilityAccessStatus::UserPromptRequired:
            return BorderlessPermission::Promptable;
        default:
            return BorderlessPermission::Denied;
        }
    } catch (...) {
        return BorderlessPermission::Unsupported;
    }
}

IDirect3DDevice WrapD3D11Device(ID3D11Device* device) noexcept {
    if (!device) return nullptr;
    try {
        ComPtr<IDXGIDevice> dxgi;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || !dxgi) return nullptr;
        winrt::com_ptr<IInspectable> inspectable;
        if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put())) || !inspectable) {
            return nullptr;
        }
        return inspectable.as<IDirect3DDevice>();
    } catch (...) {
        return nullptr;
    }
}

}  // namespace

struct WgcLiveCapture::Impl {
    struct RetainedTexture {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11ShaderResourceView> srv;
        unsigned width = 0;
        unsigned height = 0;
        unsigned sourceWidth = 0;
        unsigned sourceHeight = 0;
    };

    struct ActiveSession {
        std::uint64_t handle = 0;
        GraphicsCaptureItem item{nullptr};
        Direct3D11CaptureFramePool pool{nullptr};
        GraphicsCaptureSession session{nullptr};
        winrt::event_token frameArrivedToken{};
        SizeInt32 poolSize{};
        std::atomic<bool> dirty{false};
        ULONGLONG lastConsumeMs = 0;

        void Close() noexcept {
            try {
                if (pool && frameArrivedToken.value) {
                    pool.FrameArrived(frameArrivedToken);
                    frameArrivedToken = {};
                }
            } catch (...) {}
            try {
                if (session) {
                    session.Close();
                    session = nullptr;
                }
            } catch (...) {}
            try {
                if (pool) {
                    pool.Close();
                    pool = nullptr;
                }
            } catch (...) {}
            item = nullptr;
            dirty.store(false, std::memory_order_release);
        }

        ~ActiveSession() { Close(); }
    };

    std::function<void()> onFrameAvailable;
    std::function<void()> onStatusChanged;

    bool enabled = false;
    std::atomic<bool> paused{false};
    ULONGLONG pausedSinceMs = 0;
    LiveCaptureStatus status = LiveCaptureStatus::Off;
    std::atomic<std::uint64_t> hoveredHandle{0};
    std::atomic<bool> notifyPending{false};
    std::atomic<bool> permissionPrompted{false};
    std::atomic<bool> permissionPromptRunning{false};
    std::atomic<bool> closing{false};
    std::thread permissionThread;

    ID3D11Device* cachedDevice = nullptr;
    std::uint64_t cachedDeviceGeneration = 0;
    IDirect3DDevice winDevice{nullptr};
    std::map<std::uint64_t, std::unique_ptr<ActiveSession>> sessions;
    std::map<std::uint64_t, RetainedTexture> retained;
    std::map<std::uint64_t, ULONGLONG> failedUntil;

    Impl(std::function<void()> onFrame, std::function<void()> onStatus)
        : onFrameAvailable(std::move(onFrame)),
          onStatusChanged(std::move(onStatus)) {}

    ~Impl() {
        closing.store(true, std::memory_order_release);
        Release();
        if (permissionThread.joinable()) permissionThread.join();
    }

    void SetStatus(LiveCaptureStatus next) {
        if (status == next) return;
        status = next;
        if (onStatusChanged && !closing.load(std::memory_order_acquire)) {
            onStatusChanged();
        }
    }

    void SignalFrameAvailable() noexcept {
        if (closing.load(std::memory_order_acquire) || paused.load(std::memory_order_acquire)) return;
        if (!notifyPending.exchange(true, std::memory_order_acq_rel) && onFrameAvailable) {
            onFrameAvailable();
        }
    }

    void CloseActiveSessions() noexcept {
        sessions.clear();
        notifyPending.store(false, std::memory_order_release);
    }

    void RequestBorderlessPermissionAsync() {
        if (permissionPrompted.exchange(true, std::memory_order_acq_rel)) return;
        if (permissionThread.joinable()) permissionThread.join();
        permissionPromptRunning.store(true, std::memory_order_release);
        permissionThread = std::thread([this] {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                if (ApiInformation::IsTypePresent(L"Windows.Graphics.Capture.GraphicsCaptureAccess")) {
                    const auto op = GraphicsCaptureAccess::RequestAccessAsync(
                        GraphicsCaptureAccessKind::Borderless);
                    while (op.Status() == AsyncStatus::Started &&
                           !closing.load(std::memory_order_acquire)) {
                        Sleep(40);
                    }
                }
            } catch (...) {}
            permissionPromptRunning.store(false, std::memory_order_release);
            SignalFrameAvailable();
        });
    }

    bool EnsureWinDevice(ID3D11Device* device, std::uint64_t deviceGeneration) noexcept {
        if (!device || FAILED(device->GetDeviceRemovedReason())) {
            CloseActiveSessions();
            retained.clear();
            cachedDevice = nullptr;
            cachedDeviceGeneration = 0;
            winDevice = nullptr;
            return false;
        }
        if (winDevice && cachedDevice == device && cachedDeviceGeneration == deviceGeneration) return true;
        CloseActiveSessions();
        retained.clear();
        failedUntil.clear();
        cachedDevice = device;
        cachedDeviceGeneration = deviceGeneration;
        winDevice = WrapD3D11Device(device);
        return static_cast<bool>(winDevice);
    }

    std::unique_ptr<ActiveSession> CreateSessionFor(std::uint64_t handle) {
        const HWND hwnd = reinterpret_cast<HWND>(handle);
        if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd) || !winDevice) {
            return nullptr;
        }
        try {
            auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
            GraphicsCaptureItem item{nullptr};
            const HRESULT hr = interop->CreateForWindow(
                hwnd, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item));
            if (FAILED(hr) || !item) return nullptr;

            const SizeInt32 sz = item.Size();
            if (sz.Width < 16 || sz.Height < 16) return nullptr;

            auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
                winDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, sz);
            auto session = pool.CreateCaptureSession(item);

            session.IsBorderRequired(false);
            if (session.IsBorderRequired()) {
                session.Close();
                pool.Close();
                return nullptr;
            }
            if (ApiInformation::IsPropertyPresent(
                    L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled")) {
                session.IsCursorCaptureEnabled(false);
            }

            auto entry = std::make_unique<ActiveSession>();
            entry->handle = handle;
            entry->item = std::move(item);
            entry->pool = std::move(pool);
            entry->session = std::move(session);
            entry->poolSize = sz;

            ActiveSession* rawEntry = entry.get();
            entry->frameArrivedToken = entry->pool.FrameArrived(
                [this, rawEntry](const Direct3D11CaptureFramePool&, const winrt::Windows::Foundation::IInspectable&) {
                    rawEntry->dirty.store(true, std::memory_order_release);
                    SignalFrameAvailable();
                });

            entry->session.StartCapture();
            return entry;
        } catch (...) {
            return nullptr;
        }
    }

    void SyncTargets(ID3D11Device* device, std::uint64_t deviceGeneration, const std::vector<std::uint64_t>& handles) {
        for (auto it = retained.begin(); it != retained.end();) {
            const HWND hwnd = reinterpret_cast<HWND>(it->first);
            if (!hwnd || !IsWindow(hwnd)) it = retained.erase(it);
            else ++it;
        }
        while (retained.size() > MaxRetainedGpuTextures) {
            retained.erase(retained.begin());
        }

        if (!enabled) {
            CloseActiveSessions();
            retained.clear();
            failedUntil.clear();
            SetStatus(LiveCaptureStatus::Off);
            return;
        }

        if (paused.load(std::memory_order_acquire)) {
            // Keep sessions warm during brief auto-hide so Win11 26300 does not leak ~5.6 MB
            // per reopen; PruneIdleSessions() closes them after IdleHiddenKeepMs.
            SetStatus(LiveCaptureStatus::PausedHidden);
            return;
        }

        const auto perm = QueryBorderlessPermission();
        if (perm == BorderlessPermission::Unsupported) {
            CloseActiveSessions();
            SetStatus(LiveCaptureStatus::Unsupported);
            return;
        }
        if (perm == BorderlessPermission::Promptable) {
            CloseActiveSessions();
            RequestBorderlessPermissionAsync();
            SetStatus(LiveCaptureStatus::PermissionRequired);
            return;
        }
        if (perm == BorderlessPermission::Denied) {
            CloseActiveSessions();
            SetStatus(LiveCaptureStatus::PermissionRequired);
            return;
        }

        if (!EnsureWinDevice(device, deviceGeneration)) {
            SetStatus(LiveCaptureStatus::Unsupported);
            return;
        }

        std::set<std::uint64_t> desired;
        for (const auto h : handles) {
            if (desired.size() >= MaxConcurrentSessions) break;
            const HWND hwnd = reinterpret_cast<HWND>(h);
            if (hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
                desired.insert(h);
            }
        }

        for (auto it = sessions.begin(); it != sessions.end();) {
            if (!desired.count(it->first)) it = sessions.erase(it);
            else ++it;
        }

        const ULONGLONG now = GetTickCount64();
        for (const auto h : desired) {
            if (sessions.count(h)) continue;
            const auto failIt = failedUntil.find(h);
            if (failIt != failedUntil.end() && now < failIt->second) continue;

            if (auto created = CreateSessionFor(h)) {
                failedUntil.erase(h);
                sessions.emplace(h, std::move(created));
            } else {
                failedUntil[h] = now + RetryFailureMs;
            }
        }

        SetStatus(LiveCaptureStatus::Active);
    }

    bool PruneIdleSessions() {
        if (!enabled || !paused.load(std::memory_order_acquire) || sessions.empty()) return false;
        const ULONGLONG now = GetTickCount64();
        if (pausedSinceMs != 0 && now >= pausedSinceMs && (now - pausedSinceMs) >= IdleHiddenKeepMs) {
            CloseActiveSessions();
            return true;
        }
        return false;
    }

    bool EnsureRetainedTarget(ID3D11Device* device, RetainedTexture& target, unsigned dstW, unsigned dstH) noexcept {
        if (target.texture && target.rtv && target.srv && target.width == dstW && target.height == dstH) {
            return true;
        }
        target.srv.Reset();
        target.rtv.Reset();
        target.texture.Reset();
        target.width = target.height = 0;

        D3D11_TEXTURE2D_DESC dstDesc{};
        dstDesc.Width = dstW;
        dstDesc.Height = dstH;
        dstDesc.MipLevels = 0;  // Compact mip chain on <=512x340 texture (~0.85 MB total)
        dstDesc.ArraySize = 1;
        dstDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        dstDesc.SampleDesc.Count = 1;
        dstDesc.Usage = D3D11_USAGE_DEFAULT;
        dstDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        dstDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(device->CreateTexture2D(&dstDesc, nullptr, &target.texture))) return false;

        D3D11_RENDER_TARGET_VIEW_DESC rtvDesc{};
        rtvDesc.Format = dstDesc.Format;
        rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rtvDesc.Texture2D.MipSlice = 0;
        if (FAILED(device->CreateRenderTargetView(target.texture.Get(), &rtvDesc, &target.rtv))) {
            target.texture.Reset();
            return false;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = dstDesc.Format;
        srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Texture2D.MostDetailedMip = 0;
        srvDesc.Texture2D.MipLevels = static_cast<UINT>(-1);
        if (FAILED(device->CreateShaderResourceView(target.texture.Get(), &srvDesc, &target.srv))) {
            target.rtv.Reset();
            target.texture.Reset();
            return false;
        }

        target.width = dstW;
        target.height = dstH;
        return true;
    }

    bool ConsumeFrames(StageCardRenderer& renderer, unsigned* outNextDelayMs) {
        notifyPending.store(false, std::memory_order_release);
        if (outNextDelayMs) *outNextDelayMs = 0;
        ID3D11Device* device = renderer.EnsureDevice();
        ID3D11DeviceContext* context = renderer.Context();
        const std::uint64_t deviceGeneration = renderer.DeviceGeneration();
        if (!enabled || paused.load(std::memory_order_acquire) || !device || !context || sessions.empty()) {
            return false;
        }
        if (cachedDevice != device || cachedDeviceGeneration != deviceGeneration ||
            FAILED(device->GetDeviceRemovedReason())) {
            CloseActiveSessions();
            retained.clear();
            failedUntil.clear();
            cachedDevice = nullptr;
            cachedDeviceGeneration = 0;
            winDevice = nullptr;
            return false;
        }

        const ULONGLONG now = GetTickCount64();
        const std::uint64_t hovered = hoveredHandle.load(std::memory_order_acquire);
        bool anyUpdated = false;
        unsigned minWaitMs = 0;

        for (auto it = sessions.begin(); it != sessions.end();) {
            ActiveSession& entry = *it->second;
            if (!entry.dirty.load(std::memory_order_acquire)) {
                ++it;
                continue;
            }

            const ULONGLONG minGap = (entry.handle == hovered) ? HoverIntervalMs : IdleIntervalMs;
            if (entry.lastConsumeMs != 0 && now >= entry.lastConsumeMs && (now - entry.lastConsumeMs) < minGap) {
                const unsigned wait = static_cast<unsigned>(minGap - (now - entry.lastConsumeMs));
                if (minWaitMs == 0 || wait < minWaitMs) minWaitMs = wait;
                ++it;
                continue;
            }

            entry.dirty.store(false, std::memory_order_release);
            bool sessionBroken = false;
            try {
                Direct3D11CaptureFrame frame = entry.pool.TryGetNextFrame();
                for (int drain = 0; frame && drain < 6; ++drain) {
                    Direct3D11CaptureFrame newer = entry.pool.TryGetNextFrame();
                    if (!newer) break;
                    frame.Close();
                    frame = std::move(newer);
                }
                if (frame) {
                    const SizeInt32 contentSize = frame.ContentSize();
                    const auto surface = frame.Surface();
                    if (surface && contentSize.Width >= 16 && contentSize.Height >= 16) {
                        auto dxgiAccess = surface.as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
                        ComPtr<ID3D11Texture2D> srcTex;
                        if (SUCCEEDED(dxgiAccess->GetInterface(IID_PPV_ARGS(&srcTex))) && srcTex) {
                            D3D11_TEXTURE2D_DESC srcDesc{};
                            srcTex->GetDesc(&srcDesc);

                            UINT cropX = 0, cropY = 0;
                            UINT cropW = std::min(static_cast<UINT>(contentSize.Width), srcDesc.Width);
                            UINT cropH = std::min(static_cast<UINT>(contentSize.Height), srcDesc.Height);
                            const HWND hwnd = reinterpret_cast<HWND>(entry.handle);
                            RECT winRect{}, frameRect{};
                            if (hwnd && GetWindowRect(hwnd, &winRect) &&
                                SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS,
                                                                &frameRect, sizeof(frameRect)))) {
                                const int dx = std::max(0, static_cast<int>(frameRect.left - winRect.left));
                                const int dy = std::max(0, static_cast<int>(frameRect.top - winRect.top));
                                const int fw = std::max(1, static_cast<int>(frameRect.right - frameRect.left));
                                const int fh = std::max(1, static_cast<int>(frameRect.bottom - frameRect.top));
                                if (static_cast<UINT>(dx) < cropW && static_cast<UINT>(dy) < cropH) {
                                    cropX = static_cast<UINT>(dx);
                                    cropY = static_cast<UINT>(dy);
                                    cropW = std::min(static_cast<UINT>(fw), cropW - cropX);
                                    cropH = std::min(static_cast<UINT>(fh), cropH - cropY);
                                }
                            }

                            if (cropW >= 16 && cropH >= 16) {
                                // Downsample directly on GPU to <=512x340 so VRAM stays tiny (~0.85 MB/card).
                                const float scale = std::min({
                                    1.0f,
                                    static_cast<float>(MaxLiveTextureWidth) / static_cast<float>(cropW),
                                    static_cast<float>(MaxLiveTextureHeight) / static_cast<float>(cropH),
                                });
                                const unsigned dstW = std::max(16u, static_cast<unsigned>(std::lround(static_cast<float>(cropW) * scale)));
                                const unsigned dstH = std::max(16u, static_cast<unsigned>(std::lround(static_cast<float>(cropH) * scale)));

                                auto& target = retained[entry.handle];
                                bool copied = false;
                                if (EnsureRetainedTarget(device, target, dstW, dstH)) {
                                    copied = renderer.DownsampleTexture(
                                        srcTex.Get(), cropX, cropY, cropW, cropH,
                                        dstW, dstH, target.rtv.Get());
                                }
                                // Fallback if driver surface lacked SHADER_RESOURCE bind flag.
                                if (!copied && EnsureRetainedTarget(device, target, cropW, cropH)) {
                                    D3D11_BOX srcBox{cropX, cropY, 0, cropX + cropW, cropY + cropH, 1};
                                    context->CopySubresourceRegion(
                                        target.texture.Get(), 0, 0, 0, 0, srcTex.Get(), 0, &srcBox);
                                    copied = true;
                                }
                                if (copied && target.srv) {
                                    context->GenerateMips(target.srv.Get());
                                    target.sourceWidth = cropW;
                                    target.sourceHeight = cropH;
                                    entry.lastConsumeMs = now;
                                    anyUpdated = true;
                                }
                            }
                        }
                    }

                    const bool resized = contentSize.Width != entry.poolSize.Width ||
                                         contentSize.Height != entry.poolSize.Height;
                    frame.Close();

                    if (resized && contentSize.Width >= 16 && contentSize.Height >= 16 && winDevice) {
                        entry.pool.Recreate(
                            winDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, contentSize);
                        entry.poolSize = contentSize;
                    }
                }
            } catch (...) {
                sessionBroken = true;
            }

            if (sessionBroken) {
                failedUntil[it->first] = now + RetryFailureMs;
                it = sessions.erase(it);
            } else {
                ++it;
            }
        }

        if (outNextDelayMs) *outNextDelayMs = minWaitMs;
        return anyUpdated;
    }

    void Release() noexcept {
        CloseActiveSessions();
        retained.clear();
        failedUntil.clear();
        winDevice = nullptr;
        cachedDevice = nullptr;
        cachedDeviceGeneration = 0;
    }
};

WgcLiveCapture::WgcLiveCapture(std::function<void()> onFrameAvailable,
                               std::function<void()> onStatusChanged)
    : impl_(std::make_unique<Impl>(std::move(onFrameAvailable), std::move(onStatusChanged))) {}

WgcLiveCapture::~WgcLiveCapture() = default;

void WgcLiveCapture::SetEnabled(bool enabled) {
    if (impl_->enabled == enabled) return;
    impl_->enabled = enabled;
    if (!enabled) {
        impl_->CloseActiveSessions();
        impl_->retained.clear();
        impl_->failedUntil.clear();
        impl_->SetStatus(LiveCaptureStatus::Off);
    }
}

void WgcLiveCapture::SetPaused(bool paused) {
    const bool prev = impl_->paused.exchange(paused, std::memory_order_acq_rel);
    if (prev == paused) return;
    if (paused) {
        impl_->pausedSinceMs = GetTickCount64();
        impl_->notifyPending.store(false, std::memory_order_release);
        if (impl_->enabled) impl_->SetStatus(LiveCaptureStatus::PausedHidden);
    } else {
        impl_->pausedSinceMs = 0;
        // Wake immediately if any warm session received a frame while hidden.
        for (const auto& kv : impl_->sessions) {
            if (kv.second && kv.second->dirty.load(std::memory_order_acquire)) {
                impl_->SignalFrameAvailable();
                break;
            }
        }
    }
}

void WgcLiveCapture::SetHoveredHandle(std::uint64_t handle) noexcept {
    impl_->hoveredHandle.store(handle, std::memory_order_release);
}

void WgcLiveCapture::SyncTargets(ID3D11Device* device, std::uint64_t deviceGeneration, const std::vector<std::uint64_t>& handles) {
    impl_->SyncTargets(device, deviceGeneration, handles);
}

bool WgcLiveCapture::ConsumeFrames(StageCardRenderer& renderer, unsigned* outNextDelayMs) {
    return impl_->ConsumeFrames(renderer, outNextDelayMs);
}

bool WgcLiveCapture::PruneIdleSessions() {
    return impl_->PruneIdleSessions();
}

LiveFrameView WgcLiveCapture::GetLiveFrame(std::uint64_t handle) const noexcept {
    const auto it = impl_->retained.find(handle);
    if (it == impl_->retained.end() || !it->second.srv) return {};
    return {it->second.srv.Get(),
            it->second.sourceWidth ? it->second.sourceWidth : it->second.width,
            it->second.sourceHeight ? it->second.sourceHeight : it->second.height};
}

LiveCaptureStatus WgcLiveCapture::Status() const noexcept {
    return impl_->status;
}

void WgcLiveCapture::Release() {
    impl_->Release();
}

}  // namespace lume::platform::windows::stage_manager
