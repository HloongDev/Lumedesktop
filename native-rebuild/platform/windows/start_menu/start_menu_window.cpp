#include "platform/windows/start_menu/start_menu_window.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/material/liquid_glass_fallback.h"
#include "platform/windows/material/material_api.h"
#include "platform/windows/material/popup_transition.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/rounded_window_surface.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/window_layer_policy.h"

#include <imm.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace lume::platform::windows::start_menu {
namespace {

constexpr wchar_t kStartMenuClass[] = L"LumeStartMenuWindow";
constexpr float kMenuWidthDip = 660.f;
constexpr float kMenuHeightDip = 500.f;
constexpr float kCornerRadius = 24.f;
constexpr float kPadX = 28.f;
constexpr float kHeaderTop = 20.f;
constexpr float kHeaderHeight = 38.f;
constexpr float kSearchWidth = 446.f;
constexpr float kTabX = kPadX + kSearchWidth + 12.f;
constexpr float kTabWidth = kMenuWidthDip - kPadX - kTabX;

constexpr float kGridTop = 74.f;
constexpr int kGridCols = 6;
constexpr int kGridRows = 3;
constexpr int kPageSize = kGridCols * kGridRows;
constexpr float kTileW = 96.f;
constexpr float kTileH = 102.f;
constexpr float kTileGapX = 5.6f;
constexpr float kTileGapY = 6.f;
constexpr float kIconSize = 48.f;

constexpr float kPagerTop = 402.f;
constexpr float kPagerHeight = 28.f;
constexpr float kFooterTop = 440.f;

constexpr UINT_PTR kTimerContact = 1;
constexpr UINT_PTR kTimerMaterialStart = 2;
constexpr UINT_PTR kTimerCaret = 3;
constexpr UINT_PTR kTimerCloseGuard = 4;
constexpr UINT kMsgDismiss = WM_APP + 0x741;
constexpr UINT kMsgCatalogReady = WM_APP + 0x742;
constexpr UINT kMsgAnimFrame = WM_APP + 0x743;
constexpr ULONGLONG kStartAnchorToggleSuppressMs = 350;
std::atomic<ULONGLONG> gLastStartAnchorDismissTick{0};

enum StartMenuCommand : UINT {
    kCmdFollowDock = 2001,
    kCmdLiquid = 2002,
    kCmdFrosted = 2003,
    kCmdAcrylic = 2004,
    kCmdNone = 2005,
    kCmdRefreshApps = 2010,
    kCmdOpenNativeStart = 2011,
    kCmdTogglePin = 2020,
    kCmdRunAsAdmin = 2021,
    kCmdOpenLocation = 2022,
    kCmdPowerLock = 2030,
    kCmdPowerSleep = 2031,
    kCmdPowerRestart = 2032,
    kCmdPowerShutdown = 2033,
};

SurfaceMaterialMode ToSurfaceMode(ControlCenterWindow::Material m) noexcept {
    switch (m) {
    case ControlCenterWindow::Material::Frosted: return SurfaceMaterialMode::Frosted;
    case ControlCenterWindow::Material::Acrylic: return SurfaceMaterialMode::Acrylic;
    case ControlCenterWindow::Material::None: return SurfaceMaterialMode::None;
    case ControlCenterWindow::Material::Liquid:
    default: return SurfaceMaterialMode::Liquid;
    }
}

ControlCenterWindow::Material FromSurfaceMode(SurfaceMaterialMode m) noexcept {
    switch (m) {
    case SurfaceMaterialMode::Frosted: return ControlCenterWindow::Material::Frosted;
    case SurfaceMaterialMode::Acrylic: return ControlCenterWindow::Material::Acrylic;
    case SurfaceMaterialMode::None: return ControlCenterWindow::Material::None;
    case SurfaceMaterialMode::Liquid:
    default: return ControlCenterWindow::Material::Liquid;
    }
}

void ExecutePowerAction(UINT cmd) {
    switch (cmd) {
    case kCmdPowerLock:
        LockWorkStation();
        break;
    case kCmdPowerSleep: {
        using SuspendFn = BOOLEAN(WINAPI*)(BOOLEAN, BOOLEAN, BOOLEAN);
        if (HMODULE mod = LoadLibraryW(L"powrprof.dll")) {
            if (auto fn = reinterpret_cast<SuspendFn>(GetProcAddress(mod, "SetSuspendState"))) {
                fn(FALSE, FALSE, FALSE);
            }
            FreeLibrary(mod);
        }
        break;
    }
    case kCmdPowerRestart:
        ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/r /t 0", nullptr, SW_HIDE);
        break;
    case kCmdPowerShutdown:
        ShellExecuteW(nullptr, L"open", L"shutdown.exe", L"/s /t 0", nullptr, SW_HIDE);
        break;
    default:
        break;
    }
}

struct SharedCatalogCache {
    std::mutex mutex;
    std::vector<StartMenuAppItem> items;
    bool loaded = false;
    bool loading = false;
};

SharedCatalogCache& CatalogCache() {
    static SharedCatalogCache cache;
    return cache;
}

bool PointInRect(const WidgetRect& r, float x, float y) noexcept {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

}  // namespace

struct StartMenuWindow::Impl : std::enable_shared_from_this<Impl> {
    HWND window = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    POINT anchor{};
    Options options{};
    ControlCenterWindow::Material look = ControlCenterWindow::Material::Liquid;
    bool english = false;
    bool shown = false;
    bool animatingClose = false;
    bool closing = false;
    bool solidFallback = false;
    bool waitingForGlassReady = false;
    bool inContextMenu = false;
    bool caretVisible = true;
    bool searchFocused = true;
    bool showAllApps = false;

    std::wstring query;
    std::wstring imeComp;
    std::vector<StartMenuAppItem> allItems;
    std::vector<StartMenuAppItem> filteredItems;
    int page = 0;
    int hoveredTile = -1;
    int selectedTile = -1;
    int hoveredFooter = -1;  // 0=settings, 1=explorer, 2=power, 3=prev, 4=next, 5=tabPinned, 6=tabAll, 7=clearSearch
    POINT cursor{};
    RECT finalRect{};

    std::unique_ptr<WidgetCanvas> canvas;
    std::unique_ptr<WidgetCanvas> animCanvas;
    LayeredSurface surface;
    LayeredSurface animSurface;
    WidgetMaterialRuntime material;
    WidgetBitmap lastFrame;
    WidgetBitmap animFrame;
    WidgetBitmap inputMask;
    std::shared_ptr<const WidgetBitmap> frozenFrame;
    std::uint32_t contentGeneration = 0;

    PopupTransition transition;
    FrameClock clock;

    struct OutsideState {
        std::atomic<HWND> window{nullptr};
        std::atomic<DWORD> thread{0};
        std::atomic<bool> stopped{false};
        std::atomic<bool> paused{false};
    };
    std::shared_ptr<OutsideState> outside;
    inline static thread_local OutsideState* hookState = nullptr;

    bool UseGlass() const noexcept {
        return (look == ControlCenterWindow::Material::Liquid ||
                look == ControlCenterWindow::Material::Frosted) && !solidFallback;
    }
    unsigned Dpi() const noexcept { return window ? GetDpiForWindow(window) : GetDpiForSystem(); }
    int TotalPages() const noexcept {
        return std::max(1, static_cast<int>((filteredItems.size() + kPageSize - 1) / kPageSize));
    }

