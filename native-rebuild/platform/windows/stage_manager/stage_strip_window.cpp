#include "platform/windows/stage_manager/stage_strip_window.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/display_monitors.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/stage_manager/stage_card_renderer.h"
#include "platform/windows/stage_manager/wgc_live_capture.h"
#include "platform/windows/stage_manager/window_snapshot_cache.h"
#include "platform/windows/stage_manager/window_tracker.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/window_layer_policy.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lume::platform::windows::stage_manager {
namespace {

constexpr wchar_t HitClassName[] = L"LumeStageManagerHit";
constexpr wchar_t VisualClassName[] = L"LumeStageManagerVisual";

constexpr UINT_PTR RefreshDebounceTimer = 101;
constexpr UINT RefreshDebounceMs = 60;
constexpr UINT_PTR FallbackSyncTimer = 102;
constexpr UINT FallbackSyncMs = 1500;
constexpr UINT_PTR OverlapCheckTimer = 103;
constexpr UINT OverlapCheckMs = 280;
constexpr UINT_PTR EdgeHideGraceTimer = 104;
constexpr UINT EdgeHideGraceMs = 260;
constexpr UINT_PTR NoticeClearTimer = 105;
constexpr UINT NoticeDurationMs = 3000;
constexpr UINT_PTR LiveThrottleTimer = 106;
constexpr UINT_PTR IdleTrimTimer = 107;
constexpr UINT IdleTrimMs = 15000;

constexpr UINT SnapshotUpdatedMessage = WM_APP + 0x7e5;
constexpr UINT AnimationFrameMessage = WM_APP + 0x7e6;
constexpr UINT LiveFrameMessage = WM_APP + 0x7e7;
constexpr UINT LiveStatusChangedMessage = WM_APP + 0x7e8;

// Apple macOS Stage Manager visual proportions (DIPs)
constexpr float OuterEdgeMarginDip = 14.0f;
constexpr float InnerExpandPadDip = 122.0f;
constexpr float VerticalCanvasPadDip = 58.0f;
constexpr float CardCornerRadiusDip = 13.0f;
constexpr float CardGapDip = 20.0f;
constexpr float VerticalWorkSafeDip = 16.0f;
constexpr float EdgeTriggerWidthDip = 5.0f;

constexpr float RestTiltYDeg = 27.0f;
constexpr float HoverTiltYDeg = 4.0f;
constexpr float HoverScale = 1.18f;
constexpr float PressScale = 1.10f;
constexpr float HoverSlideXDip = 18.0f;
constexpr float NeighborSpreadDip = 16.0f;
constexpr float MaxVerticalGazeDeg = 3.5f;

constexpr float AppIconSizeDip = 30.0f;
constexpr float EmptyPillWidthDip = 114.0f;
constexpr float EmptyPillHeightDip = 36.0f;
constexpr std::size_t MaxStackDepth = 3;

enum MenuCommand : UINT {
    CmdActivate = 1001,
    CmdCloseWindow = 1002,
    CmdCloseGroup = 1003,
    CmdExclude = 1004,
    CmdSideLeft = 1005,
    CmdSideRight = 1006,
    CmdOpenSettings = 1007,
    CmdDisable = 1008,
};

bool ReducedMotionEnabled() noexcept {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return animate == FALSE;
}

bool IsDesktopShellWindow(HWND hwnd) noexcept {
    if (!hwnd) return true;
    wchar_t cls[64]{};
    GetClassNameW(hwnd, cls, 64);
    return wcscmp(cls, L"Progman") == 0 ||
           wcscmp(cls, L"WorkerW") == 0 ||
           wcscmp(cls, L"Shell_TrayWnd") == 0 ||
           wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

std::wstring TruncateText(WidgetCanvas& canvas, std::wstring text, float maxWidth, float fontSize, WidgetTextWeight weight) {
    if (text.empty() || maxWidth <= 10.0f) return {};
    if (canvas.MeasureText(text, fontSize, weight) <= maxWidth) return text;
    const std::wstring ellipsis = L"\u2026";
    while (text.size() > 1) {
        text.pop_back();
        if (canvas.MeasureText(text + ellipsis, fontSize, weight) <= maxWidth) {
            return text + ellipsis;
        }
    }
    return ellipsis;
}

// Premultiplied BGRA SrcOver composite: writes `src` over `dst` in-place.
void CompositeOver(WidgetBitmap& dst, const WidgetBitmap& src) noexcept {
    if (dst.width != src.width || dst.height != src.height) return;
    const std::size_t count = std::min(dst.pixels.size(), src.pixels.size());
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t s = src.pixels[i];
        const std::uint32_t sa = s >> 24;
        if (sa == 0) continue;
        if (sa == 255) {
            dst.pixels[i] = s;
            continue;
        }
        const std::uint32_t d = dst.pixels[i];
        if (d == 0) {
            dst.pixels[i] = s;
            continue;
        }
        const std::uint32_t inv = 255u - sa;
        const std::uint32_t ob = std::min(255u, (s & 0xffu) + (((d & 0xffu) * inv + 127u) / 255u));
        const std::uint32_t og = std::min(255u, ((s >> 8) & 0xffu) + ((((d >> 8) & 0xffu) * inv + 127u) / 255u));
        const std::uint32_t or_ = std::min(255u, ((s >> 16) & 0xffu) + ((((d >> 16) & 0xffu) * inv + 127u) / 255u));
        const std::uint32_t oa = std::min(255u, sa + (((d >> 24) * inv + 127u) / 255u));
        dst.pixels[i] = (oa << 24) | (or_ << 16) | (og << 8) | ob;
    }
}

float EstimateWindowAspect(std::uint64_t handle, const LiveFrameView& live, const WindowSnapshot* snap) noexcept {
    if (live.srv && live.width > 0 && live.height > 0) {
        return std::clamp(static_cast<float>(live.width) / static_cast<float>(live.height), 1.20f, 1.85f);
    }
    if (snap && snap->width > 0 && snap->height > 0) {
        return std::clamp(static_cast<float>(snap->width) / static_cast<float>(snap->height), 1.20f, 1.85f);
    }
    const HWND hwnd = reinterpret_cast<HWND>(handle);
    if (hwnd && IsWindow(hwnd) && !IsIconic(hwnd)) {
        RECT r{};
        if (GetWindowRect(hwnd, &r)) {
            const int w = r.right - r.left;
            const int h = r.bottom - r.top;
            if (w > 40 && h > 40) {
                return std::clamp(static_cast<float>(w) / static_cast<float>(h), 1.20f, 1.85f);
            }
        }
    }
    return 1.56f;
}

bool PointInRectPad(float px, float py, const WidgetRect& r, float pad) noexcept {
    return px >= r.x - pad && px <= r.x + r.width + pad &&
           py >= r.y - pad && py <= r.y + r.height + pad;
}

}  // namespace

struct StageStripWindow::Impl {
    struct CardMotion {
        DockSpring hover;
        DockSpring scale;
        DockSpring tiltY;
        DockSpring slideX;
        DockSpring centerY;
        DockSpring opacity;
        DockSpring fan;
        bool initialized = false;
    };

    struct CardSlot {
        std::string groupId;
        std::string executable;
        std::string label;
        std::uint64_t repHandle = 0;
        std::vector<std::uint64_t> stackHandles;
        std::size_t totalWindows = 1;
        float baseWidthDip = 156.0f;
        float baseHeightDip = 100.0f;
        float targetCenterYDip = 0.0f;
        WidgetRect restBoundsPx{};
        ProjectedQuad frontQuadPx{};
        WidgetRect iconBoundsPx{};
        bool hasQuad = false;
    };

    HINSTANCE instance;
    StageStripCallbacks callbacks;

    // Dual-layer transparent architecture:
    // - visualWindow has WS_EX_TRANSPARENT permanently (renders 3D cards + wide shadows, blocks ZERO clicks).
    // - hitWindow has alpha=1 strictly inside card quads/icons and alpha=0 everywhere else (100% desktop click-through).
    HWND hitWindow = nullptr;
    HWND visualWindow = nullptr;
    std::atomic<HWND> notifyWindow{nullptr};

    unsigned dpi = 96;
    bool running = false;
    bool visible = false;
    bool menuOpen = false;
    bool trackingMouse = false;
    int monitorCount = 1;
    int hoverIndex = -1;
    int pressedIndex = -1;
    std::size_t scrollOffset = 0;

    // Authentic macOS overlap auto-hide & edge reveal
    bool edgeHidden = false;
    bool edgeRevealed = false;
    DockSpring revealSpring{1.0f, 0.0f};
    std::uint32_t animFrameCounter = 0;

    // Transient macOS toast notice (e.g. UIPI elevation explanation)
    std::wstring noticeText;
    bool noticeActive = false;
    DockSpring noticeSpring{0.0f, 0.0f};

    lume::stage_manager::Preferences prefs;
    std::vector<lume::stage_manager::StageGroup> sidebarGroups;
    std::vector<std::uint64_t> activeHandles;
    std::map<std::string, std::uint32_t> attentionGroups;
    std::vector<CardSlot> slots;
    std::map<std::string, CardMotion> motions;
    DockSpring emptyHoverSpring;

    std::unique_ptr<WindowSnapshotCache> snapshotCache;
    std::unique_ptr<WgcLiveCapture> liveCapture;
    StageCardRenderer cardRenderer;
    FrameClock frameClock;
    double lastFrameSec = 0.0;
    bool animating = false;

