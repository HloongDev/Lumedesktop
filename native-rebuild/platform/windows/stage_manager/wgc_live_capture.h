#pragma once

#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace lume::platform::windows::stage_manager {

class StageCardRenderer;

enum class LiveCaptureStatus {
    Off,
    Active,
    PausedHidden,
    PermissionRequired,
    Unsupported,
};

constexpr const char* LiveCaptureStatusName(LiveCaptureStatus status) noexcept {
    switch (status) {
    case LiveCaptureStatus::Active: return "active";
    case LiveCaptureStatus::PausedHidden: return "paused-hidden";
    case LiveCaptureStatus::PermissionRequired: return "permission-required";
    case LiveCaptureStatus::Unsupported: return "unsupported";
    default: return "off";
    }
}

struct LiveFrameView {
    ID3D11ShaderResourceView* srv = nullptr;
    unsigned width = 0;
    unsigned height = 0;
};

// Budgeted, event-driven Windows 11 borderless Windows.Graphics.Capture (WGC) live
// window texture cache sharing StageCardRenderer's ID3D11Device (zero CPU readback).
//
// Memory & VRAM optimizations:
// - GPU-downsamples every captured 2.5K/4K frame directly into <=512x340 mipmapped textures
//   (~0.85 MB vs ~22 MB per window — 25x VRAM reduction).
// - Keeps sessions warm for 45s while hidden to avoid the Windows 11 26300 WGC reopen leak
//   (~5.6 MB/reopen), then closes idle sessions and trims DXGI working set.
// - Event-driven FrameArrived with adaptive throttling (~30fps hovered / ~12.5fps idle).
class WgcLiveCapture final {
public:
    explicit WgcLiveCapture(std::function<void()> onFrameAvailable,
                            std::function<void()> onStatusChanged = {});
    ~WgcLiveCapture();
    WgcLiveCapture(const WgcLiveCapture&) = delete;
    WgcLiveCapture& operator=(const WgcLiveCapture&) = delete;

    void SetEnabled(bool enabled);
    void SetPaused(bool paused);
    void SetHoveredHandle(std::uint64_t handle) noexcept;

    void SyncTargets(ID3D11Device* device, std::uint64_t deviceGeneration, const std::vector<std::uint64_t>& handles);

    // Drains pending WGC frames on the UI thread into downsampled, mipmapped GPU SRVs.
    bool ConsumeFrames(StageCardRenderer& renderer, unsigned* outNextDelayMs = nullptr);

    // Closes sessions that have been paused/hidden longer than the Win11 26300 reuse window.
    // Returns true if any sessions were closed so caller may trim the DXGI device.
    bool PruneIdleSessions();

    LiveFrameView GetLiveFrame(std::uint64_t handle) const noexcept;
    LiveCaptureStatus Status() const noexcept;

    void Release();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::stage_manager
