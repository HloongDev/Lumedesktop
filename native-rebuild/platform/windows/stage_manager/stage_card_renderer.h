#pragma once

#include "platform/windows/stage_manager/window_snapshot_cache.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace lume::platform::windows::stage_manager {

struct PerspectiveCardDraw {
    std::uint64_t textureKey = 0;
    std::shared_ptr<const WindowSnapshot> snapshot;
    ID3D11ShaderResourceView* liveSrv = nullptr;  // Optional zero-copy GPU WGC live texture
    float centerX = 0.0f;       // pixels in render target
    float centerY = 0.0f;       // pixels in render target
    float width = 160.0f;       // base unrotated card width in pixels
    float height = 100.0f;      // base unrotated card height in pixels
    float cornerRadius = 14.0f; // pixels
    float tiltYDeg = 24.0f;     // positive tilts right edge away (left-side macOS Stage Manager look)
    float tiltXDeg = 0.0f;      // subtle vertical gaze tilt
    float zOffset = 0.0f;       // extra depth away from camera (for stacked background windows)
    float scale = 1.0f;         // spring magnification scale
    float opacity = 1.0f;       // 0..1
    float hover = 0.0f;         // 0..1 for highlight & lifted shadow
    float dim = 1.0f;           // brightness multiplier (1.0 front card, <1.0 stacked back cards)
};

struct ProjectedQuad {
    // 0: top-left, 1: top-right, 2: bottom-right, 3: bottom-left (in render target pixels)
    std::array<float, 4> x{};
    std::array<float, 4> y{};
};

// Projects a card's 4 corners using the exact same camera math as StageCardRenderer,
// used for accurate tilted-quad hit testing and anchoring floating app icons.
ProjectedQuad ProjectCardQuad(const PerspectiveCardDraw& card, float viewportWidth, float viewportHeight, float dpiScale);
bool PointInProjectedQuad(float px, float py, const ProjectedQuad& quad) noexcept;

// Hardware-accelerated D3D11 3D perspective card renderer with anisotropic mipmapped
// texture sampling, analytical SDF rounded corners, Apple-style rim highlights, and
// soft multi-layer drop shadows into a premultiplied BGRA WidgetBitmap.
class StageCardRenderer final {
public:
    StageCardRenderer();
    ~StageCardRenderer();
    StageCardRenderer(const StageCardRenderer&) = delete;
    StageCardRenderer& operator=(const StageCardRenderer&) = delete;

    bool Render(unsigned pixelWidth,
                unsigned pixelHeight,
                float dpiScale,
                const std::vector<PerspectiveCardDraw>& cards,
                WidgetBitmap& output);

    ID3D11Device* EnsureDevice();
    ID3D11DeviceContext* Context() noexcept;
    bool IsDeviceLost() const noexcept;
    std::uint64_t DeviceGeneration() const noexcept;
    // GPU-downsamples a sub-rectangle of `srcTex` into `dstRtv` (max ~512x340) so WGC live
    // textures never retain multi-megabyte full-resolution 2.5K/4K buffers in VRAM.
    bool DownsampleTexture(ID3D11Texture2D* srcTex,
                           unsigned srcX, unsigned srcY, unsigned srcW, unsigned srcH,
                           unsigned dstW, unsigned dstH,
                           ID3D11RenderTargetView* dstRtv);
    // Releases off-screen render target, staging readback buffer, and unused snapshot textures
    // while hidden, and trims DXGI driver working set.
    void ReleaseTransientSurfaces();
    void TrimDevice() noexcept;
    void Release();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::stage_manager