    static bool Contains(HWND hwnd, POINT pt) {
        RECT r{};
        return hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) && PtInRect(&r, pt);
    }
    static LRESULT CALLBACK OutsideMouse(int code, WPARAM message, LPARAM data) {
        if (code >= 0 && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN)) {
            const auto pt = reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt;
            if (const auto state = hookState; state && !state->stopped.load() && !state->paused.load()) {
                const auto hwnd = state->window.load();
                if (hwnd && !Contains(hwnd, pt)) PostMessageW(hwnd, kMsgDismiss, 0, 0);
            }
        }
        return CallNextHookEx(nullptr, code, message, data);
    }
    void WatchOutside() {
        if (outside) return;
        auto watcher = std::make_shared<OutsideState>();
        watcher->window = window;
        outside = watcher;
        try {
            std::thread([watcher] {
                MSG msg{};
                PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
                watcher->thread = GetCurrentThreadId();
                if (watcher->stopped) return;
                hookState = watcher.get();
                const auto hook = SetWindowsHookExW(WH_MOUSE_LL, OutsideMouse, GetModuleHandleW(nullptr), 0);
                if (hook) {
                    while (!watcher->stopped && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    UnhookWindowsHookEx(hook);
                }
                hookState = nullptr;
            }).detach();
        } catch (...) {
            outside.reset();
        }
    }
    void StopWatchingOutside() {
        if (const auto watcher = std::exchange(outside, {})) {
            watcher->stopped = true;
            watcher->window = nullptr;
            if (const auto thread = watcher->thread.load()) PostThreadMessageW(thread, WM_QUIT, 0, 0);
        }
    }

    void RequestCatalogLoad(bool forceRefresh) {
        auto& cache = CatalogCache();
        bool shouldLaunch = false;
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            if (!forceRefresh && cache.loaded) {
                allItems = cache.items;
                ApplyFilter();
                return;
            }
            if (!cache.loading) {
                cache.loading = true;
                shouldLaunch = true;
            }
        }
        if (!shouldLaunch) return;

        const bool en = english;
        const HWND targetHwnd = window;
        try {
            std::thread([en, targetHwnd] {
                auto scanned = ScanStartMenuCatalog(en);
                {
                    auto& c = CatalogCache();
                    std::lock_guard<std::mutex> lock(c.mutex);
                    c.items = std::move(scanned);
                    c.loaded = true;
                    c.loading = false;
                }
                if (targetHwnd && IsWindow(targetHwnd)) {
                    PostMessageW(targetHwnd, kMsgCatalogReady, 0, 0);
                }
            }).detach();
        } catch (...) {
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.loading = false;
        }
    }

    void ApplyFilter() {
        const bool pinnedOnly = query.empty() && !showAllApps;
        filteredItems = FilterStartMenuApps(allItems, query, pinnedOnly);
        page = std::clamp(page, 0, TotalPages() - 1);
        hoveredTile = -1;
        selectedTile = filteredItems.empty() ? -1 : 0;
    }

    void SaveCurrentPins() {
        std::vector<std::wstring> ids;
        for (const auto& item : allItems) {
            if (item.pinned) ids.push_back(item.id);
        }
        SavePinnedAppIds(ids);
        auto& cache = CatalogCache();
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.items = allItems;
    }

    void ForceForegroundFocus() {
        if (!window) return;
        const HWND fg = GetForegroundWindow();
        const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        const DWORD myThread = GetCurrentThreadId();
        const bool attached = (fgThread != 0 && fgThread != myThread) &&
                              (AttachThreadInput(fgThread, myThread, TRUE) != FALSE);
        BringWindowToTop(window);
        SetForegroundWindow(window);
        SetFocus(window);
        if (attached) AttachThreadInput(fgThread, myThread, FALSE);
    }

    void UpdateImePosition() {
        if (!window) return;
        HIMC himc = ImmGetContext(window);
        if (!himc) return;
        const float scale = static_cast<float>(Dpi()) / 96.f;
        const WidgetRect sr = SearchRect();
        float textW = 0.f;
        if (canvas) {
            const std::wstring combined = query + imeComp;
            if (!combined.empty()) {
                textW = std::min(sr.width - 78.f, canvas->MeasureText(combined, 13.5f, false));
            }
        }
        COMPOSITIONFORM cf{};
        cf.dwStyle = CFS_POINT;
        cf.ptCurrentPos.x = static_cast<LONG>(std::lround((sr.x + 38.f + textW) * scale));
        cf.ptCurrentPos.y = static_cast<LONG>(std::lround((sr.y + sr.height + 4.f) * scale));
        ImmSetCompositionWindow(himc, &cf);
        CANDIDATEFORM cand{};
        cand.dwIndex = 0;
        cand.dwStyle = CFS_CANDIDATEPOS;
        cand.ptCurrentPos = cf.ptCurrentPos;
        ImmSetCandidateWindow(himc, &cand);
        ImmReleaseContext(window, himc);
    }

    void PasteFromClipboard() {
        if (!window || !OpenClipboard(window)) return;
        if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* text = static_cast<const wchar_t*>(GlobalLock(hData))) {
                for (const wchar_t* p = text; *p && query.size() < 48; ++p) {
                    if (*p >= 0x20 && *p != 0x7F) query.push_back(*p);
                }
                GlobalUnlock(hData);
            }
        }
        CloseClipboard();
        page = 0;
        caretVisible = true;
        ApplyFilter();
        UpdateImePosition();
        Render();
    }
    WidgetRect SearchRect() const noexcept { return {kPadX, kHeaderTop, kSearchWidth, kHeaderHeight}; }
    WidgetRect ClearSearchRect() const noexcept { return {kPadX + kSearchWidth - 32.f, kHeaderTop + 5.f, 28.f, 28.f}; }
    WidgetRect TabContainerRect() const noexcept { return {kTabX, kHeaderTop, kTabWidth, kHeaderHeight}; }
    WidgetRect TabPinnedRect() const noexcept { return {kTabX + 3.f, kHeaderTop + 3.f, (kTabWidth - 6.f) * 0.5f, kHeaderHeight - 6.f}; }
    WidgetRect TabAllRect() const noexcept { return {kTabX + 3.f + (kTabWidth - 6.f) * 0.5f, kHeaderTop + 3.f, (kTabWidth - 6.f) * 0.5f, kHeaderHeight - 6.f}; }

    WidgetRect TileRect(int localIndex) const noexcept {
        const int r = localIndex / kGridCols;
        const int c = localIndex % kGridCols;
        return {kPadX + c * (kTileW + kTileGapX),
                kGridTop + r * (kTileH + kTileGapY),
                kTileW, kTileH};
    }
    WidgetRect PrevPageRect() const noexcept { return {kMenuWidthDip * 0.5f - 82.f, kPagerTop, 32.f, kPagerHeight}; }
    WidgetRect PageLabelRect() const noexcept { return {kMenuWidthDip * 0.5f - 46.f, kPagerTop, 92.f, kPagerHeight}; }
    WidgetRect NextPageRect() const noexcept { return {kMenuWidthDip * 0.5f + 50.f, kPagerTop, 32.f, kPagerHeight}; }
    WidgetRect SettingsBtnRect() const noexcept { return {kPadX, kFooterTop + 13.f, 96.f, 34.f}; }
    WidgetRect ExplorerBtnRect() const noexcept { return {kPadX + 106.f, kFooterTop + 13.f, 134.f, 34.f}; }
    WidgetRect PowerBtnRect() const noexcept { return {kMenuWidthDip - kPadX - 96.f, kFooterTop + 13.f, 96.f, 34.f}; }

    void Place() {
        if (!window) return;
        const int dpi = static_cast<int>(Dpi());
        const LONG wPx = MulDiv(static_cast<int>(std::lround(kMenuWidthDip)), dpi, 96);
        const LONG hPx = MulDiv(static_cast<int>(std::lround(kMenuHeightDip)), dpi, 96);
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        RECT work = monitor.rcWork;
        const LONG margin = MulDiv(10, dpi, 96);
        InflateRect(&work, -margin, -margin);

        LONG left = anchor.x - wPx / 2;
        LONG top = anchor.y - hPx;
        switch (options.edge) {
        case dock::Edge::Top:
            left = anchor.x - wPx / 2;
            top = anchor.y;
            break;
        case dock::Edge::Left:
            left = anchor.x;
            top = anchor.y - hPx / 2;
            break;
        case dock::Edge::Right:
            left = anchor.x - wPx;
            top = anchor.y - hPx / 2;
            break;
        case dock::Edge::Bottom:
        default:
            left = anchor.x - wPx / 2;
            top = anchor.y - hPx;
            break;
        }
        left = std::clamp<LONG>(left, work.left, std::max<LONG>(work.left, work.right - wPx));
        top = std::clamp<LONG>(top, work.top, std::max<LONG>(work.top, work.bottom - hPx));
        finalRect = {left, top, left + wPx, top + hPx};
        SetWindowPos(window, HWND_TOPMOST, left, top, wPx, hPx, SWP_NOACTIVATE);
    }

    void ApplyMaterialMode(ControlCenterWindow::Material nextLook) {
        if (look == nextLook && !solidFallback) return;
        look = nextLook;
        solidFallback = false;
        inputMask = {};
        if (!window || !shown || closing || animatingClose) return;
        if (!UseGlass()) {
            KillTimer(window, kTimerContact);
            KillTimer(window, kTimerMaterialStart);
            material.Detach();
        }
        Render();
        if (UseGlass()) {
            SetTimer(window, kTimerContact, 33, nullptr);
            if (!SetTimer(window, kTimerMaterialStart, 1200, nullptr)) Fallback();
            else CheckMaterial();
        }
    }

    bool UpdateMaterial() {
        if (!window || closing || (!shown && !animatingClose) || !UseGlass() || lastFrame.pixels.empty()) return false;
        LumeMaterialParameters params{};
        params.size = sizeof(params);
        params.owner = window;
        params.frosted = look == ControlCenterWindow::Material::Frosted;
        params.opticalProfile = look == ControlCenterWindow::Material::Frosted ? 1u : 3u;
        params.studioScope = lume::platform::windows::glass_scope::Dock;
        params.lightForeground = 1;
        params.cornerRadius = kCornerRadius;
        params.contentEnabled = 1;
        params.contentWidth = kMenuWidthDip;
        params.contentHeight = kMenuHeightDip;
        params.contentPixels = lastFrame.pixels.data();
        params.contentPixelWidth = lastFrame.width;
        params.contentPixelHeight = lastFrame.height;
        params.contentGeneration = contentGeneration;
        if (waitingForGlassReady && !animatingClose) {
            transition.ApplyHoldStartToMaterial(params);
        } else {
            transition.ApplyToMaterial(params);
        }
        MaterialContact(window, kMenuWidthDip, kMenuHeightDip, Dpi(), params.contactX, params.contactY);
        params.reducedMotion = PopupTransition::SystemReducedMotion() ? 1u : 0u;
        return material.State() == WidgetMaterialState::Detached ? material.Attach(params) : material.Update(params);
    }

    std::wstring Ellipsize(const std::wstring& text, float maxW, float fontSize) const {
        if (!canvas || canvas->MeasureText(text, fontSize, false) <= maxW) return text;
        const std::wstring ell = L"…";
        std::size_t lo = 0, hi = text.size();
        while (lo < hi) {
            const auto mid = (lo + hi + 1) / 2;
            if (canvas->MeasureText(text.substr(0, mid) + ell, fontSize, false) <= maxW) lo = mid;
            else hi = mid - 1;
        }
        if (lo > 0 && text[lo - 1] >= 0xD800 && text[lo - 1] <= 0xDBFF) --lo;
        return text.substr(0, lo) + ell;
    }

    void DrawLabel(const std::wstring& text, WidgetRect r, float size, float alpha, bool bold = false,
                   WidgetTextAlign align = WidgetTextAlign::Left) {
        if (UseGlass() && look == ControlCenterWindow::Material::Liquid) {
            WidgetRect shadow = r;
            shadow.y += 1.f;
            canvas->Text(text, shadow, size, 0x000000, alpha * 0.52f, bold, align);
        }
        canvas->Text(text, r, size, 0xFFFFFF, alpha, bold, align);
    }

    void DrawSearchIcon(float cx, float cy, float alpha) {
        canvas->AnnularSector(cx, cy, 4.4f, 6.0f, 0.f, 360.f, 0xFFFFFF, alpha);
        canvas->Line(cx + 4.3f, cy + 4.3f, cx + 8.0f, cy + 8.0f, 0xFFFFFF, alpha, 1.6f);
    }

    void DrawGearIcon(float cx, float cy, float alpha) {
        canvas->AnnularSector(cx, cy, 4.2f, 5.8f, 0.f, 360.f, 0xFFFFFF, alpha);
        canvas->AnnularSector(cx, cy, 1.4f, 2.5f, 0.f, 360.f, 0xFFFFFF, alpha);
        for (int i = 0; i < 8; ++i) {
            const float a = static_cast<float>(i) * 3.14159265f / 4.f;
            canvas->Line(cx + 5.4f * std::cos(a), cy + 5.4f * std::sin(a),
                         cx + 7.5f * std::cos(a), cy + 7.5f * std::sin(a),
                         0xFFFFFF, alpha, 2.0f);
        }
    }

    void DrawFolderIcon(float x, float y, float alpha) {
        // Minimal crisp folder outline
        canvas->Rounded({x, y + 2.f, 7.f, 3.f}, 1.2f, 0xFFFFFF, alpha * 0.85f);
        canvas->Rounded({x, y + 4.f, 14.f, 10.f}, 2.4f, 0xFFFFFF, alpha * 0.22f);
        canvas->Line(x + 1.5f, y + 4.5f, x + 12.5f, y + 4.5f, 0xFFFFFF, alpha, 1.4f);
        canvas->Line(x + 1.5f, y + 13.5f, x + 12.5f, y + 13.5f, 0xFFFFFF, alpha, 1.4f);
        canvas->Line(x + 1.f, y + 5.f, x + 1.f, y + 13.f, 0xFFFFFF, alpha, 1.4f);
        canvas->Line(x + 13.f, y + 5.f, x + 13.f, y + 13.f, 0xFFFFFF, alpha, 1.4f);
    }

    void DrawPowerIcon(float cx, float cy, float alpha) {
        canvas->AnnularSector(cx, cy, 4.8f, 6.4f, 35.f, 290.f, 0xFFFFFF, alpha);
        canvas->Line(cx, cy - 7.5f, cx, cy - 1.5f, 0xFFFFFF, alpha, 1.8f);
    }

    bool ComposeNonGlassFrame(const PopupTransitionSample& s) {
        if (!window || lastFrame.pixels.empty()) return false;
        const BYTE alphaByte = static_cast<BYTE>(std::clamp(std::lround(s.opacity * 255.f), 0L, 255L));
        const bool identity = std::abs(s.spreadX - 1.f) < 0.002f && std::abs(s.spreadY - 1.f) < 0.002f &&
                              std::abs(s.offsetX) < 0.25f && std::abs(s.offsetY) < 0.25f;
        if (identity) {
            return surface.Present(window, lastFrame, nullptr, alphaByte);
        }
        if (!frozenFrame) frozenFrame = std::make_shared<const WidgetBitmap>(lastFrame);
        if (!animCanvas) animCanvas = std::make_unique<WidgetCanvas>();
        const unsigned dpi = Dpi();
        if (!animCanvas->Begin(kMenuWidthDip, kMenuHeightDip, dpi)) return false;
        const float drawW = kMenuWidthDip * s.scale;
        const float drawH = kMenuHeightDip * s.scale;
        const float drawX = (kMenuWidthDip - drawW) * 0.5f + s.offsetX;
        const float drawY = (kMenuHeightDip - drawH) * 0.5f + s.offsetY;
        animCanvas->ImageFrame(frozenFrame, {drawX, drawY, drawW, drawH}, 1.f, true);
        if (!animCanvas->Finish(animFrame)) return false;
        return animSurface.Present(window, animFrame, nullptr, alphaByte);
    }

    bool Render() {
        if (!window || closing || !shown || !canvas) return false;
        const unsigned dpi = Dpi();
        if (!canvas->Begin(kMenuWidthDip, kMenuHeightDip, dpi)) return false;

        // 1. Background surface
        if (look == ControlCenterWindow::Material::Acrylic) {
            PaintAcrylic(*canvas, window, glass_scope::Dock, {0, 0, kMenuWidthDip, kMenuHeightDip}, kCornerRadius);
        } else if ((look == ControlCenterWindow::Material::Liquid || look == ControlCenterWindow::Material::Frosted) && solidFallback) {
            DrawLiquidGlassFallback(*canvas, window, glass_scope::Dock, {0, 0, kMenuWidthDip, kMenuHeightDip},
                                    kCornerRadius, true, nullptr, dpi);
        } else if (look == ControlCenterWindow::Material::None) {
            canvas->Rounded({0, 0, kMenuWidthDip, kMenuHeightDip}, kCornerRadius, 0x16181E, 0.90f);
        } else {
            canvas->Rounded({0, 0, kMenuWidthDip, kMenuHeightDip}, kCornerRadius, 0x000000, 0.004f);
        }

        // 2. Top Search Pill
        const WidgetRect sr = SearchRect();
        const bool isLiquid = UseGlass() && look == ControlCenterWindow::Material::Liquid;
        if (searchFocused) {
            // Subtle crisp focus halo around the search pill
            canvas->Rounded({sr.x - 1.f, sr.y - 1.f, sr.width + 2.f, sr.height + 2.f},
                            (sr.height + 2.f) * 0.5f, 0xFFFFFF, 0.24f);
        }
        canvas->Rounded(sr, sr.height * 0.5f, isLiquid ? 0x121418 : 0xFFFFFF,
                        isLiquid ? (searchFocused ? 0.42f : 0.34f) : (searchFocused ? 0.15f : 0.11f));
        canvas->Rounded({sr.x + 1.f, sr.y + 1.f, sr.width - 2.f, sr.height - 2.f},
                        (sr.height - 2.f) * 0.5f, 0xFFFFFF, searchFocused ? 0.08f : 0.04f);
        DrawSearchIcon(sr.x + 20.f, sr.y + sr.height * 0.5f - 0.5f, searchFocused ? 0.92f : 0.75f);

        const std::wstring displayInput = query + imeComp;
        const WidgetRect textRect{sr.x + 38.f, sr.y + 9.f, sr.width - (displayInput.empty() ? 52.f : 74.f), 20.f};
        if (displayInput.empty()) {
            if (searchFocused && caretVisible) {
                canvas->Line(textRect.x, sr.y + 10.f, textRect.x, sr.y + sr.height - 10.f, 0xFFFFFF, 0.94f, 1.5f);
            }
            const std::wstring placeholder = english ? L"Search apps..." : L"搜索应用...";
            DrawLabel(placeholder, {textRect.x + (searchFocused ? 4.f : 0.f), textRect.y, textRect.width - 4.f, textRect.height},
                      13.5f, searchFocused ? 0.62f : 0.52f);
        } else {
            const std::wstring shownQuery = Ellipsize(displayInput, textRect.width - 4.f, 13.5f);
            DrawLabel(shownQuery, textRect, 13.5f, 0.96f);
            const float totalW = canvas->MeasureText(shownQuery, 13.5f, false);
            if (!imeComp.empty()) {
                const float baseW = canvas->MeasureText(query, 13.5f, false);
                const float uStart = textRect.x + std::min(baseW, textRect.width);
                const float uEnd = textRect.x + std::min(totalW, textRect.width);
                if (uEnd > uStart) {
                    canvas->Line(uStart, sr.y + sr.height - 8.f, uEnd, sr.y + sr.height - 8.f, 0xFFFFFF, 0.78f, 1.2f);
                }
            }
            if (searchFocused && caretVisible) {
                const float caretX = std::min(textRect.x + totalW + 2.f, textRect.x + textRect.width);
                canvas->Line(caretX, sr.y + 10.f, caretX, sr.y + sr.height - 10.f, 0xFFFFFF, 0.94f, 1.5f);
            }
            // Clear '×' button
            const WidgetRect cr = ClearSearchRect();
            if (hoveredFooter == 7) {
                canvas->Rounded(cr, cr.height * 0.5f, 0xFFFFFF, 0.16f);
            }
            const float cx = cr.x + cr.width * 0.5f;
            const float cy = cr.y + cr.height * 0.5f;
            canvas->Line(cx - 4.f, cy - 4.f, cx + 4.f, cy + 4.f, 0xFFFFFF, 0.78f, 1.5f);
            canvas->Line(cx + 4.f, cy - 4.f, cx - 4.f, cy + 4.f, 0xFFFFFF, 0.78f, 1.5f);
        }

        // 3. Top Segmented Toggle (Pinned / All)
        const WidgetRect tabBox = TabContainerRect();
        canvas->Rounded(tabBox, tabBox.height * 0.5f, isLiquid ? 0x121418 : 0xFFFFFF, isLiquid ? 0.34f : 0.10f);
        const WidgetRect tabPin = TabPinnedRect();
        const WidgetRect tabAll = TabAllRect();
        const bool searching = !query.empty();
        const bool activeAll = showAllApps || searching;
        canvas->Rounded(activeAll ? tabAll : tabPin, (tabPin.height) * 0.5f, 0xFFFFFF, 0.19f);
        if (hoveredFooter == 5 && activeAll) canvas->Rounded(tabPin, tabPin.height * 0.5f, 0xFFFFFF, 0.08f);
        if (hoveredFooter == 6 && !activeAll) canvas->Rounded(tabAll, tabAll.height * 0.5f, 0xFFFFFF, 0.08f);
        DrawLabel(english ? L"Pinned" : L"已固定", {tabPin.x, tabPin.y + 7.f, tabPin.width, 18.f},
                  12.f, activeAll ? 0.65f : 0.96f, !activeAll, WidgetTextAlign::Center);
        DrawLabel(english ? L"All" : L"全部", {tabAll.x, tabAll.y + 7.f, tabAll.width, 18.f},
                  12.f, activeAll ? 0.96f : 0.65f, activeAll, WidgetTextAlign::Center);

        // 4. App Grid (6 x 3)
        if (filteredItems.empty()) {
            const std::wstring emptyText = allItems.empty()
                ? (english ? L"Loading apps..." : L"正在加载应用...")
                : (english ? L"No matching apps" : L"未找到匹配应用");
            DrawLabel(emptyText, {kPadX, kGridTop + 130.f, kMenuWidthDip - kPadX * 2.f, 26.f},
                      14.f, 0.62f, false, WidgetTextAlign::Center);
        } else {
            const std::size_t start = static_cast<std::size_t>(page) * kPageSize;
            const std::size_t end = std::min(filteredItems.size(), start + kPageSize);
            for (std::size_t i = start; i < end; ++i) {
                const int local = static_cast<int>(i - start);
                const WidgetRect tile = TileRect(local);
                const bool hovered = local == hoveredTile;
                const bool selected = local == selectedTile && !query.empty();
                if (hovered || selected) {
                    canvas->Rounded(tile, 16.f, 0xFFFFFF, hovered ? 0.15f : 0.10f);
                }

                const auto& item = filteredItems[i];
                const float iconLift = hovered ? -2.f : 0.f;
                const WidgetRect iconRect{
                    tile.x + (tile.width - kIconSize) * 0.5f,
                    tile.y + 14.f + iconLift,
                    kIconSize,
                    kIconSize};
                if (item.icon) {
                    canvas->ImageBitmap(item.icon, iconRect, 1.f);
                } else {
                    canvas->Rounded(iconRect, 12.f, 0xFFFFFF, 0.16f);
                }

                // Subtle pin indicator dot in "All" mode
                if (activeAll && item.pinned) {
                    canvas->Ellipse({tile.x + tile.width - 14.f, tile.y + 10.f, 5.f, 5.f}, 0xFFFFFF, 0.55f);
                }

                const std::wstring label = Ellipsize(item.name, tile.width - 10.f, 12.f);
                DrawLabel(label, {tile.x + 4.f, tile.y + 68.f, tile.width - 8.f, 22.f},
                          12.f, 0.94f, false, WidgetTextAlign::Center);
            }
        }

        // 5. Launchpad-style Pagination Row (< 1 / N >)
        const int pages = TotalPages();
        if (pages > 1) {
            const auto drawChevron = [&](WidgetRect r, bool left, bool enabled, bool hov) {
                const float cx = r.x + r.width * 0.5f;
                const float cy = r.y + r.height * 0.5f;
                const float d = left ? 4.f : -4.f;
                const float a = !enabled ? 0.22f : (hov ? 1.f : 0.72f);
                if (enabled && hov) canvas->Rounded(r, r.height * 0.5f, 0xFFFFFF, 0.12f);
                canvas->Line(cx + d, cy - 6.f, cx - d, cy, 0xFFFFFF, a, 1.6f);
                canvas->Line(cx - d, cy, cx + d, cy + 6.f, 0xFFFFFF, a, 1.6f);
            };
            drawChevron(PrevPageRect(), true, page > 0, hoveredFooter == 3);
            drawChevron(NextPageRect(), false, page + 1 < pages, hoveredFooter == 4);
            const std::wstring pageText = std::to_wstring(page + 1) + L" / " + std::to_wstring(pages);
            DrawLabel(pageText, {PageLabelRect().x, PageLabelRect().y + 5.f, PageLabelRect().width, 18.f},
                      12.5f, 0.80f, false, WidgetTextAlign::Center);
        }

        // 6. Iconified Footer Bar
        canvas->Line(kPadX, kFooterTop, kMenuWidthDip - kPadX, kFooterTop, 0xFFFFFF, 0.13f, 1.f);

        const auto drawFooterPill = [&](WidgetRect r, const std::wstring& label, int id, int iconKind) {
            const bool hov = hoveredFooter == id;
            canvas->Rounded(r, r.height * 0.5f,
                            isLiquid ? (hov ? 0xFFFFFF : 0x121418) : 0xFFFFFF,
                            isLiquid ? (hov ? 0.22f : 0.30f) : (hov ? 0.17f : 0.08f));
            const float iconCenterY = r.y + r.height * 0.5f;
            if (iconKind == 0) DrawGearIcon(r.x + 20.f, iconCenterY, hov ? 0.98f : 0.85f);
            else if (iconKind == 1) DrawFolderIcon(r.x + 14.f, iconCenterY - 7.f, hov ? 0.98f : 0.85f);
            else if (iconKind == 2) DrawPowerIcon(r.x + 20.f, iconCenterY, hov ? 0.98f : 0.85f);
            DrawLabel(label, {r.x + 34.f, r.y + 8.f, r.width - 42.f, 18.f}, 12.5f, hov ? 0.98f : 0.88f);
        };
        drawFooterPill(SettingsBtnRect(), english ? L"Settings" : L"设置", 0, 0);
        drawFooterPill(ExplorerBtnRect(), english ? L"Explorer" : L"文件管理器", 1, 1);
        drawFooterPill(PowerBtnRect(), english ? L"Power" : L"电源", 2, 2);

        WidgetBitmap bmp;
        if (!canvas->Finish(bmp)) return false;
        lastFrame = std::move(bmp);
        frozenFrame.reset();

        if (UseGlass()) {
            if (inputMask.width != lastFrame.width || inputMask.height != lastFrame.height) {
                inputMask.width = lastFrame.width;
                inputMask.height = lastFrame.height;
                inputMask.pixels.resize(lastFrame.pixels.size());
                for (std::size_t i = 0; i < lastFrame.pixels.size(); ++i) {
                    inputMask.pixels[i] = (lastFrame.pixels[i] >> 24) ? 0x01000000u : 0u;
                }
            }
            if (!surface.Present(window, inputMask)) return false;
            if (++contentGeneration == 0) ++contentGeneration;
            if (!UpdateMaterial()) return Fallback();
            return true;
        }
        return ComposeNonGlassFrame(transition.SampleNow());
    }

    void OnAnimFrame() {
        clock.Consumed();
        if (!window || closing) {
            clock.Pause();
            return;
        }
        const auto sample = transition.SampleNow();
        if (!UseGlass()) {
            ComposeNonGlassFrame(sample);
        }
        if (sample.finished) {
            clock.Pause();
            if (animatingClose) {
                FinishClose();
            } else if (UseGlass() && shown) {
                UpdateMaterial();  // Clear timeline once settled at rest.
            }
        }
    }

    bool Fallback() {
        if (!UseGlass()) return false;
        solidFallback = true;
        KillTimer(window, kTimerContact);
        KillTimer(window, kTimerMaterialStart);
        material.Detach();
        return Render();
    }

    void CheckMaterial(bool expired = false) {
        if (!shown || !UseGlass()) return;
        const auto status = material.Status();
        const bool ready = status.frameReady && status.frames;
        if (status.failed || (expired && !ready)) {
            waitingForGlassReady = false;
            Fallback();
        } else if (ready) {
            KillTimer(window, kTimerMaterialStart);
            if (waitingForGlassReady) {
                waitingForGlassReady = false;
                if (transition.Active()) {
                    transition.RebaseStartNow();
                    UpdateMaterial();
                    clock.Start(window, kMsgAnimFrame);
                } else {
                    UpdateMaterial();
                }
            }
        }
    }

    int HitTile(float x, float y) const noexcept {
        const std::size_t start = static_cast<std::size_t>(page) * kPageSize;
        const std::size_t end = std::min(filteredItems.size(), start + kPageSize);
        for (std::size_t i = start; i < end; ++i) {
            const int local = static_cast<int>(i - start);
            if (PointInRect(TileRect(local), x, y)) return local;
        }
        return -1;
    }

    int HitFooter(float x, float y) const noexcept {
        if (PointInRect(SettingsBtnRect(), x, y)) return 0;
        if (PointInRect(ExplorerBtnRect(), x, y)) return 1;
        if (PointInRect(PowerBtnRect(), x, y)) return 2;
        if (TotalPages() > 1 && PointInRect(PrevPageRect(), x, y)) return 3;
        if (TotalPages() > 1 && PointInRect(NextPageRect(), x, y)) return 4;
        if (PointInRect(TabPinnedRect(), x, y)) return 5;
        if (PointInRect(TabAllRect(), x, y)) return 6;
        if (!query.empty() && PointInRect(ClearSearchRect(), x, y)) return 7;
        return -1;
    }

    void DismissFromOutside() {
        POINT pt{};
        const bool overAnchor = !IsRectEmpty(&options.toggleAnchorRect) &&
                                GetCursorPos(&pt) && PtInRect(&options.toggleAnchorRect, pt);
        gLastStartAnchorDismissTick.store(overAnchor ? GetTickCount64() : 0);
        BeginDismiss();
    }

    void RestoreFocusOrDismissAfterMenu() {
        if (!shown || closing) return;
        POINT cursorPt{};
        const bool insidePopup = GetCursorPos(&cursorPt) && Contains(window, cursorPt);
        if (GetForegroundWindow() != window && !insidePopup) {
            DismissFromOutside();
        } else {
            ForceForegroundFocus();
        }
    }

    void ShowPowerMenu(POINT screenPt) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kCmdPowerLock, english ? L"Lock" : L"锁定");
        AppendMenuW(menu, MF_STRING, kCmdPowerSleep, english ? L"Sleep" : L"睡眠");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdPowerRestart, english ? L"Restart" : L"重启");
        AppendMenuW(menu, MF_STRING, kCmdPowerShutdown, english ? L"Shut down" : L"关机");

        inContextMenu = true;
        if (outside) outside->paused = true;
        SetForegroundWindow(window);
        const UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN,
                                          screenPt.x, screenPt.y, window, nullptr);
        DestroyMenu(menu);
        inContextMenu = false;
        if (outside) outside->paused = false;

        if (cmd >= kCmdPowerLock && cmd <= kCmdPowerShutdown) {
            FinishClose();
            ExecutePowerAction(cmd);
        } else {
            RestoreFocusOrDismissAfterMenu();
        }
    }

    void ShowTileMenu(int localIndex, POINT screenPt) {
        const std::size_t idx = static_cast<std::size_t>(page) * kPageSize + static_cast<std::size_t>(localIndex);
        if (idx >= filteredItems.size()) return;
        const auto item = filteredItems[idx];

        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, kCmdTogglePin,
                    item.pinned ? (english ? L"Unpin from Start" : L"从开始菜单取消固定")
                                : (english ? L"Pin to Start" : L"固定到开始菜单"));
        AppendMenuW(menu, MF_STRING, kCmdRunAsAdmin, english ? L"Run as administrator" : L"以管理员身份运行");
        if (!item.systemBuiltin && !item.isAppsFolder) {
            AppendMenuW(menu, MF_STRING, kCmdOpenLocation, english ? L"Open file location" : L"打开文件位置");
        }

        inContextMenu = true;
        if (outside) outside->paused = true;
        SetForegroundWindow(window);
        const UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                          screenPt.x, screenPt.y, window, nullptr);
        DestroyMenu(menu);
        inContextMenu = false;
        if (outside) outside->paused = false;

        if (cmd == kCmdTogglePin) {
            for (auto& candidate : allItems) {
                if (candidate.id == item.id) {
                    candidate.pinned = !candidate.pinned;
                    break;
                }
            }
            SaveCurrentPins();
            ApplyFilter();
            Render();
            ForceForegroundFocus();
        } else if (cmd == kCmdRunAsAdmin) {
            BeginDismiss();
            LaunchStartMenuApp(item, true);
        } else if (cmd == kCmdOpenLocation) {
            BeginDismiss();
            RevealStartMenuAppLocation(item);
        } else {
            RestoreFocusOrDismissAfterMenu();
        }
    }

    void ShowMaterialMenu(POINT screenPt) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const auto prefs = LoadSurfaceMaterialPrefs();
        const auto choice = prefs.startMenu;
        auto addItem = [&](UINT id, const wchar_t* label, bool checked) {
            AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, label);
        };
        addItem(kCmdFollowDock, english ? L"Follow Dock Material" : L"跟随 Dock 材质", choice == SurfaceMaterialChoice::FollowDock);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        addItem(kCmdLiquid, english ? L"Liquid Glass" : L"液态玻璃", choice == SurfaceMaterialChoice::Liquid);
        addItem(kCmdFrosted, english ? L"Frosted Glass" : L"磨砂玻璃", choice == SurfaceMaterialChoice::Frosted);
        addItem(kCmdAcrylic, english ? L"Acrylic" : L"亚克力", choice == SurfaceMaterialChoice::Acrylic);
        addItem(kCmdNone, english ? L"No Material" : L"无材质", choice == SurfaceMaterialChoice::None);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdRefreshApps, english ? L"Refresh Apps" : L"刷新应用列表");
        if (options.onOpenNativeStart) {
            AppendMenuW(menu, MF_STRING, kCmdOpenNativeStart, english ? L"Open Windows Start Menu" : L"打开系统原生开始菜单");
        }

        inContextMenu = true;
        if (outside) outside->paused = true;
        SetForegroundWindow(window);
        const UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                          screenPt.x, screenPt.y, window, nullptr);
        DestroyMenu(menu);
        inContextMenu = false;
        if (outside) outside->paused = false;

        if (cmd == 0) {
            RestoreFocusOrDismissAfterMenu();
            return;
        }
        if (cmd == kCmdRefreshApps) {
            RequestCatalogLoad(true);
            return;
        }
        if (cmd == kCmdOpenNativeStart) {
            auto cb = options.onOpenNativeStart;
            FinishClose();
            if (cb) cb();
            return;
        }

        SurfaceMaterialChoice nextChoice = choice;
        switch (cmd) {
        case kCmdFollowDock: nextChoice = SurfaceMaterialChoice::FollowDock; break;
        case kCmdLiquid: nextChoice = SurfaceMaterialChoice::Liquid; break;
        case kCmdFrosted: nextChoice = SurfaceMaterialChoice::Frosted; break;
        case kCmdAcrylic: nextChoice = SurfaceMaterialChoice::Acrylic; break;
        case kCmdNone: nextChoice = SurfaceMaterialChoice::None; break;
        default: return;
        }
        options.materialChoice = nextChoice;
        auto updated = prefs;
        updated.startMenu = nextChoice;
        SaveSurfaceMaterialPrefs(updated);
        const auto resolved = ResolveSurfaceMaterial(nextChoice, ToSurfaceMode(options.dockMaterial));
        ApplyMaterialMode(FromSurfaceMode(resolved));
        if (options.onMaterialChanged) options.onMaterialChanged(nextChoice);
    }

    void LaunchSelectedOrHovered(int localIndex) {
        if (localIndex < 0) return;
        const std::size_t idx = static_cast<std::size_t>(page) * kPageSize + static_cast<std::size_t>(localIndex);
        if (idx >= filteredItems.size()) return;
        const auto item = filteredItems[idx];
        BeginDismiss();
        LaunchStartMenuApp(item, false);
    }

    void BeginDismiss() {
        if (!window || closing || (!shown && !animatingClose)) return;
        if (animatingClose) return;
        const bool reduced = PopupTransition::SystemReducedMotion();
        if (reduced || lastFrame.pixels.empty()) {
            FinishClose();
            return;
        }
        shown = false;
        animatingClose = true;
        StopWatchingOutside();
        KillTimer(window, kTimerContact);
        KillTimer(window, kTimerMaterialStart);
        KillTimer(window, kTimerCaret);
        transition.BeginClose(PopupMotionPreset::StartMenu, options.edge,
                              kMenuWidthDip, kMenuHeightDip, kCornerRadius, false);
        if (UseGlass()) {
            // Make foreground pass-through while glass plays the closing timeline.
            surface.Compose(window, {finalRect.left, finalRect.top},
                            {finalRect.right - finalRect.left, finalRect.bottom - finalRect.top}, {}, 1);
            UpdateMaterial();
        }
        SetTimer(window, kTimerCloseGuard, 550, nullptr);
        clock.Start(window, kMsgAnimFrame);
    }

    void FinishClose() {
        if (!window || closing) return;
        shown = false;
        animatingClose = false;
        waitingForGlassReady = false;
        inContextMenu = false;
        clock.Pause();
        transition.Reset();
        StopWatchingOutside();
        ShowWindow(window, SW_HIDE);
        KillTimer(window, kTimerContact);
        KillTimer(window, kTimerMaterialStart);
        KillTimer(window, kTimerCaret);
        KillTimer(window, kTimerCloseGuard);
        material.Detach();
        ForgetAcrylicWindow(window);
        canvas.reset();
        animCanvas.reset();
        surface.Release();
        animSurface.Release();
        lastFrame = {};
        animFrame = {};
        frozenFrame.reset();
        inputMask = {};
        hoveredTile = -1;
        selectedTile = -1;
        hoveredFooter = -1;
        query.clear();
        imeComp.clear();
        searchFocused = false;
        page = 0;
    }

    bool Show() {
        if (!window || closing) return false;
        clock.Pause();
        animatingClose = false;
        shown = true;
        solidFallback = false;
        inContextMenu = false;
        caretVisible = true;
        searchFocused = true;
        hoveredTile = -1;
        hoveredFooter = -1;
        query.clear();
        imeComp.clear();
        page = 0;

        const auto prefs = LoadSurfaceMaterialPrefs();
        look = FromSurfaceMode(ResolveSurfaceMaterial(prefs.startMenu, ToSurfaceMode(options.dockMaterial)));

        RequestCatalogLoad(false);
        ApplyFilter();

        canvas = std::make_unique<WidgetCanvas>();
        Place();

        const bool reduced = PopupTransition::SystemReducedMotion();
        transition.BeginOpen(PopupMotionPreset::StartMenu, options.edge,
                             kMenuWidthDip, kMenuHeightDip, kCornerRadius, reduced);
        waitingForGlassReady = UseGlass() && transition.Active() && material.State() != WidgetMaterialState::Ready;
        if (!Render()) {
            FinishClose();
            return false;
        }
        ShowWindow(window, SW_SHOW);
        ForceForegroundFocus();
        UpdateImePosition();
        WatchOutside();
        SetTimer(window, kTimerCaret, 530, nullptr);
        if (transition.Active() && !waitingForGlassReady) {
            clock.Start(window, kMsgAnimFrame);
        }
        if (UseGlass()) {
            SetTimer(window, kTimerContact, 33, nullptr);
            if (!SetTimer(window, kTimerMaterialStart, 1200, nullptr)) Fallback();
            else CheckMaterial();
        }
        return true;
    }

    void Destroy() {
        auto keep = shared_from_this();
        if (closing) return;
        FinishClose();
        closing = true;
        const auto old = window;
        window = nullptr;
        material.Detach();
        if (old) {
            ForgetAcrylicWindow(old);
            SetWindowLongPtrW(old, GWLP_USERDATA, 0);
            DestroyWindow(old);
        }
    }

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto* raw = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            raw = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            raw->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(raw));
        }
        if (!raw) return DefWindowProcW(hwnd, message, wp, lp);
        const auto self = raw->shared_from_this();
        const auto toDip = [&](LPARAM l) -> std::pair<float, float> {
            const float scale = 96.f / static_cast<float>(self->Dpi());
            return {static_cast<float>(GET_X_LPARAM(l)) * scale,
                    static_cast<float>(GET_Y_LPARAM(l)) * scale};
        };

        switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            self->Render();
            return 0;
        }
        case kMsgAnimFrame:
            self->OnAnimFrame();
            return 0;
        case kMsgCatalogReady: {
            {
                auto& c = CatalogCache();
                std::lock_guard<std::mutex> lock(c.mutex);
                self->allItems = c.items;
            }
            self->ApplyFilter();
            if (self->shown) self->Render();
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!self->shown) return 0;
            const auto [x, y] = toDip(lp);
            const int tile = self->HitTile(x, y);
            const int footer = self->HitFooter(x, y);
            const bool overSearch = PointInRect(self->SearchRect(), x, y) && footer != 7;
            SetCursor(LoadCursorW(nullptr, overSearch ? IDC_IBEAM : ((tile >= 0 || footer >= 0) ? IDC_HAND : IDC_ARROW)));
            if (tile != self->hoveredTile || footer != self->hoveredFooter) {
                self->hoveredTile = tile;
                self->hoveredFooter = footer;
                self->Render();
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_SETCURSOR:
            if (self->shown && LOWORD(lp) == HTCLIENT) {
                POINT pt{};
                if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                    const float scale = 96.f / static_cast<float>(self->Dpi());
                    const float x = static_cast<float>(pt.x) * scale;
                    const float y = static_cast<float>(pt.y) * scale;
                    const int tile = self->HitTile(x, y);
                    const int footer = self->HitFooter(x, y);
                    const bool overSearch = PointInRect(self->SearchRect(), x, y) && footer != 7;
                    SetCursor(LoadCursorW(nullptr, overSearch ? IDC_IBEAM : ((tile >= 0 || footer >= 0) ? IDC_HAND : IDC_ARROW)));
                    return TRUE;
                }
            }
            return DefWindowProcW(hwnd, message, wp, lp);
        case WM_LBUTTONDOWN: {
            if (!self->shown) return 0;
            const auto [x, y] = toDip(lp);
            if (PointInRect(self->SearchRect(), x, y)) {
                self->searchFocused = true;
                self->caretVisible = true;
                self->ForceForegroundFocus();
                self->UpdateImePosition();
                self->Render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->shown && (self->hoveredTile != -1 || self->hoveredFooter != -1)) {
                self->hoveredTile = -1;
                self->hoveredFooter = -1;
                self->Render();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (!self->shown) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            const int pages = self->TotalPages();
            if (pages > 1) {
                const int next = std::clamp(self->page + (delta < 0 ? 1 : -1), 0, pages - 1);
                if (next != self->page) {
                    self->page = next;
                    self->hoveredTile = -1;
                    self->selectedTile = 0;
                    self->Render();
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (!self->shown) return 0;
            const auto [x, y] = toDip(lp);
            const int tile = self->HitTile(x, y);
            if (tile >= 0) {
                self->LaunchSelectedOrHovered(tile);
                return 0;
            }
            const int footer = self->HitFooter(x, y);
            if (footer == 0) {
                self->BeginDismiss();
                ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (footer == 1) {
                self->BeginDismiss();
                ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
            } else if (footer == 2) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(hwnd, &pt);
                self->ShowPowerMenu(pt);
            } else if (footer == 3 && self->page > 0) {
                --self->page;
                self->hoveredTile = -1;
                self->selectedTile = 0;
                self->Render();
            } else if (footer == 4 && self->page + 1 < self->TotalPages()) {
                ++self->page;
                self->hoveredTile = -1;
                self->selectedTile = 0;
                self->Render();
            } else if (footer == 5) {
                self->query.clear();
                self->showAllApps = false;
                self->page = 0;
                self->ApplyFilter();
                self->Render();
            } else if (footer == 6) {
                self->query.clear();
                self->showAllApps = true;
                self->page = 0;
                self->ApplyFilter();
                self->Render();
            } else if (footer == 7) {
                self->query.clear();
                self->imeComp.clear();
                self->hoveredFooter = -1;
                self->searchFocused = true;
                self->caretVisible = true;
                self->page = 0;
                self->ApplyFilter();
                self->UpdateImePosition();
                self->Render();
            } else if (PointInRect(self->SearchRect(), x, y)) {
                self->searchFocused = true;
                self->caretVisible = true;
                self->ForceForegroundFocus();
                self->UpdateImePosition();
                self->Render();
            }
            return 0;
        }
        case WM_RBUTTONUP: {
            if (!self->shown) return 0;
            const auto [x, y] = toDip(lp);
            POINT screenPt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &screenPt);
            const int tile = self->HitTile(x, y);
            if (tile >= 0) {
                self->ShowTileMenu(tile, screenPt);
            } else {
                self->ShowMaterialMenu(screenPt);
            }
            return 0;
        }
        case WM_IME_STARTCOMPOSITION:
            self->UpdateImePosition();
            return 0;
        case WM_IME_COMPOSITION: {
            if (!self->shown) return 0;
            HIMC himc = ImmGetContext(hwnd);
            if (himc) {
                if (lp & GCS_COMPSTR) {
                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring comp(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(himc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
                        self->imeComp = std::move(comp);
                    } else {
                        self->imeComp.clear();
                    }
                }
                if (lp & GCS_RESULTSTR) {
                    const LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, nullptr, 0);
                    if (bytes > 0) {
                        std::wstring committed(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
                        ImmGetCompositionStringW(himc, GCS_RESULTSTR, committed.data(), static_cast<DWORD>(bytes));
                        for (wchar_t ch : committed) {
                            if (ch >= 0x20 && ch != 0x7F && self->query.size() < 48) {
                                self->query.push_back(ch);
                            }
                        }
                        self->imeComp.clear();
                        self->page = 0;
                        self->ApplyFilter();
                    }
                }
                ImmReleaseContext(hwnd, himc);
            }
            self->searchFocused = true;
            self->caretVisible = true;
            self->UpdateImePosition();
            self->Render();
            return 0;
        }
        case WM_IME_ENDCOMPOSITION:
            if (!self->imeComp.empty()) {
                self->imeComp.clear();
                if (self->shown) self->Render();
            }
            return 0;
        case WM_CHAR: {
            if (!self->shown) return 0;
            const wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L'\b') {
                if (!self->query.empty()) {
                    self->query.pop_back();
                    self->page = 0;
                    self->caretVisible = true;
                    self->ApplyFilter();
                    self->UpdateImePosition();
                    self->Render();
                }
                return 0;
            }
            if (ch >= 0x20 && ch != 0x7F && self->query.size() < 48) {
                self->query.push_back(ch);
                self->page = 0;
                self->searchFocused = true;
                self->caretVisible = true;
                self->ApplyFilter();
                self->UpdateImePosition();
                self->Render();
            }
            return 0;
        }
        case WM_KEYDOWN: {
            if (!self->shown) return 0;
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 && wp == 'V') {
                self->PasteFromClipboard();
                return 0;
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 && wp == VK_BACK) {
                if (!self->query.empty() || !self->imeComp.empty()) {
                    self->query.clear();
                    self->imeComp.clear();
                    self->page = 0;
                    self->caretVisible = true;
                    self->ApplyFilter();
                    self->UpdateImePosition();
                    self->Render();
                }
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (!self->query.empty() || !self->imeComp.empty()) {
                    self->query.clear();
                    self->imeComp.clear();
                    self->page = 0;
                    self->ApplyFilter();
                    self->UpdateImePosition();
                    self->Render();
                } else {
                    self->BeginDismiss();
                }
                return 0;
            }
            if (wp == VK_RETURN) {
                if (!self->filteredItems.empty()) {
                    const int idx = self->selectedTile >= 0 ? self->selectedTile : 0;
                    self->LaunchSelectedOrHovered(idx);
                }
                return 0;
            }
            if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) {
                const std::size_t start = static_cast<std::size_t>(self->page) * kPageSize;
                const int onPage = static_cast<int>(std::min<std::size_t>(kPageSize, self->filteredItems.size() - std::min(start, self->filteredItems.size())));
                if (onPage > 0) {
                    int cur = self->selectedTile < 0 ? 0 : self->selectedTile;
                    if (wp == VK_RIGHT) cur = (cur + 1) % onPage;
                    else if (wp == VK_LEFT) cur = (cur - 1 + onPage) % onPage;
                    else if (wp == VK_DOWN) cur = std::min(onPage - 1, cur + kGridCols);
                    else if (wp == VK_UP) cur = std::max(0, cur - kGridCols);
                    self->selectedTile = cur;
                    self->hoveredTile = cur;
                    self->Render();
                }
                return 0;
            }
            if (wp == VK_PRIOR && self->page > 0) {
                --self->page;
                self->hoveredTile = -1;
                self->selectedTile = 0;
                self->Render();
                return 0;
            }
            if (wp == VK_NEXT && self->page + 1 < self->TotalPages()) {
                ++self->page;
                self->hoveredTile = -1;
                self->selectedTile = 0;
                self->Render();
                return 0;
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == kTimerCloseGuard) {
                KillTimer(hwnd, kTimerCloseGuard);
                if (self->animatingClose) self->FinishClose();
            } else if (wp == kTimerContact) {
                POINT pt{};
                if (GetCursorPos(&pt) && (pt.x != self->cursor.x || pt.y != self->cursor.y)) {
                    self->cursor = pt;
                    self->UpdateMaterial();
                }
            } else if (wp == kTimerMaterialStart) {
                KillTimer(hwnd, kTimerMaterialStart);
                self->CheckMaterial(true);
            } else if (wp == kTimerCaret) {
                if (self->searchFocused && self->shown) {
                    self->caretVisible = !self->caretVisible;
                    self->Render();
                }
            }
            return 0;
        case LumeMaterialStatusChangedMessage:
            self->CheckMaterial();
            return 0;
        case LumeAcrylicChangedMessage:
            if (self->shown && !self->UseGlass()) self->Render();
            return 0;
        case WM_DPICHANGED:
            ConfigureRoundedWindow(hwnd, kCornerRadius * self->Dpi() / 96.f, true);
            self->inputMask = {};
            self->Place();
            if (self->shown) self->Render();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && self->shown && !self->inContextMenu) {
                self->DismissFromOutside();
            }
            return 0;
        case WM_ACTIVATEAPP:
            if (!wp && self->shown && !self->inContextMenu) {
                self->DismissFromOutside();
            }
            return 0;
        case kMsgDismiss:
            if (self->shown && !self->inContextMenu) self->DismissFromOutside();
            return 0;
        case WM_DESTROY:
            self->FinishClose();
            if (self->window == hwnd) self->window = nullptr;
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wp, lp);
        }
    }
};