    std::unique_ptr<WidgetCanvas> canvas;
    WidgetBitmap gpuBitmap;
    WidgetBitmap overlayBitmap;
    LayeredSurface visualSurface;
    bool visualHiddenForTrim = false;

    DisplayMonitor activeMonitor{};
    POINT originPx{};
    unsigned canvasPixelW = 0;
    unsigned canvasPixelH = 0;
    float stripWidthDip = static_cast<float>(lume::stage_manager::DefaultStripWidth);
    float canvasWidthDip = 0.0f;
    float canvasHeightDip = 0.0f;
    float restCenterXDip = 0.0f;
    WidgetRect emptyPillDip{};

    Impl(HINSTANCE inst, StageStripCallbacks cb)
        : instance(inst), callbacks(std::move(cb)) {}

    ~Impl() { Stop(); }

    float Scale() const noexcept { return static_cast<float>(dpi) / 96.0f; }
    int DipToPx(float dip) const noexcept { return static_cast<int>(std::lround(dip * Scale())); }
    float SideSign() const noexcept {
        return prefs.side == lume::stage_manager::Side::Right ? -1.0f : 1.0f;
    }
    bool EffectivelyShown() const noexcept {
        return !edgeHidden || edgeRevealed || menuOpen;
    }

    static LRESULT CALLBACK VisualProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (message == WM_NCHITTEST) return HTTRANSPARENT;
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    bool EnsureCreated() {
        if (hitWindow && visualWindow) return true;

        WNDCLASSEXW visualWc{};
        visualWc.cbSize = sizeof(visualWc);
        visualWc.hInstance = instance;
        visualWc.lpfnWndProc = VisualProcedure;
        visualWc.lpszClassName = VisualClassName;
        if (!RegisterClassExW(&visualWc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        WNDCLASSEXW hitWc{};
        hitWc.cbSize = sizeof(hitWc);
        hitWc.hInstance = instance;
        hitWc.lpfnWndProc = Procedure;
        hitWc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        hitWc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        hitWc.lpszClassName = HitClassName;
        if (!RegisterClassExW(&hitWc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            return false;
        }

        visualWindow = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            VisualClassName,
            L"Lume Stage Manager Visual",
            WS_POPUP,
            0, 0, 1, 1,
            nullptr, nullptr, instance, nullptr);
        if (!visualWindow) return false;

        hitWindow = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            HitClassName,
            L"Lume Stage Manager",
            WS_POPUP,
            0, 0, 1, 1,
            nullptr, nullptr, instance, this);
        if (!hitWindow) {
            DestroyWindow(visualWindow);
            visualWindow = nullptr;
            return false;
        }
        // Alpha=1 + SetWindowRgn gives exact cross-process click-through with ~1 KB RAM (zero full-canvas hit bitmap).
        SetLayeredWindowAttributes(hitWindow, 0, 1, LWA_ALPHA);

        notifyWindow.store(hitWindow, std::memory_order_release);
        window_layer::Register(visualWindow, window_layer::Kind::Island, nullptr, true, true);
        window_layer::Register(hitWindow, window_layer::Kind::Island, nullptr, true, true);
        return true;
    }

    DisplayMonitor ResolveMonitor() {
        const auto monitors = ConnectedDisplayMonitors();
        monitorCount = std::max(1, static_cast<int>(monitors.size()));
        if (monitors.empty()) {
            DisplayMonitor fallback;
            fallback.primary = true;
            fallback.bounds = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback.work, 0);
            return fallback;
        }
        const std::wstring identity = OrganizerWide(prefs.screenIdentity);
        const int selected = DisplayMonitorSelection(monitors, prefs.screen, identity);
        if (selected > 0 && selected <= static_cast<int>(monitors.size())) {
            return monitors[static_cast<std::size_t>(selected - 1)];
        }
        for (const auto& mon : monitors) {
            if (mon.primary) return mon;
        }
        return monitors.front();
    }

    void EnsureCapturePipelines() {
        if (!snapshotCache) {
            snapshotCache = std::make_unique<WindowSnapshotCache>([this] {
                if (const HWND hwnd = notifyWindow.load(std::memory_order_acquire)) {
                    PostMessageW(hwnd, SnapshotUpdatedMessage, 0, 0);
                }
            });
        }
        if (!liveCapture) {
            liveCapture = std::make_unique<WgcLiveCapture>(
                [this] {
                    if (const HWND hwnd = notifyWindow.load(std::memory_order_acquire)) {
                        PostMessageW(hwnd, LiveFrameMessage, 0, 0);
                    }
                },
                [this] {
                    if (const HWND hwnd = notifyWindow.load(std::memory_order_acquire)) {
                        PostMessageW(hwnd, LiveStatusChangedMessage, 0, 0);
                    }
                });
        }
    }

    void SyncCaptureTargets() {
        EnsureCapturePipelines();

        std::vector<std::uint64_t> liveHandles;
        if (prefs.livePreview) {
            for (const auto& slot : slots) {
                if (slot.repHandle) liveHandles.push_back(slot.repHandle);
            }
        }
        const std::uint64_t hoveredRep =
            (hoverIndex >= 0 && hoverIndex < static_cast<int>(slots.size()))
                ? slots[static_cast<std::size_t>(hoverIndex)].repHandle
                : 0;
        liveCapture->SetHoveredHandle(hoveredRep);
        liveCapture->SetEnabled(prefs.livePreview);
        liveCapture->SetPaused(!EffectivelyShown());
        ID3D11Device* gpuDevice = prefs.livePreview ? cardRenderer.EnsureDevice() : nullptr;
        liveCapture->SyncTargets(
            gpuDevice,
            gpuDevice ? cardRenderer.DeviceGeneration() : 0,
            liveHandles);
        if (!prefs.livePreview) {
            cardRenderer.TrimDevice();
        }

        // Pause background GDI snapshot polling while auto-hidden (0 GDI bitmap allocations).
        snapshotCache->SetPaused(!EffectivelyShown());
        if (hitWindow) {
            if (!EffectivelyShown()) {
                SetTimer(hitWindow, IdleTrimTimer, IdleTrimMs, nullptr);
            } else {
                KillTimer(hitWindow, IdleTrimTimer);
            }
        }

        // Snapshot cache covers all stacked cards, active windows (for pre-minimize),
        // and any window where WGC is off/paused/unsupported/elevated.
        std::vector<std::uint64_t> snapHandles;
        std::set<std::uint64_t> seen;
        const bool liveActive = prefs.livePreview && liveCapture->Status() == LiveCaptureStatus::Active;
        auto pushSnap = [&](std::uint64_t h) {
            if (!h || !seen.insert(h).second) return;
            if (liveActive && liveCapture->GetLiveFrame(h).srv) return;
            snapHandles.push_back(h);
        };
        for (const auto& slot : slots) {
            for (const auto h : slot.stackHandles) pushSnap(h);
        }
        for (const auto h : activeHandles) {
            if (h && seen.insert(h).second) snapHandles.push_back(h);
        }
        snapshotCache->SetTrackedHandles(std::move(snapHandles));
    }

    void StartAnimation() {
        if (!hitWindow || !running) return;
        if (!animating) {
            animating = true;
            lastFrameSec = AnimationSeconds();
            frameClock.Start(hitWindow, AnimationFrameMessage);
        }
    }

    void StopAnimation() {
        animating = false;
        frameClock.Pause();
    }