StartMenuWindow::StartMenuWindow() : impl_(std::make_shared<Impl>()) {
    impl_->instance = GetModuleHandleW(nullptr);
}

StartMenuWindow::~StartMenuWindow() {
    if (impl_) impl_->Destroy();
}

void StartMenuWindow::PrewarmCatalog(bool english) {
    auto& cache = CatalogCache();
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.loaded || cache.loading) return;
        cache.loading = true;
    }
    try {
        std::thread([english] {
            auto scanned = ScanStartMenuCatalog(english);
            auto& c = CatalogCache();
            std::lock_guard<std::mutex> lock(c.mutex);
            c.items = std::move(scanned);
            c.loaded = true;
            c.loading = false;
        }).detach();
    } catch (...) {
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.loading = false;
    }
}

bool StartMenuWindow::Toggle(HINSTANCE instance, HWND owner, RECT anchorRect, Options options) {
    if (!impl_) return false;
    if (impl_->shown) {
        impl_->BeginDismiss();
        return true;
    }
    if (impl_->animatingClose) {
        // Let the in-flight closing animation finish smoothly instead of snapping.
        return true;
    }
    const ULONGLONG dismissedAt = gLastStartAnchorDismissTick.load();
    if (dismissedAt != 0 && (GetTickCount64() - dismissedAt) < kStartAnchorToggleSuppressMs) {
        return true;
    }
    impl_->instance = instance ? instance : GetModuleHandleW(nullptr);
    impl_->owner = owner;
    const LONG gap = MulDiv(12, static_cast<int>(impl_->Dpi()), 96);
    switch (options.edge) {
    case dock::Edge::Top:
        impl_->anchor = {(anchorRect.left + anchorRect.right) / 2, anchorRect.bottom + gap};
        break;
    case dock::Edge::Left:
        impl_->anchor = {anchorRect.right + gap, (anchorRect.top + anchorRect.bottom) / 2};
        break;
    case dock::Edge::Right:
        impl_->anchor = {anchorRect.left - gap, (anchorRect.top + anchorRect.bottom) / 2};
        break;
    case dock::Edge::Bottom:
    default:
        impl_->anchor = {(anchorRect.left + anchorRect.right) / 2, anchorRect.top - gap};
        break;
    }
    impl_->english = options.english;
    impl_->options = std::move(options);

    if (!impl_->window) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = impl_->instance;
        wc.lpfnWndProc = Impl::Proc;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kStartMenuClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        impl_->window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                                        kStartMenuClass, L"Lume Start Menu", WS_POPUP,
                                        0, 0, 1, 1, nullptr, nullptr, impl_->instance, impl_.get());
        if (!impl_->window) return false;
        window_layer::Register(impl_->window, window_layer::Kind::ExplicitTool);
        ConfigureRoundedWindow(impl_->window, kCornerRadius * impl_->Dpi() / 96.f, true);
    }
    return impl_->Show();
}

void StartMenuWindow::UpdateDockMaterial(ControlCenterWindow::Material dockMaterial) {
    if (!impl_) return;
    impl_->options.dockMaterial = dockMaterial;
    if (!impl_->shown) return;
    const auto prefs = LoadSurfaceMaterialPrefs();
    const auto resolved = ResolveSurfaceMaterial(prefs.startMenu, ToSurfaceMode(dockMaterial));
    impl_->ApplyMaterialMode(FromSurfaceMode(resolved));
}

void StartMenuWindow::Close() {
    if (impl_) impl_->FinishClose();
}

bool StartMenuWindow::IsOpen() const noexcept {
    return impl_ && impl_->shown && impl_->window && IsWindowVisible(impl_->window);
}

HWND StartMenuWindow::Handle() const noexcept {
    return impl_ ? impl_->window : nullptr;
}

}  // namespace lume::platform::windows::start_menu