    bool CheckForegroundOverlap() const noexcept {
        if (!prefs.autoHideOnOverlap) return false;
        const HWND fg = GetForegroundWindow();
        if (!fg || !IsWindow(fg) || !IsWindowVisible(fg) || IsIconic(fg)) return false;
        if (IsDesktopShellWindow(fg)) return false;

        DWORD fgPid = 0;
        GetWindowThreadProcessId(fg, &fgPid);
        // Keep strip visible while user adjusts settings in a floating (non-maximized) Lume window.
        if (fgPid == GetCurrentProcessId() && !IsZoomed(fg)) return false;

        RECT fgRect{};
        if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &fgRect, sizeof(fgRect)))) {
            if (!GetWindowRect(fg, &fgRect)) return false;
        }

        const int zoneW = DipToPx(stripWidthDip * 0.72f);
        RECT stripZone{};
        stripZone.top = originPx.y + DipToPx(VerticalCanvasPadDip * 0.5f);
        stripZone.bottom = originPx.y + static_cast<int>(canvasPixelH) - DipToPx(VerticalCanvasPadDip * 0.5f);
        if (prefs.side == lume::stage_manager::Side::Right) {
            stripZone.right = activeMonitor.bounds.right;
            stripZone.left = activeMonitor.bounds.right - zoneW;
        } else {
            stripZone.left = activeMonitor.bounds.left;
            stripZone.right = activeMonitor.bounds.left + zoneW;
        }
        RECT overlap{};
        return IntersectRect(&overlap, &fgRect, &stripZone) != FALSE;
    }

    bool CursorInsideRevealBand() const noexcept {
        POINT pt{};
        if (!GetCursorPos(&pt)) return false;
        const int bandW = DipToPx(stripWidthDip + 36.0f);
        const bool inX = prefs.side == lume::stage_manager::Side::Right
            ? (pt.x >= activeMonitor.bounds.right - bandW && pt.x <= activeMonitor.bounds.right)
            : (pt.x >= activeMonitor.bounds.left && pt.x <= activeMonitor.bounds.left + bandW);
        const bool inY = pt.y >= originPx.y && pt.y <= originPx.y + static_cast<int>(canvasPixelH);
        return inX && inY;
    }

    void UpdateOverlapState() {
        if (!running || !hitWindow) return;
        const bool nextHidden = CheckForegroundOverlap();
        if (nextHidden != edgeHidden) {
            edgeHidden = nextHidden;
            if (!edgeHidden) {
                edgeRevealed = false;
                KillTimer(hitWindow, EdgeHideGraceTimer);
            } else if (CursorInsideRevealBand()) {
                edgeRevealed = true;
            } else {
                hoverIndex = -1;
                pressedIndex = -1;
            }
            SyncCaptureTargets();
            StartAnimation();
            RenderFrame(false, true);
        }
    }

    void ShowNotice(const std::wstring& message) {
        if (!running || !hitWindow || message.empty()) return;
        noticeText = message;
        noticeActive = true;
        KillTimer(hitWindow, NoticeClearTimer);
        SetTimer(hitWindow, NoticeClearTimer, NoticeDurationMs, nullptr);
        StartAnimation();
        RenderFrame(false, false);
    }

    bool Start(const lume::stage_manager::Preferences& next) {
        prefs = next;
        if (!prefs.enabled) {
            Stop();
            return true;
        }
        if (!EnsureCreated()) return false;
        EnsureCapturePipelines();
        running = true;
        SetTimer(hitWindow, FallbackSyncTimer, FallbackSyncMs, nullptr);
        SetTimer(hitWindow, OverlapCheckTimer, OverlapCheckMs, nullptr);
        Relayout();
        edgeHidden = CheckForegroundOverlap();
        edgeRevealed = false;
        revealSpring.value = edgeHidden ? 0.0f : 1.0f;
        revealSpring.velocity = 0.0f;
        SyncCaptureTargets();
        RenderFrame(false, true);
        ShowWindow(visualWindow, SW_SHOWNOACTIVATE);
        ShowWindow(hitWindow, SW_SHOWNOACTIVATE);
        visible = true;
        window_layer::WantVisible(visualWindow);
        window_layer::WantVisible(hitWindow);
        StartAnimation();
        if (callbacks.onStateChanged) callbacks.onStateChanged();
        return true;
    }

    void Stop() {
        StopAnimation();
        notifyWindow.store(nullptr, std::memory_order_release);
        if (hitWindow) {
            KillTimer(hitWindow, RefreshDebounceTimer);
            KillTimer(hitWindow, FallbackSyncTimer);
            KillTimer(hitWindow, OverlapCheckTimer);
            KillTimer(hitWindow, EdgeHideGraceTimer);
            KillTimer(hitWindow, NoticeClearTimer);
            KillTimer(hitWindow, LiveThrottleTimer);
            KillTimer(hitWindow, IdleTrimTimer);
        }
        if (liveCapture) {
            liveCapture->Release();
            liveCapture.reset();
        }
        snapshotCache.reset();
        if (hitWindow) {
            window_layer::WantHidden(hitWindow);
            ShowWindow(hitWindow, SW_HIDE);
            HWND old = hitWindow;
            hitWindow = nullptr;
            DestroyWindow(old);
        }
        if (visualWindow) {
            window_layer::WantHidden(visualWindow);
            ShowWindow(visualWindow, SW_HIDE);
            HWND old = visualWindow;
            visualWindow = nullptr;
            DestroyWindow(old);
        }
        cardRenderer.Release();
        visualSurface.Release();
        canvas.reset();
        gpuBitmap = {};
        overlayBitmap = {};
        visualHiddenForTrim = false;
        slots.clear();
        motions.clear();
        sidebarGroups.clear();
        activeHandles.clear();
        noticeText.clear();
        noticeActive = false;
        noticeSpring = {0.0f, 0.0f};
        hoverIndex = -1;
        pressedIndex = -1;
        edgeHidden = false;
        edgeRevealed = false;
        revealSpring = {1.0f, 0.0f};
        trackingMouse = false;
        scrollOffset = 0;
        canvasPixelW = 0;
        canvasPixelH = 0;
        running = false;
        visible = false;
    }

    bool UpdatePreferences(const lume::stage_manager::Preferences& next) {
        const bool sideChanged = prefs.side != next.side;
        prefs = next;
        if (!prefs.enabled) {
            Stop();
            return true;
        }
        if (!running) return Start(next);
        if (sideChanged) {
            motions.clear();
        }
        const std::size_t maxCards = static_cast<std::size_t>(std::clamp(
            prefs.maxCards,
            lume::stage_manager::MinMaxCards,
            lume::stage_manager::MaxMaxCards));
        if (sidebarGroups.size() <= maxCards) {
            scrollOffset = 0;
        } else if (scrollOffset + maxCards > sidebarGroups.size()) {
            scrollOffset = sidebarGroups.size() - maxCards;
        }
        if (hoverIndex >= static_cast<int>(maxCards)) hoverIndex = -1;
        Relayout();
        UpdateOverlapState();
        SyncCaptureTargets();
        StartAnimation();
        RenderFrame(false, true);
        return true;
    }

    void UpdateGroups(const std::vector<lume::stage_manager::StageGroup>& nextGroups,
                      const std::vector<std::uint64_t>& nextActive) {
        sidebarGroups = nextGroups;
        activeHandles = nextActive;
        const std::size_t maxCards = static_cast<std::size_t>(std::max(1, prefs.maxCards));
        if (sidebarGroups.size() <= maxCards) {
            scrollOffset = 0;
        } else if (scrollOffset + maxCards > sidebarGroups.size()) {
            scrollOffset = sidebarGroups.size() - maxCards;
        }
        if (hoverIndex >= static_cast<int>(maxCards)) hoverIndex = -1;
        if (running) {
            Relayout();
            UpdateOverlapState();
            SyncCaptureTargets();
            StartAnimation();
            RenderFrame(false, true);
        }
    }

    void SetAttentionGroups(const std::map<std::string, std::uint32_t>& nextAttention) {
        if (attentionGroups == nextAttention) return;
        attentionGroups = nextAttention;
        if (running && visible) {
            RenderFrame(false, true);
        }
    }

    void CaptureBeforeMinimize(const std::vector<std::uint64_t>& handles) {
        if (!running) return;
        EnsureCapturePipelines();
        for (const auto h : handles) {
            if (h) snapshotCache->CaptureImmediate(h);
        }
    }

    void Relayout() {
        if (!hitWindow || !visualWindow || !running) return;
        activeMonitor = ResolveMonitor();
        const int probeX = (activeMonitor.bounds.left + activeMonitor.bounds.right) / 2;
        const int probeY = (activeMonitor.bounds.top + activeMonitor.bounds.bottom) / 2;
        if (!visible) {
            SetWindowPos(hitWindow, nullptr, probeX, probeY, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
            SetWindowPos(visualWindow, nullptr, probeX, probeY, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
        }
        const unsigned nextDpi = GetDpiForWindow(hitWindow);
        dpi = nextDpi ? nextDpi : 96;
        const float scale = Scale();

        stripWidthDip = static_cast<float>(std::clamp(
            prefs.stripWidth,
            lume::stage_manager::MinStripWidth,
            lume::stage_manager::MaxStripWidth));

        const RECT workArea = activeMonitor.work;
        const float workHeightDip = std::max(
            180.0f,
            static_cast<float>(workArea.bottom - workArea.top) / scale - 2.0f * VerticalWorkSafeDip);

        const float baseCardWDip = std::max(108.0f, stripWidthDip - 16.0f);

        const std::size_t maxCards = static_cast<std::size_t>(std::clamp(
            prefs.maxCards,
            lume::stage_manager::MinMaxCards,
            lume::stage_manager::MaxMaxCards));
        const float availCardsHeightDip = std::max(120.0f, workHeightDip - 2.0f * VerticalCanvasPadDip);
        // Only cap by screen height when even compact readable cards (~48 DIP tall) cannot fit;
        // otherwise honor the user's maxCards and auto-scale cards proportionally below.
        constexpr float MinReadableCardHeightDip = 48.0f;
        constexpr float MinCardGapDip = 10.0f;
        const std::size_t fitByHeight = static_cast<std::size_t>(std::max(
            1.0f,
            std::floor((availCardsHeightDip + MinCardGapDip) / (MinReadableCardHeightDip + MinCardGapDip))));
        const std::size_t displayLimit = std::min(maxCards, fitByHeight);
        const std::size_t visibleCount = sidebarGroups.empty()
            ? 0
            : std::min(displayLimit, sidebarGroups.size() - std::min(scrollOffset, sidebarGroups.size()));

        slots.clear();
        slots.reserve(visibleCount);

        float totalCardsHeightDip = 0.0f;
        float cardsOnlyHeightDip = 0.0f;
        for (std::size_t i = 0; i < visibleCount; ++i) {
            const auto& group = sidebarGroups[scrollOffset + i];
            CardSlot slot;
            slot.groupId = group.id;
            slot.executable = group.executable;
            slot.label = group.label;
            slot.repHandle = group.representativeHandle;
            slot.totalWindows = std::max<std::size_t>(1, group.windows.size());

            if (group.representativeHandle) {
                slot.stackHandles.push_back(group.representativeHandle);
            }
            for (const auto& w : group.windows) {
                if (slot.stackHandles.size() >= MaxStackDepth) break;
                if (w.handle && w.handle != group.representativeHandle) {
                    slot.stackHandles.push_back(w.handle);
                }
            }
            if (slot.stackHandles.empty() && !group.windows.empty()) {
                slot.stackHandles.push_back(group.windows.front().handle);
            }

            const LiveFrameView live = liveCapture ? liveCapture->GetLiveFrame(slot.repHandle) : LiveFrameView{};
            const auto snap = snapshotCache ? snapshotCache->GetSnapshot(slot.repHandle) : nullptr;
            const float aspect = EstimateWindowAspect(slot.repHandle, live, snap.get());
            slot.baseWidthDip = baseCardWDip;
            slot.baseHeightDip = std::clamp(baseCardWDip / aspect, baseCardWDip * 0.54f, baseCardWDip * 0.78f);

            if (i > 0) totalCardsHeightDip += CardGapDip;
            totalCardsHeightDip += slot.baseHeightDip;
            cardsOnlyHeightDip += slot.baseHeightDip;
            slots.push_back(std::move(slot));
        }

        float effectiveGapDip = CardGapDip;
        if (visibleCount > 0 && totalCardsHeightDip > availCardsHeightDip && cardsOnlyHeightDip > 1.0f) {
            const float overallRatio = availCardsHeightDip / totalCardsHeightDip;
            effectiveGapDip = std::max(MinCardGapDip, CardGapDip * std::clamp(overallRatio, 0.55f, 1.0f));
            const float gapsTotal = visibleCount > 1
                ? static_cast<float>(visibleCount - 1) * effectiveGapDip
                : 0.0f;
            const float availForCards = std::max(MinReadableCardHeightDip, availCardsHeightDip - gapsTotal);
            const float shrink = std::clamp(availForCards / cardsOnlyHeightDip, 0.35f, 1.0f);
            totalCardsHeightDip = 0.0f;
            for (std::size_t i = 0; i < slots.size(); ++i) {
                slots[i].baseWidthDip *= shrink;
                slots[i].baseHeightDip *= shrink;
                if (i > 0) totalCardsHeightDip += effectiveGapDip;
                totalCardsHeightDip += slots[i].baseHeightDip;
            }
        }

        std::set<std::string> visibleIds;
        for (const auto& s : slots) visibleIds.insert(s.groupId);
        for (auto it = motions.begin(); it != motions.end();) {
            if (!visibleIds.count(it->first)) it = motions.erase(it);
            else ++it;
        }

        canvasWidthDip = stripWidthDip + InnerExpandPadDip;
        const float contentHeightDip = visibleCount > 0 ? totalCardsHeightDip : EmptyPillHeightDip;
        canvasHeightDip = std::min(workHeightDip, contentHeightDip + 2.0f * VerticalCanvasPadDip);

        const unsigned nextPixW = static_cast<unsigned>(std::max(1.0, std::round(static_cast<double>(canvasWidthDip) * dpi / 96.0)));
        const unsigned nextPixH = static_cast<unsigned>(std::max(1.0, std::round(static_cast<double>(canvasHeightDip) * dpi / 96.0)));

        const int xPx = prefs.side == lume::stage_manager::Side::Right
            ? (activeMonitor.bounds.right - static_cast<int>(nextPixW))
            : activeMonitor.bounds.left;
        const int workCenterY = (workArea.top + workArea.bottom) / 2;
        const int minY = static_cast<int>(workArea.top) + DipToPx(4.0f);
        const int maxY = std::max(minY, static_cast<int>(workArea.bottom) - static_cast<int>(nextPixH) - DipToPx(4.0f));
        const int yPx = std::clamp(workCenterY - static_cast<int>(nextPixH) / 2, minY, maxY);

        const bool geomChanged = (originPx.x != xPx || originPx.y != yPx ||
                                  canvasPixelW != nextPixW || canvasPixelH != nextPixH);
        originPx = {xPx, yPx};
        canvasPixelW = nextPixW;
        canvasPixelH = nextPixH;
        if (geomChanged) {
            SetWindowPos(hitWindow, HWND_TOPMOST, xPx, yPx,
                         static_cast<int>(nextPixW), static_cast<int>(nextPixH),
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            SetWindowPos(visualWindow, hitWindow, xPx, yPx,
                         static_cast<int>(nextPixW), static_cast<int>(nextPixH),
                         SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }

        const float restDistFromEdge = OuterEdgeMarginDip + baseCardWDip * 0.5f * 0.94f;
        restCenterXDip = prefs.side == lume::stage_manager::Side::Right
            ? (canvasWidthDip - restDistFromEdge)
            : restDistFromEdge;

        float cursorY = (canvasHeightDip - totalCardsHeightDip) * 0.5f;
        const float sideSign = SideSign();
        for (std::size_t i = 0; i < slots.size(); ++i) {
            auto& slot = slots[i];
            slot.targetCenterYDip = cursorY + slot.baseHeightDip * 0.5f;
            cursorY += slot.baseHeightDip + effectiveGapDip;

            slot.restBoundsPx = {
                (restCenterXDip - slot.baseWidthDip * 0.5f) * scale,
                (slot.targetCenterYDip - slot.baseHeightDip * 0.5f) * scale,
                slot.baseWidthDip * scale,
                slot.baseHeightDip * scale};

            auto& motion = motions[slot.groupId];
            if (!motion.initialized) {
                motion.initialized = true;
                motion.hover.value = 0.0f;
                motion.scale.value = 0.86f;
                motion.tiltY.value = sideSign * (RestTiltYDeg + 8.0f);
                motion.slideX.value = -sideSign * 22.0f;
                motion.centerY.value = slot.targetCenterYDip + 12.0f;
                motion.opacity.value = 0.0f;
                motion.fan.value = 0.0f;
            }
        }

        const float pillX = prefs.side == lume::stage_manager::Side::Right
            ? (canvasWidthDip - OuterEdgeMarginDip - EmptyPillWidthDip)
            : OuterEdgeMarginDip;
        emptyPillDip = {
            pillX,
            (canvasHeightDip - EmptyPillHeightDip) * 0.5f,
            EmptyPillWidthDip,
            EmptyPillHeightDip};
    }

    void ReclaimIdleHiddenMemory() {
        if (!running || EffectivelyShown() || animating) return;
        if (visualWindow && !visualHiddenForTrim) {
            ShowWindow(visualWindow, SW_HIDE);
            visualHiddenForTrim = true;
        }
        visualSurface.Release();
        canvas.reset();
        gpuBitmap.width = gpuBitmap.height = 0;
        std::vector<std::uint32_t>().swap(gpuBitmap.pixels);
        overlayBitmap.width = overlayBitmap.height = 0;
        std::vector<std::uint32_t>().swap(overlayBitmap.pixels);
        cardRenderer.ReleaseTransientSurfaces();
        if (liveCapture && liveCapture->PruneIdleSessions()) {
            cardRenderer.TrimDevice();
        }
    }

    void UpdateHitMask() {
        if (!hitWindow || !running || canvasPixelW == 0 || canvasPixelH == 0) return;

        HRGN combined = CreateRectRgn(0, 0, 0, 0);
        if (!combined) return;
        auto addRgn = [&](HRGN part) noexcept {
            if (!part) return;
            CombineRgn(combined, combined, part, RGN_OR);
            DeleteObject(part);
        };
        auto addRect = [&](int x0, int y0, int x1, int y1) noexcept {
            x0 = std::clamp(x0, 0, static_cast<int>(canvasPixelW));
            x1 = std::clamp(x1, 0, static_cast<int>(canvasPixelW));
            y0 = std::clamp(y0, 0, static_cast<int>(canvasPixelH));
            y1 = std::clamp(y1, 0, static_cast<int>(canvasPixelH));
            if (x1 > x0 && y1 > y0) addRgn(CreateRectRgn(x0, y0, x1, y1));
        };

        const float scale = Scale();
        const int edgeW = std::max(3, DipToPx(EdgeTriggerWidthDip));

        if (!EffectivelyShown()) {
            const int x0 = prefs.side == lume::stage_manager::Side::Right
                ? std::max(0, static_cast<int>(canvasPixelW) - edgeW)
                : 0;
            const int x1 = prefs.side == lume::stage_manager::Side::Right
                ? static_cast<int>(canvasPixelW)
                : edgeW;
            const int yPad = DipToPx(VerticalCanvasPadDip * 0.5f);
            addRect(x0, yPad, x1, std::max(yPad + 32, static_cast<int>(canvasPixelH) - yPad));
        } else if (slots.empty()) {
            addRect(
                static_cast<int>(std::floor(emptyPillDip.x * scale)),
                static_cast<int>(std::floor(emptyPillDip.y * scale)),
                static_cast<int>(std::ceil((emptyPillDip.x + emptyPillDip.width) * scale)),
                static_cast<int>(std::ceil((emptyPillDip.y + emptyPillDip.height) * scale)));
        } else {
            for (std::size_t i = 0; i < slots.size(); ++i) {
                const auto& slot = slots[i];
                if (slot.hasQuad) {
                    POINT pts[4] = {
                        {static_cast<LONG>(std::lround(slot.frontQuadPx.x[0])),
                         static_cast<LONG>(std::lround(slot.frontQuadPx.y[0]))},
                        {static_cast<LONG>(std::lround(slot.frontQuadPx.x[1])),
                         static_cast<LONG>(std::lround(slot.frontQuadPx.y[1]))},
                        {static_cast<LONG>(std::lround(slot.frontQuadPx.x[2])),
                         static_cast<LONG>(std::lround(slot.frontQuadPx.y[2]))},
                        {static_cast<LONG>(std::lround(slot.frontQuadPx.x[3])),
                         static_cast<LONG>(std::lround(slot.frontQuadPx.y[3]))},
                    };
                    addRgn(CreatePolygonRgn(pts, 4, WINDING));
                }
                if (slot.iconBoundsPx.width > 1.0f && slot.iconBoundsPx.height > 1.0f) {
                    addRect(
                        static_cast<int>(std::floor(slot.iconBoundsPx.x)),
                        static_cast<int>(std::floor(slot.iconBoundsPx.y)),
                        static_cast<int>(std::ceil(slot.iconBoundsPx.x + slot.iconBoundsPx.width)),
                        static_cast<int>(std::ceil(slot.iconBoundsPx.y + slot.iconBoundsPx.height)));
                }
                if (static_cast<int>(i) == hoverIndex) {
                    addRect(
                        static_cast<int>(std::floor(slot.restBoundsPx.x)),
                        static_cast<int>(std::floor(slot.restBoundsPx.y)),
                        static_cast<int>(std::ceil(slot.restBoundsPx.x + slot.restBoundsPx.width)),
                        static_cast<int>(std::ceil(slot.restBoundsPx.y + slot.restBoundsPx.height)));
                }
            }
            if (edgeHidden && edgeRevealed) {
                const int x0 = prefs.side == lume::stage_manager::Side::Right
                    ? std::max(0, static_cast<int>(canvasPixelW) - edgeW)
                    : 0;
                const int x1 = prefs.side == lume::stage_manager::Side::Right
                    ? static_cast<int>(canvasPixelW)
                    : edgeW;
                addRect(x0, 0, x1, static_cast<int>(canvasPixelH));
            }
        }

        if (!SetWindowRgn(hitWindow, combined, FALSE)) {
            DeleteObject(combined);
        }
    }

    bool StepSprings(float dt) {
        const bool reduced = ReducedMotionEnabled();
        const float sideSign = SideSign();
        bool moving = false;

        const float targetReveal = EffectivelyShown() ? 1.0f : 0.0f;
        if (revealSpring.Step(targetReveal, dt, EffectivelyShown() ? 24.0f : 20.0f,
                              EffectivelyShown() ? 0.78f : 0.86f, 0.002f, reduced)) {
            moving = true;
        }

        const float targetNotice = noticeActive ? 1.0f : 0.0f;
        if (noticeSpring.Step(targetNotice, dt, 22.0f, 0.85f, 0.003f, reduced)) {
            moving = true;
        } else if (!noticeActive && noticeSpring.value <= 0.01f) {
            noticeText.clear();
        }

        if (slots.empty()) {
            const float target = (hoverIndex == 0 && EffectivelyShown()) ? 1.0f : 0.0f;
            if (emptyHoverSpring.Step(target, dt, 20.0f, 0.80f, 0.002f, reduced)) {
                moving = true;
            }
            return moving;
        }

        for (std::size_t i = 0; i < slots.size(); ++i) {
            const auto& slot = slots[i];
            auto& m = motions[slot.groupId];
            const bool hovered = EffectivelyShown() && static_cast<int>(i) == hoverIndex;
            const bool pressed = hovered && static_cast<int>(i) == pressedIndex;

            float neighborNudge = 0.0f;
            if (EffectivelyShown() && hoverIndex >= 0 && hoverIndex < static_cast<int>(slots.size()) && !hovered) {
                const int diff = static_cast<int>(i) - hoverIndex;
                const float falloff = 1.0f / static_cast<float>(std::abs(diff));
                neighborNudge = (diff < 0 ? -NeighborSpreadDip : NeighborSpreadDip) * falloff;
            }

            const float targetHover = hovered ? 1.0f : 0.0f;
            const float targetScale = pressed ? PressScale : (hovered ? HoverScale : 1.0f);
            const float targetTiltY = sideSign * (hovered ? HoverTiltYDeg : RestTiltYDeg);
            const float targetSlideX = sideSign * (hovered ? HoverSlideXDip : 0.0f);
            const float targetCenterY = slot.targetCenterYDip + neighborNudge;
            const float targetOpacity = 1.0f;
            const float targetFan = hovered ? 1.0f : 0.0f;

            if (m.hover.Step(targetHover, dt, 20.0f, 0.80f, 0.002f, reduced)) moving = true;
            if (m.scale.Step(targetScale, dt, 24.0f, 0.68f, 0.001f, reduced)) moving = true;
            if (m.tiltY.Step(targetTiltY, dt, 21.0f, 0.74f, 0.04f, reduced)) moving = true;
            if (m.slideX.Step(targetSlideX, dt, 23.0f, 0.72f, 0.05f, reduced)) moving = true;
            if (m.centerY.Step(targetCenterY, dt, 22.0f, 0.82f, 0.08f, reduced)) moving = true;
            if (m.opacity.Step(targetOpacity, dt, 18.0f, 0.88f, 0.003f, reduced)) moving = true;
            if (m.fan.Step(targetFan, dt, 20.0f, 0.74f, 0.002f, reduced)) moving = true;
        }
        return moving;
    }

    void RenderFrame(bool advanceTime, bool forceHitMask) {
        if (!visualWindow || !hitWindow || !running || canvasPixelW == 0 || canvasPixelH == 0) return;

        bool stillMoving = false;
        if (advanceTime) {
            const double now = AnimationSeconds();
            const float dt = std::clamp(static_cast<float>(now - lastFrameSec), 0.0005f, 0.05f);
            lastFrameSec = now;
            stillMoving = StepSprings(dt);
        } else {
            stillMoving = StepSprings(0.0f);
        }

        const float scale = Scale();
        const float sideSign = SideSign();
        const float reveal = std::clamp(revealSpring.value, 0.0f, 1.0f);
        if (visualHiddenForTrim && !EffectivelyShown() && reveal <= 0.005f &&
            !noticeActive && noticeSpring.value <= 0.02f) {
            if (forceHitMask) UpdateHitMask();
            if (advanceTime && !stillMoving) StopAnimation();
            return;
        }
        const float revealSlideDip = -sideSign * (1.0f - reveal) * (stripWidthDip + 28.0f);
        const float stripMidY = canvasHeightDip * 0.5f;
        const float halfStripSpan = std::max(1.0f, canvasHeightDip * 0.42f);

        std::vector<std::size_t> drawOrder;
        drawOrder.reserve(slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (static_cast<int>(i) != hoverIndex) drawOrder.push_back(i);
        }
        if (hoverIndex >= 0 && hoverIndex < static_cast<int>(slots.size())) {
            drawOrder.push_back(static_cast<std::size_t>(hoverIndex));
        }

        std::vector<PerspectiveCardDraw> drawList;
        drawList.reserve(slots.size() * MaxStackDepth);

        for (const std::size_t idx : drawOrder) {
            auto& slot = slots[idx];
            const auto& m = motions[slot.groupId];
            const float opacity = std::clamp(m.opacity.value, 0.0f, 1.0f) * reveal;
            const float hover = std::clamp(m.hover.value, 0.0f, 1.0f);
            const float fan = std::clamp(m.fan.value, 0.0f, 1.0f);
            const float frontCenterXDip = restCenterXDip + m.slideX.value + revealSlideDip;
            const float frontCenterYDip = m.centerY.value;

            const float normY = std::clamp((frontCenterYDip - stripMidY) / halfStripSpan, -1.0f, 1.0f);
            const float gazeTiltX = -normY * MaxVerticalGazeDeg * (1.0f - hover * 0.85f);

            const std::size_t stackCount = std::min(slot.stackHandles.size(), MaxStackDepth);
            for (std::size_t rev = stackCount; rev > 0; --rev) {
                const std::size_t stackIdx = rev - 1;
                const std::uint64_t handle = slot.stackHandles[stackIdx];
                const LiveFrameView live = (prefs.livePreview && liveCapture)
                    ? liveCapture->GetLiveFrame(handle)
                    : LiveFrameView{};
                const auto snap = (!live.srv && snapshotCache)
                    ? snapshotCache->GetSnapshot(handle)
                    : nullptr;
                const float stackF = static_cast<float>(stackIdx);

                PerspectiveCardDraw card;
                card.textureKey = handle;
                card.snapshot = snap;
                card.liveSrv = live.srv;

                const float fanOffsetX = sideSign * stackF * (10.0f + 11.0f * fan);
                const float fanOffsetY = -stackF * (6.0f + 5.5f * fan);
                const float stackScale = 1.0f - stackF * (0.065f - 0.015f * fan);
                const float extraTiltY = sideSign * stackF * (3.2f * (1.0f - 0.4f * fan));

                card.centerX = (frontCenterXDip + fanOffsetX) * scale;
                card.centerY = (frontCenterYDip + fanOffsetY) * scale;
                card.width = slot.baseWidthDip * scale;
                card.height = slot.baseHeightDip * scale;
                card.cornerRadius = CardCornerRadiusDip * scale;
                card.tiltYDeg = m.tiltY.value + extraTiltY;
                card.tiltXDeg = gazeTiltX;
                card.zOffset = stackF * (30.0f + 10.0f * fan) * scale;
                card.scale = std::max(0.2f, m.scale.value * stackScale);
                card.opacity = opacity * (stackIdx == 0 ? 1.0f : (0.94f - stackF * 0.08f));
                card.hover = stackIdx == 0 ? hover : (hover * 0.45f);
                card.dim = stackIdx == 0 ? 1.0f : (0.86f - stackF * 0.11f);

                if (stackIdx == 0) {
                    slot.frontQuadPx = ProjectCardQuad(
                        card, static_cast<float>(canvasPixelW), static_cast<float>(canvasPixelH), scale);
                    slot.hasQuad = true;
                }
                if (opacity > 0.005f) {
                    drawList.push_back(std::move(card));
                }
            }
        }

        // 1) Hardware D3D11 pass onto visualWindow (WS_EX_TRANSPARENT, never blocks desktop clicks).
        bool gpuReady = false;
        bool deviceRecreated = false;
        if (!drawList.empty()) {
            const std::uint64_t genBefore = cardRenderer.DeviceGeneration();
            gpuReady = cardRenderer.Render(canvasPixelW, canvasPixelH, scale, drawList, gpuBitmap);
            deviceRecreated = (genBefore != 0 && cardRenderer.DeviceGeneration() != genBefore);
        }
        if (deviceRecreated) {
            canvas.reset();
            SyncCaptureTargets();
        }
        if (!gpuReady) {
            gpuBitmap.width = canvasPixelW;
            gpuBitmap.height = canvasPixelH;
            gpuBitmap.pixels.assign(static_cast<std::size_t>(canvasPixelW) * static_cast<std::size_t>(canvasPixelH), 0u);
        }

        // 2) Direct2D overlay pass: floating app icons, stack count badges, hover-only title pill, transient notice.
        if (!canvas) canvas = std::make_unique<WidgetCanvas>();
        if (canvas->Begin(canvasWidthDip, canvasHeightDip, dpi)) {
            if (slots.empty() && reveal > 0.02f) {
                const float h = std::clamp(emptyHoverSpring.value, 0.0f, 1.0f);
                const WidgetRect pill{
                    emptyPillDip.x + sideSign * (h * 4.0f) + revealSlideDip,
                    emptyPillDip.y,
                    emptyPillDip.width,
                    emptyPillDip.height};
                canvas->Rounded({pill.x, pill.y + 3.0f, pill.width, pill.height},
                                pill.height * 0.5f, 0x000000, (0.22f + 0.08f * h) * reveal);
                canvas->Rounded(pill, pill.height * 0.5f, 0x161922, (0.62f + 0.14f * h) * reveal);
                canvas->DashedRounded(pill, pill.height * 0.5f, 0xffffff, (0.22f + 0.16f * h) * reveal, 1.0f);
                canvas->Ellipse({pill.x + 14.0f, pill.y + pill.height * 0.5f - 3.5f, 7.0f, 7.0f},
                                0x56c2ff, 0.90f * reveal);
                canvas->Text(L"\u53f0\u524d\u8c03\u5ea6",
                             {pill.x + 26.0f, pill.y, pill.width - 34.0f, pill.height},
                             12.0f, 0xf5f7fb, (0.90f + 0.08f * h) * reveal,
                             WidgetTextWeight::Medium, WidgetTextAlign::Left);
            } else if (reveal > 0.02f) {
                for (const std::size_t idx : drawOrder) {
                    auto& slot = slots[idx];
                    if (!slot.hasQuad) continue;
                    const auto& m = motions[slot.groupId];
                    const float opacity = std::clamp(m.opacity.value, 0.0f, 1.0f) * reveal;
                    const float hover = std::clamp(m.hover.value, 0.0f, 1.0f);
                    if (opacity <= 0.01f) continue;

                    const auto appIcon = snapshotCache
                        ? snapshotCache->GetAppIcon(slot.repHandle, slot.executable)
                        : nullptr;
                    const bool hasFrontTexture =
                        (prefs.livePreview && liveCapture && liveCapture->GetLiveFrame(slot.repHandle).srv != nullptr) ||
                        (snapshotCache && snapshotCache->GetSnapshot(slot.repHandle) != nullptr);

                    if (!hasFrontTexture && appIcon) {
                        const float cxDip = (slot.frontQuadPx.x[0] + slot.frontQuadPx.x[1] +
                                             slot.frontQuadPx.x[2] + slot.frontQuadPx.x[3]) * 0.25f / scale;
                        const float cyDip = (slot.frontQuadPx.y[0] + slot.frontQuadPx.y[1] +
                                             slot.frontQuadPx.y[2] + slot.frontQuadPx.y[3]) * 0.25f / scale;
                        const float bigIcon = 38.0f * std::clamp(m.scale.value, 0.85f, 1.2f);
                        canvas->ImageBitmap(
                            appIcon,
                            {cxDip - bigIcon * 0.5f, cyDip - bigIcon * 0.5f, bigIcon, bigIcon},
                            0.90f * opacity, 8.0f);
                    }

                    const bool rightDock = prefs.side == lume::stage_manager::Side::Right;
                    const float cornerXDip = (rightDock ? slot.frontQuadPx.x[2] : slot.frontQuadPx.x[3]) / scale;
                    const float cornerYDip = (rightDock ? slot.frontQuadPx.y[2] : slot.frontQuadPx.y[3]) / scale;
                    const float iconSize = AppIconSizeDip * (1.0f + 0.08f * hover);
                    const float iconX = rightDock
                        ? (cornerXDip - iconSize + 5.0f)
                        : (cornerXDip - 5.0f);
                    const float iconY = cornerYDip - iconSize + 6.0f;
                    slot.iconBoundsPx = {
                        iconX * scale, iconY * scale, iconSize * scale, iconSize * scale};

                    if (appIcon) {
                        canvas->Rounded({iconX - 1.5f, iconY + 3.5f, iconSize + 3.0f, iconSize + 2.0f},
                                        9.0f, 0x000000, 0.24f * opacity);
                        canvas->Rounded({iconX, iconY + 2.0f, iconSize, iconSize},
                                        8.0f, 0x000000, 0.30f * opacity);
                        canvas->ImageBitmap(appIcon, {iconX, iconY, iconSize, iconSize}, opacity, 7.0f);
                    }

                    if (slot.totalWindows > 1) {
                        const float badgeW = 19.0f;
                        const float badgeH = 16.0f;
                        const float badgeX = rightDock ? (iconX - 7.0f) : (iconX + iconSize - 11.0f);
                        const float badgeY = iconY - 4.0f;
                        canvas->Rounded({badgeX, badgeY + 1.5f, badgeW, badgeH},
                                        8.0f, 0x000000, 0.32f * opacity);
                        canvas->Rounded({badgeX, badgeY, badgeW, badgeH},
                                        8.0f, 0x1e2430, 0.88f * opacity);
                        canvas->DashedRounded({badgeX, badgeY, badgeW, badgeH},
                                              8.0f, 0xffffff, 0.36f * opacity, 0.9f);
                        canvas->Text(std::to_wstring(slot.totalWindows),
                                     {badgeX, badgeY - 0.5f, badgeW, badgeH + 0.5f},
                                     10.0f, 0xffffff, 0.96f * opacity,
                                     WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                    }

                    if (const auto attnIt = attentionGroups.find(slot.groupId); attnIt != attentionGroups.end()) {
                        const bool useInnerTop = slot.totalWindows <= 1;
                        const float dotCx = rightDock
                            ? (useInnerTop ? (iconX + 2.0f) : (iconX + iconSize - 2.0f))
                            : (useInnerTop ? (iconX + iconSize - 2.0f) : (iconX + 2.0f));
                        const float dotCy = iconY + 2.0f;
                        const std::uint32_t unreadCount = attnIt->second;
                        if (unreadCount > 0) {
                            const std::wstring text = unreadCount >= 100 ? L"99+" : std::to_wstring(unreadCount);
                            const float pillH = 15.5f;
                            const float pillW = text.size() >= 3 ? 26.0f : text.size() == 2 ? 20.5f : 15.5f;
                            const float pillX = dotCx - pillW * 0.5f;
                            const float pillY = dotCy - pillH * 0.5f;
                            canvas->Rounded({pillX - 1.5f, pillY - 1.5f, pillW + 3.0f, pillH + 3.0f},
                                            (pillH + 3.0f) * 0.5f, 0xff3b30, 0.24f * opacity);
                            canvas->Rounded({pillX - 1.0f, pillY - 1.0f, pillW + 2.0f, pillH + 2.0f},
                                            (pillH + 2.0f) * 0.5f, 0xffffff, 0.92f * opacity);
                            canvas->Rounded({pillX, pillY, pillW, pillH},
                                            pillH * 0.5f, 0xff3b30, opacity);
                            canvas->Text(text, {pillX, pillY - 0.5f, pillW, pillH + 0.5f},
                                         9.5f, 0xffffff, opacity,
                                         WidgetTextWeight::Semibold, WidgetTextAlign::Center);
                        } else {
                            // Subtle glow + crisp white halo + macOS system red unread indicator.
                            canvas->AnnularSector(dotCx, dotCy, 0.0f, 8.2f, 0.0f, 360.0f, 0xff3b30, 0.28f * opacity);
                            canvas->AnnularSector(dotCx, dotCy, 0.0f, 6.2f, 0.0f, 360.0f, 0xffffff, 0.94f * opacity);
                            canvas->AnnularSector(dotCx, dotCy, 0.0f, 4.7f, 0.0f, 360.0f, 0xff3b30, opacity);
                        }
                    }

                    if (hover > 0.03f) {
                        const float pillAlpha = hover * opacity;
                        std::wstring title = OrganizerWide(slot.label);
                        if (title.empty()) title = L"\u7a97\u53e3";
                        const float maxPillW = std::min(canvasWidthDip - 24.0f, slot.baseWidthDip * 1.18f);
                        title = TruncateText(*canvas, std::move(title), maxPillW - 22.0f, 11.5f, WidgetTextWeight::Medium);
                        const float textW = canvas->MeasureText(title, 11.5f, WidgetTextWeight::Medium);
                        const float pillW = std::clamp(textW + 20.0f, 52.0f, maxPillW);
                        const float pillH = 23.0f;

                        const float bottomMidX = (slot.frontQuadPx.x[2] + slot.frontQuadPx.x[3]) * 0.5f / scale;
                        const float bottomMaxY = std::max(slot.frontQuadPx.y[2], slot.frontQuadPx.y[3]) / scale;
                        const float pillX = std::clamp(bottomMidX - pillW * 0.5f, 8.0f, canvasWidthDip - pillW - 8.0f);
                        const float pillY = std::clamp(
                            bottomMaxY + 4.0f + (1.0f - hover) * 5.0f,
                            6.0f,
                            canvasHeightDip - pillH - 6.0f);

                        canvas->Rounded({pillX, pillY + 2.5f, pillW, pillH},
                                        pillH * 0.5f, 0x000000, 0.32f * pillAlpha);
                        canvas->Rounded({pillX, pillY, pillW, pillH},
                                        pillH * 0.5f, 0x151821, 0.84f * pillAlpha);
                        canvas->DashedRounded({pillX, pillY, pillW, pillH},
                                              pillH * 0.5f, 0xffffff, 0.24f * pillAlpha, 0.9f);
                        canvas->Text(title, {pillX + 10.0f, pillY - 0.5f, pillW - 20.0f, pillH},
                                     11.5f, 0xf7f9fc, 0.96f * pillAlpha,
                                     WidgetTextWeight::Medium, WidgetTextAlign::Center);
                    }
                }
            }

            const float noticeA = std::clamp(noticeSpring.value, 0.0f, 1.0f);
            if (noticeA > 0.02f && !noticeText.empty()) {
                const float maxW = canvasWidthDip - 16.0f;
                const std::wstring msg = TruncateText(*canvas, noticeText, maxW - 30.0f, 11.5f, WidgetTextWeight::Medium);
                const float textW = canvas->MeasureText(msg, 11.5f, WidgetTextWeight::Medium);
                const float pillW = std::clamp(textW + 30.0f, 96.0f, maxW);
                const float pillH = 28.0f;
                const float pillX = prefs.side == lume::stage_manager::Side::Right
                    ? (canvasWidthDip - pillW - 10.0f)
                    : 10.0f;
                const float pillY = canvasHeightDip - pillH - 10.0f + (1.0f - noticeA) * 8.0f;
                canvas->Rounded({pillX, pillY + 3.0f, pillW, pillH}, 14.0f, 0x000000, 0.36f * noticeA);
                canvas->Rounded({pillX, pillY, pillW, pillH}, 14.0f, 0x1b1e28, 0.92f * noticeA);
                canvas->DashedRounded({pillX, pillY, pillW, pillH}, 14.0f, 0xf59e0b, 0.55f * noticeA, 1.0f);
                canvas->Ellipse({pillX + 11.0f, pillY + pillH * 0.5f - 3.5f, 7.0f, 7.0f}, 0xf59e0b, 0.95f * noticeA);
                canvas->Text(msg, {pillX + 22.0f, pillY - 0.5f, pillW - 28.0f, pillH},
                             11.5f, 0xf8fafc, 0.96f * noticeA, WidgetTextWeight::Medium, WidgetTextAlign::Left);
            }

            if (canvas->Finish(overlayBitmap)) {
                CompositeOver(gpuBitmap, overlayBitmap);
            }
        }

        if (visualHiddenForTrim && (reveal > 0.005f || noticeSpring.value > 0.02f)) {
            ShowWindow(visualWindow, SW_SHOWNOACTIVATE);
            visualHiddenForTrim = false;
        }
        if (!visualHiddenForTrim) {
            visualSurface.Present(visualWindow, gpuBitmap, &originPx);
        }

        ++animFrameCounter;
        if (forceHitMask || !stillMoving || (animFrameCounter % 3u) == 0u) {
            UpdateHitMask();
        }

        if (advanceTime && !stillMoving) {
            StopAnimation();
        }
    }

    void DrainLiveFrames() {
        if (!running || !prefs.livePreview || !liveCapture || !EffectivelyShown()) return;
        // Re-sync in case permission prompt just completed asynchronously.
        if (liveCapture->Status() == LiveCaptureStatus::PermissionRequired) {
            SyncCaptureTargets();
        }
        unsigned nextDelayMs = 0;
        const bool updated = liveCapture->ConsumeFrames(cardRenderer, &nextDelayMs);
        if (nextDelayMs > 0 && hitWindow) {
            SetTimer(hitWindow, LiveThrottleTimer, std::max(16u, nextDelayMs), nullptr);
        }
        if (updated) {
            RenderFrame(false, false);
        }
    }

    int HitCard(POINT clientPt) const {
        if (!EffectivelyShown()) return -1;
        const float px = static_cast<float>(clientPt.x);
        const float py = static_cast<float>(clientPt.y);
        const float scale = Scale();

        if (slots.empty()) {
            const WidgetRect pillPx{
                emptyPillDip.x * scale, emptyPillDip.y * scale,
                emptyPillDip.width * scale, emptyPillDip.height * scale};
            return PointInRectPad(px, py, pillPx, 2.0f * scale) ? 0 : -1;
        }

        auto hitSlot = [&](std::size_t i, bool hysteresis) -> bool {
            const auto& slot = slots[i];
            if (slot.hasQuad && PointInProjectedQuad(px, py, slot.frontQuadPx)) return true;
            if (PointInRectPad(px, py, slot.iconBoundsPx, 2.0f * scale)) return true;
            if (hysteresis && PointInRectPad(px, py, slot.restBoundsPx, 2.0f * scale)) return true;
            return false;
        };

        if (hoverIndex >= 0 && hoverIndex < static_cast<int>(slots.size())) {
            if (hitSlot(static_cast<std::size_t>(hoverIndex), true)) return hoverIndex;
        }
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (static_cast<int>(i) == hoverIndex) continue;
            if (hitSlot(i, false)) return static_cast<int>(i);
        }
        return -1;
    }

    void ShowContextMenu(POINT screenPt) {
        if (menuOpen || !hitWindow) return;
        POINT clientPt = screenPt;
        ScreenToClient(hitWindow, &clientPt);
        const int hit = HitCard(clientPt);
        const bool onCard = hit >= 0 && hit < static_cast<int>(slots.size());

        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        if (onCard) {
            const auto& slot = slots[static_cast<std::size_t>(hit)];
            AppendMenuW(menu, MF_STRING, CmdActivate, L"\u5207\u6362\u5230\u6b64\u5de5\u4f5c\u7ec4");
            if (slot.totalWindows > 1) {
                AppendMenuW(menu, MF_STRING, CmdCloseWindow, L"\u5173\u95ed\u5f53\u524d\u9884\u89c8\u7a97\u53e3");
                const std::wstring closeAllLabel =
                    L"\u5173\u95ed\u6b64\u5de5\u4f5c\u7ec4\u5168\u90e8\u7a97\u53e3 (" +
                    std::to_wstring(slot.totalWindows) + L")";
                AppendMenuW(menu, MF_STRING, CmdCloseGroup, closeAllLabel.c_str());
            } else {
                AppendMenuW(menu, MF_STRING, CmdCloseWindow, L"\u5173\u95ed\u6b64\u7a97\u53e3");
            }
            if (!slot.executable.empty()) {
                AppendMenuW(menu, MF_STRING, CmdExclude, L"\u4ece\u53f0\u524d\u8c03\u5ea6\u5ffd\u7565\u6b64\u5e94\u7528");
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(menu,
                    MF_STRING | (prefs.side == lume::stage_manager::Side::Left ? MF_CHECKED : 0),
                    CmdSideLeft, L"\u505c\u9760\u5728\u5de6\u4fa7");
        AppendMenuW(menu,
                    MF_STRING | (prefs.side == lume::stage_manager::Side::Right ? MF_CHECKED : 0),
                    CmdSideRight, L"\u505c\u9760\u5728\u53f3\u4fa7");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CmdOpenSettings, L"\u6253\u5f00\u53f0\u524d\u8c03\u5ea6\u8bbe\u7f6e");
        AppendMenuW(menu, MF_STRING, CmdDisable, L"\u5173\u95ed\u53f0\u524d\u8c03\u5ea6");

        menuOpen = true;
        SetForegroundWindow(hitWindow);
        const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            screenPt.x, screenPt.y, hitWindow, nullptr));
        DestroyMenu(menu);
        menuOpen = false;
        UpdateOverlapState();

        if (cmd == CmdActivate && onCard && callbacks.onActivateGroup) {
            callbacks.onActivateGroup(slots[static_cast<std::size_t>(hit)].groupId);
        } else if (cmd == CmdCloseWindow && onCard && callbacks.onCloseWindow) {
            callbacks.onCloseWindow(slots[static_cast<std::size_t>(hit)].repHandle);
        } else if (cmd == CmdCloseGroup && onCard && callbacks.onCloseGroup) {
            callbacks.onCloseGroup(slots[static_cast<std::size_t>(hit)].groupId);
        } else if (cmd == CmdExclude && onCard && callbacks.onExcludeExecutable) {
            callbacks.onExcludeExecutable(slots[static_cast<std::size_t>(hit)].executable);
        } else if (cmd == CmdSideLeft && callbacks.onSwitchSide) {
            callbacks.onSwitchSide(lume::stage_manager::Side::Left);
        } else if (cmd == CmdSideRight && callbacks.onSwitchSide) {
            callbacks.onSwitchSide(lume::stage_manager::Side::Right);
        } else if (cmd == CmdOpenSettings && callbacks.onOpenSettings) {
            callbacks.onOpenSettings();
        } else if (cmd == CmdDisable && callbacks.onDisable) {
            callbacks.onDisable();
        }
    }

    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            self->hitWindow = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);

        switch (message) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (self->edgeHidden && !self->edgeRevealed) {
                self->edgeRevealed = true;
                KillTimer(hwnd, EdgeHideGraceTimer);
                self->SyncCaptureTargets();
                self->StartAnimation();
                self->RenderFrame(false, true);
            } else if (self->edgeRevealed) {
                KillTimer(hwnd, EdgeHideGraceTimer);
            }

            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const int hit = self->HitCard(pt);
            if (hit != self->hoverIndex) {
                self->hoverIndex = hit;
                if (self->pressedIndex != hit) self->pressedIndex = -1;
                if (self->liveCapture) {
                    const std::uint64_t hoveredRep =
                        (hit >= 0 && hit < static_cast<int>(self->slots.size()))
                            ? self->slots[static_cast<std::size_t>(hit)].repHandle
                            : 0;
                    self->liveCapture->SetHoveredHandle(hoveredRep);
                }
                self->StartAnimation();
                self->RenderFrame(false, true);
            }
            if (!self->trackingMouse) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) self->trackingMouse = true;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->trackingMouse = false;
            if (self->hoverIndex != -1 || self->pressedIndex != -1) {
                self->hoverIndex = -1;
                self->pressedIndex = -1;
                if (self->liveCapture) self->liveCapture->SetHoveredHandle(0);
                self->StartAnimation();
                self->RenderFrame(false, true);
            }
            if (self->edgeHidden && self->edgeRevealed) {
                SetTimer(hwnd, EdgeHideGraceTimer, EdgeHideGraceMs, nullptr);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const int hit = self->HitCard(pt);
            if (hit != self->pressedIndex) {
                self->pressedIndex = hit;
                self->StartAnimation();
                self->RenderFrame(false, false);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const int hit = self->HitCard(pt);
            const int pressed = self->pressedIndex;
            self->pressedIndex = -1;
            self->StartAnimation();
            self->RenderFrame(false, true);
            if (pressed >= 0 && pressed == hit &&
                hit < static_cast<int>(self->slots.size()) &&
                self->callbacks.onActivateGroup) {
                self->callbacks.onActivateGroup(self->slots[static_cast<std::size_t>(hit)].groupId);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(w);
            const std::size_t maxCards = static_cast<std::size_t>(std::max(1, self->prefs.maxCards));
            if (self->sidebarGroups.size() > maxCards) {
                const std::size_t maxOffset = self->sidebarGroups.size() - maxCards;
                if (delta < 0 && self->scrollOffset < maxOffset) {
                    ++self->scrollOffset;
                    self->Relayout();
                    self->SyncCaptureTargets();
                    self->StartAnimation();
                    self->RenderFrame(false, true);
                } else if (delta > 0 && self->scrollOffset > 0) {
                    --self->scrollOffset;
                    self->Relayout();
                    self->SyncCaptureTargets();
                    self->StartAnimation();
                    self->RenderFrame(false, true);
                }
            }
            return 0;
        }
        case WM_CONTEXTMENU: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (pt.x == -1 && pt.y == -1) GetCursorPos(&pt);
            self->ShowContextMenu(pt);
            return 0;
        }
        case AnimationFrameMessage:
            self->frameClock.Consumed();
            if (self->running && self->animating) {
                self->RenderFrame(true, false);
            }
            return 0;
        case SnapshotUpdatedMessage:
            if (self->running) {
                self->Relayout();
                self->StartAnimation();
                self->RenderFrame(false, true);
            }
            return 0;
        case LiveFrameMessage:
            self->DrainLiveFrames();
            return 0;
        case LiveStatusChangedMessage:
            if (self->running && self->callbacks.onStateChanged) {
                self->callbacks.onStateChanged();
            }
            return 0;
        case WindowTracker::ChangeMessage:
            SetTimer(hwnd, RefreshDebounceTimer, RefreshDebounceMs, nullptr);
            self->UpdateOverlapState();
            return 0;
        case WM_TIMER:
            if (w == RefreshDebounceTimer) {
                KillTimer(hwnd, RefreshDebounceTimer);
                if (self->callbacks.onWindowsDirty) self->callbacks.onWindowsDirty();
                return 0;
            }
            if (w == FallbackSyncTimer) {
                if (self->callbacks.onWindowsDirty) self->callbacks.onWindowsDirty();
                return 0;
            }
            if (w == OverlapCheckTimer) {
                self->UpdateOverlapState();
                if (self->liveCapture && self->liveCapture->PruneIdleSessions()) {
                    self->cardRenderer.TrimDevice();
                }
                return 0;
            }
            if (w == IdleTrimTimer) {
                KillTimer(hwnd, IdleTrimTimer);
                self->ReclaimIdleHiddenMemory();
                return 0;
            }
            if (w == LiveThrottleTimer) {
                KillTimer(hwnd, LiveThrottleTimer);
                self->DrainLiveFrames();
                return 0;
            }
            if (w == EdgeHideGraceTimer) {
                if (self->edgeHidden && self->edgeRevealed && !self->menuOpen) {
                    if (self->CursorInsideRevealBand()) {
                        return 0;
                    }
                    KillTimer(hwnd, EdgeHideGraceTimer);
                    self->edgeRevealed = false;
                    self->hoverIndex = -1;
                    self->pressedIndex = -1;
                    self->SyncCaptureTargets();
                    self->StartAnimation();
                    self->RenderFrame(false, true);
                } else {
                    KillTimer(hwnd, EdgeHideGraceTimer);
                }
                return 0;
            }
            if (w == NoticeClearTimer) {
                KillTimer(hwnd, NoticeClearTimer);
                self->noticeActive = false;
                self->StartAnimation();
                self->RenderFrame(false, false);
                return 0;
            }
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            if (self->running) {
                if (message == WM_DISPLAYCHANGE && self->cardRenderer.IsDeviceLost()) {
                    if (self->liveCapture) self->liveCapture->Release();
                    self->cardRenderer.Release();
                    self->canvas.reset();
                }
                self->Relayout();
                self->UpdateOverlapState();
                self->SyncCaptureTargets();
                self->StartAnimation();
                self->RenderFrame(false, true);
                if (self->callbacks.onDisplayChanged) self->callbacks.onDisplayChanged();
            }
            return 0;
        case WM_NCDESTROY:
            self->notifyWindow.store(nullptr, std::memory_order_release);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (self->hitWindow == hwnd) self->hitWindow = nullptr;
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

StageStripWindow::StageStripWindow(HINSTANCE instance, StageStripCallbacks callbacks)
    : impl_(std::make_unique<Impl>(instance, std::move(callbacks))) {}

StageStripWindow::~StageStripWindow() = default;

bool StageStripWindow::Start(const lume::stage_manager::Preferences& preferences) {
    return impl_->Start(preferences);
}

void StageStripWindow::Stop() {
    impl_->Stop();
}

bool StageStripWindow::UpdatePreferences(const lume::stage_manager::Preferences& preferences) {
    return impl_->UpdatePreferences(preferences);
}

void StageStripWindow::UpdateGroups(const std::vector<lume::stage_manager::StageGroup>& sidebarGroups,
                                    const std::vector<std::uint64_t>& activeHandles) {
    impl_->UpdateGroups(sidebarGroups, activeHandles);
}

void StageStripWindow::SetAttentionGroups(const std::map<std::string, std::uint32_t>& groupCounts) {
    impl_->SetAttentionGroups(groupCounts);
}

void StageStripWindow::CaptureBeforeMinimize(const std::vector<std::uint64_t>& handles) {
    impl_->CaptureBeforeMinimize(handles);
}

void StageStripWindow::ShowNotice(const std::wstring& message) {
    impl_->ShowNotice(message);
}

void StageStripWindow::RequestRefresh() {
    if (impl_->hitWindow) {
        PostMessageW(impl_->hitWindow, WindowTracker::ChangeMessage, 0, 0);
    }
}

HWND StageStripWindow::Handle() const noexcept { return impl_->hitWindow; }
bool StageStripWindow::Running() const noexcept { return impl_->running; }
bool StageStripWindow::Visible() const noexcept { return impl_->visible; }
int StageStripWindow::MonitorCount() const noexcept { return impl_->monitorCount; }
const char* StageStripWindow::LivePreviewStatus() const noexcept {
    if (!impl_->running || !impl_->prefs.livePreview || !impl_->liveCapture) return "off";
    return LiveCaptureStatusName(impl_->liveCapture->Status());
}

}  // namespace lume::platform::windows::stage_manager
