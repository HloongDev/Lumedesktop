#include "platform/windows/control_center/tray_overflow_window.h"
#include "platform/windows/control_center/tray_icon_proxy.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/liquid_glass_fallback.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/material/material_api.h"
#include "platform/windows/material/popup_transition.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/rounded_window_surface.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace cc = control_center;
namespace {
constexpr wchar_t kTrayClass[] = L"LumeTrayOverflowWindow";
constexpr float kTrayCornerRadius = 20.f;
constexpr float kTrayPadX = 14.f;
constexpr float kTrayPadTop = 14.f;
constexpr float kTrayFooterHeight = 24.f;
constexpr float kTrayPadBottom = 10.f;
constexpr float kTrayCellSize = 46.f;
constexpr float kTrayCellGap = 8.f;
constexpr float kTrayIconSize = 24.f;
constexpr int kTrayMaxCols = 5;
constexpr UINT_PTR kTrayContactTimer = 1;
constexpr UINT_PTR kTrayMaterialStartTimer = 2;
constexpr UINT_PTR kTrayCloseGuardTimer = 3;
constexpr UINT kTrayDismissMsg = WM_APP + 0x731;
constexpr UINT kTrayAnimFrameMsg = WM_APP + 0x732;
constexpr ULONGLONG kTrayAnchorToggleSuppressMs = 350;
std::atomic<ULONGLONG> gLastAnchorDismissTick{0};

enum TrayMenuCommand : UINT {
    kCmdOpenItem = 1000,
    kCmdFollowDock = 1001,
    kCmdLiquid = 1002,
    kCmdFrosted = 1003,
    kCmdAcrylic = 1004,
    kCmdNone = 1005,
    kCmdRefresh = 1010,
    kCmdNativeFallback = 1011,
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
}  // namespace

struct TrayOverflowWindow::Impl : std::enable_shared_from_this<Impl> {
    HWND window = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    POINT anchor{};
    ControlCenterWindow::Material look = ControlCenterWindow::Material::Liquid;
    Options options{};
    bool english = false;
    bool shown = false;
    bool animatingClose = false;
    bool closing = false;
    bool solidFallback = false;
    bool waitingForGlassReady = false;
    bool inContextMenu = false;
    std::vector<cc::TrayOverflowItem> items;
    std::vector<WidgetRect> cellRects;
    int hoveredIndex = -1;
    int pressedIndex = -1;
    int cols = 1;
    int rows = 1;
    float widthDip = 120.f;
    float heightDip = 90.f;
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

    bool UseGlass() const {
        return (look == ControlCenterWindow::Material::Liquid ||
                look == ControlCenterWindow::Material::Frosted) && !solidFallback;
    }
    unsigned Dpi() const { return window ? GetDpiForWindow(window) : GetDpiForSystem(); }

    static bool Contains(HWND hwnd, POINT pt) {
        RECT r{};
        return hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) && PtInRect(&r, pt);
    }
    static LRESULT CALLBACK OutsideMouse(int code, WPARAM message, LPARAM data) {
        if (code >= 0 && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN)) {
            const auto pt = reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt;
            if (const auto state = hookState; state && !state->stopped.load() && !state->paused.load()) {
                const auto hwnd = state->window.load();
                if (hwnd && !Contains(hwnd, pt)) PostMessageW(hwnd, kTrayDismissMsg, 0, 0);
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

    void ComputeLayout() {
        const int count = static_cast<int>(items.size());
        cols = std::clamp(count, 1, kTrayMaxCols);
        rows = std::max(1, (count + cols - 1) / cols);
        const float gridW = cols * kTrayCellSize + (cols - 1) * kTrayCellGap;
        const float gridH = rows * kTrayCellSize + (rows - 1) * kTrayCellGap;
        widthDip = std::max(180.f, gridW + kTrayPadX * 2.f);
        heightDip = kTrayPadTop + gridH + 8.f + kTrayFooterHeight + kTrayPadBottom;
        const float gridLeft = (widthDip - gridW) * .5f;
        cellRects.clear();
        cellRects.reserve(items.size());
        for (int i = 0; i < count; ++i) {
            const int r = i / cols;
            const int c = i % cols;
            cellRects.push_back({
                gridLeft + c * (kTrayCellSize + kTrayCellGap),
                kTrayPadTop + r * (kTrayCellSize + kTrayCellGap),
                kTrayCellSize,
                kTrayCellSize});
        }
    }

    void Place() {
        if (!window) return;
        const int dpi = static_cast<int>(Dpi());
        const LONG widthPx = MulDiv(static_cast<int>(std::lround(widthDip)), dpi, 96);
        const LONG heightPx = MulDiv(static_cast<int>(std::lround(heightDip)), dpi, 96);
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        RECT work = monitor.rcWork;
        const LONG margin = MulDiv(8, dpi, 96);
        InflateRect(&work, -margin, -margin);
        LONG left = anchor.x - widthPx / 2;
        LONG top = anchor.y - heightPx;
        switch (options.edge) {
        case dock::Edge::Top:
            left = anchor.x - widthPx / 2;
            top = anchor.y;
            break;
        case dock::Edge::Left:
            left = anchor.x;
            top = anchor.y - heightPx / 2;
            break;
        case dock::Edge::Right:
            left = anchor.x - widthPx;
            top = anchor.y - heightPx / 2;
            break;
        case dock::Edge::Bottom:
        default:
            left = anchor.x - widthPx / 2;
            top = anchor.y - heightPx;
            break;
        }
        left = std::clamp<LONG>(left, work.left, std::max<LONG>(work.left, work.right - widthPx));
        top = std::clamp<LONG>(top, work.top, std::max<LONG>(work.top, work.bottom - heightPx));
        finalRect = {left, top, left + widthPx, top + heightPx};
        SetWindowPos(window, HWND_TOPMOST, left, top, widthPx, heightPx, SWP_NOACTIVATE);
    }

    void ApplyMaterialMode(ControlCenterWindow::Material nextLook) {
        if (look == nextLook && !solidFallback) return;
        look = nextLook;
        solidFallback = false;
        inputMask = {};
        if (!window || !shown || closing) return;
        if (!UseGlass()) {
            KillTimer(window, kTrayContactTimer);
            KillTimer(window, kTrayMaterialStartTimer);
            material.Detach();
        }
        Render();
        if (UseGlass()) {
            SetTimer(window, kTrayContactTimer, 33, nullptr);
            if (!SetTimer(window, kTrayMaterialStartTimer, 1200, nullptr)) Fallback();
            else CheckMaterial();
        }
    }

    bool UpdateMaterial() {
        if (!window || closing || (!shown && !animatingClose) || !UseGlass() || lastFrame.pixels.empty()) return false;
        LumeMaterialParameters parameters{};
        parameters.size = sizeof(parameters);
        parameters.owner = window;
        parameters.frosted = look == ControlCenterWindow::Material::Frosted;
        parameters.opticalProfile = look == ControlCenterWindow::Material::Frosted ? 1u : 3u;
        parameters.studioScope = lume::platform::windows::glass_scope::Dock;
        parameters.lightForeground = 1;
        parameters.cornerRadius = kTrayCornerRadius;
        RECT rect{};
        GetClientRect(window, &rect);
        const float wDip = rect.right * 96.f / static_cast<float>(Dpi());
        const float hDip = rect.bottom * 96.f / static_cast<float>(Dpi());
        parameters.contentEnabled = 1;
        parameters.contentWidth = wDip;
        parameters.contentHeight = hDip;
        parameters.contentPixels = lastFrame.pixels.data();
        parameters.contentPixelWidth = lastFrame.width;
        parameters.contentPixelHeight = lastFrame.height;
        parameters.contentGeneration = contentGeneration;
        if (waitingForGlassReady && !animatingClose) {
            transition.ApplyHoldStartToMaterial(parameters);
        } else {
            transition.ApplyToMaterial(parameters);
        }
        MaterialContact(window, wDip, hDip, Dpi(), parameters.contactX, parameters.contactY);
        parameters.reducedMotion = PopupTransition::SystemReducedMotion() ? 1u : 0u;
        return material.State() == WidgetMaterialState::Detached ? material.Attach(parameters) : material.Update(parameters);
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
        RECT client{};
        GetClientRect(window, &client);
        const unsigned dpi = Dpi();
        const float w = client.right * 96.f / static_cast<float>(dpi);
        const float h = client.bottom * 96.f / static_cast<float>(dpi);
        if (!animCanvas->Begin(w, h, dpi)) return false;
        const float drawW = w * s.scale;
        const float drawH = h * s.scale;
        const float drawX = (w - drawW) * 0.5f + s.offsetX;
        const float drawY = (h - drawH) * 0.5f + s.offsetY;
        animCanvas->ImageFrame(frozenFrame, {drawX, drawY, drawW, drawH}, 1.f, true);
        if (!animCanvas->Finish(animFrame)) return false;
        return animSurface.Present(window, animFrame, nullptr, alphaByte);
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
                Close();
            } else if (UseGlass() && shown) {
                UpdateMaterial();
            }
        }
    }

    void DrawTextFit(const std::wstring& value, WidgetRect rect, float size, float alpha) {
        auto display = value;
        if (canvas->MeasureText(display, size, false) > rect.width) {
            const std::wstring ellipsis = L"…";
            std::size_t low = 0, high = display.size();
            while (low < high) {
                const auto mid = (low + high + 1) / 2;
                if (canvas->MeasureText(display.substr(0, mid) + ellipsis, size, false) <= rect.width) low = mid;
                else high = mid - 1;
            }
            if (low && display[low - 1] >= 0xd800 && display[low - 1] <= 0xdbff) --low;
            display = display.substr(0, low) + ellipsis;
        }
        if (UseGlass() && look == ControlCenterWindow::Material::Liquid) {
            WidgetRect shadow = rect;
            shadow.y += 1.f;
            canvas->Text(display, shadow, size, 0x000000, alpha * .5f, false, WidgetTextAlign::Center);
        }
        canvas->Text(display, rect, size, 0xffffff, alpha, false, WidgetTextAlign::Center);
    }

    bool Render() {
        if (!window || closing || !shown || !canvas) return false;
        RECT client{};
        GetClientRect(window, &client);
        const float width = client.right * 96.f / static_cast<float>(Dpi());
        const float height = client.bottom * 96.f / static_cast<float>(Dpi());
        if (!canvas->Begin(width, height, Dpi())) return false;
        if (UseGlass()) {
            canvas->Rounded({0, 0, width, height}, kTrayCornerRadius, 0x000000, .004f);
        } else if (look == ControlCenterWindow::Material::Acrylic) {
            PaintAcrylic(*canvas, window, glass_scope::Dock, {0, 0, width, height},
                         kTrayCornerRadius, nullptr, 0, Dpi());
            canvas->Rounded({0.5f, 0.5f, width - 1.f, height - 1.f}, kTrayCornerRadius - 0.5f, 0xffffff, .06f);
        } else if (look != ControlCenterWindow::Material::None) {
            DrawLiquidGlassFallback(*canvas, window, glass_scope::Dock, {0, 0, width, height},
                                    kTrayCornerRadius, true, nullptr, Dpi());
        } else {
            canvas->Rounded({0, 0, width, height}, kTrayCornerRadius, 0x32343b, 1.f);
            canvas->Rounded({1.f, 1.f, width - 2.f, height - 2.f}, kTrayCornerRadius - 1.f, 0x1a1b1f, 1.f);
        }

        const bool liquid = UseGlass() && look == ControlCenterWindow::Material::Liquid;
        for (std::size_t i = 0; i < items.size() && i < cellRects.size(); ++i) {
            const auto& cell = cellRects[i];
            const bool hovered = static_cast<int>(i) == hoveredIndex;
            const bool pressed = static_cast<int>(i) == pressedIndex;
            if (hovered || pressed) {
                if (liquid) {
                    canvas->Rounded(cell, 12.f, 0x121418, pressed ? .56f : .38f);
                } else {
                    canvas->Rounded(cell, 12.f, 0xffffff, pressed ? .20f : .12f);
                }
            } else if (liquid) {
                canvas->Rounded(cell, 12.f, 0x121418, .16f);
            }
            if (items[i].icon) {
                const float iconSize = pressed ? kTrayIconSize - 1.5f : kTrayIconSize;
                const float lift = (hovered && !pressed) ? -1.5f : 0.f;
                const WidgetRect dst{
                    cell.x + (cell.width - iconSize) * .5f,
                    cell.y + (cell.height - iconSize) * .5f + lift,
                    iconSize,
                    iconSize};
                canvas->ImageBitmap(items[i].icon, dst, 1.f);
            }
        }

        const float footerY = height - kTrayPadBottom - kTrayFooterHeight;
        canvas->Line(kTrayPadX, footerY - 3.f, width - kTrayPadX, footerY - 3.f, 0xffffff, .09f, 1.f);
        std::wstring label;
        if (hoveredIndex >= 0 && static_cast<std::size_t>(hoveredIndex) < items.size() &&
            !items[static_cast<std::size_t>(hoveredIndex)].name.empty()) {
            label = items[static_cast<std::size_t>(hoveredIndex)].name;
        } else {
            label = english ? L"System tray icons" : L"系统托盘图标";
        }
        DrawTextFit(label, {kTrayPadX, footerY + 2.f, width - kTrayPadX * 2.f, kTrayFooterHeight - 4.f}, 11.5f,
            hoveredIndex >= 0 ? .94f : .68f);

        WidgetBitmap bitmap;
        if (!canvas->Finish(bitmap)) return false;
        lastFrame = std::move(bitmap);
        frozenFrame.reset();
        if (UseGlass()) {
            if (inputMask.width != lastFrame.width || inputMask.height != lastFrame.height) {
                inputMask.width = lastFrame.width;
                inputMask.height = lastFrame.height;
                inputMask.pixels.resize(lastFrame.pixels.size());
                for (std::size_t i = 0; i < lastFrame.pixels.size(); ++i)
                    inputMask.pixels[i] = (lastFrame.pixels[i] >> 24) ? 0x01000000u : 0u;
            }
            if (!surface.Present(window, inputMask)) return false;
            if (++contentGeneration == 0) ++contentGeneration;
            if (!UpdateMaterial()) return Fallback();
            return true;
        }
        return ComposeNonGlassFrame(transition.SampleNow());
    }

    bool Fallback() {
        if (!UseGlass()) return false;
        solidFallback = true;
        KillTimer(window, kTrayMaterialStartTimer);
        KillTimer(window, kTrayContactTimer);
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
            KillTimer(window, kTrayMaterialStartTimer);
            if (waitingForGlassReady) {
                waitingForGlassReady = false;
                if (transition.Active()) {
                    transition.RebaseStartNow();
                    UpdateMaterial();
                    clock.Start(window, kTrayAnimFrameMsg);
                } else {
                    UpdateMaterial();
                }
            }
        }
    }

    int HitAt(LPARAM lp) const {
        const float scale = 96.f / static_cast<float>(Dpi());
        const float x = static_cast<float>(GET_X_LPARAM(lp)) * scale;
        const float y = static_cast<float>(GET_Y_LPARAM(lp)) * scale;
        for (std::size_t i = 0; i < cellRects.size(); ++i) {
            const auto& r = cellRects[i];
            if (x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height) return static_cast<int>(i);
        }
        return -1;
    }

    void ShowBackgroundMenu(POINT screenPt, int itemIndex = -1) {
        if (!window || !shown || closing) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        const bool hasItem = itemIndex >= 0 && static_cast<std::size_t>(itemIndex) < items.size();
        if (hasItem) {
            const auto& itemName = items[static_cast<std::size_t>(itemIndex)].name;
            const std::wstring openLabel = english
                ? (itemName.empty() ? L"Open app" : L"Open " + itemName)
                : (itemName.empty() ? L"打开应用" : L"打开 " + itemName);
            AppendMenuW(menu, MF_STRING, kCmdOpenItem, openLabel.c_str());
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }

        auto addChoice = [&](UINT id, const wchar_t* zh, const wchar_t* en, SurfaceMaterialChoice c) {
            UINT flags = MF_STRING;
            if (options.materialChoice == c) flags |= MF_CHECKED;
            AppendMenuW(menu, flags, id, english ? en : zh);
        };
        addChoice(kCmdFollowDock, L"跟随 Dock 材质", L"Follow Dock material", SurfaceMaterialChoice::FollowDock);
        addChoice(kCmdLiquid, L"液态玻璃", L"Liquid glass", SurfaceMaterialChoice::Liquid);
        addChoice(kCmdFrosted, L"磨砂玻璃", L"Frosted glass", SurfaceMaterialChoice::Frosted);
        addChoice(kCmdAcrylic, L"亚克力", L"Acrylic", SurfaceMaterialChoice::Acrylic);
        addChoice(kCmdNone, L"无材质", L"None", SurfaceMaterialChoice::None);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdRefresh, english ? L"Refresh tray icons" : L"刷新托盘图标");
        AppendMenuW(menu, MF_STRING, kCmdNativeFallback, english ? L"Open Windows tray" : L"打开系统原生托盘");

        inContextMenu = true;
        if (outside) outside->paused = true;
        SetForegroundWindow(window);
        const UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            screenPt.x, screenPt.y, window, nullptr));
        DestroyMenu(menu);
        inContextMenu = false;
        if (outside) outside->paused = false;

        if (!shown || closing) return;
        if (!cmd) {
            POINT cursorPt{};
            const bool insidePopup = GetCursorPos(&cursorPt) && Contains(window, cursorPt);
            if (GetForegroundWindow() != window && !insidePopup) {
                DismissFromOutside();
            } else {
                SetForegroundWindow(window);
            }
            return;
        }
        auto selectChoice = [&](SurfaceMaterialChoice nextChoice) {
            options.materialChoice = nextChoice;
            const auto resolved = FromSurfaceMode(ResolveSurfaceMaterial(nextChoice, ToSurfaceMode(options.dockMaterial)));
            ApplyMaterialMode(resolved);
            if (options.onMaterialChanged) options.onMaterialChanged(nextChoice);
        };
        switch (cmd) {
        case kCmdOpenItem:
            if (hasItem) {
                const auto item = items[static_cast<std::size_t>(itemIndex)];
                Close();
                cc::DispatchTrayItemClick(item, false, screenPt, false);
            }
            break;
        case kCmdFollowDock: selectChoice(SurfaceMaterialChoice::FollowDock); break;
        case kCmdLiquid: selectChoice(SurfaceMaterialChoice::Liquid); break;
        case kCmdFrosted: selectChoice(SurfaceMaterialChoice::Frosted); break;
        case kCmdAcrylic: selectChoice(SurfaceMaterialChoice::Acrylic); break;
        case kCmdNone: selectChoice(SurfaceMaterialChoice::None); break;
        case kCmdRefresh: {
            auto refreshed = options.onRefreshItems ? options.onRefreshItems() : cc::SnapshotTrayProxyItems();
            if (!refreshed.empty()) {
                items = std::move(refreshed);
                hoveredIndex = pressedIndex = -1;
                ComputeLayout();
                Place();
                inputMask = {};
                Render();
            }
            break;
        }
        case kCmdNativeFallback: {
            auto fallbackCb = options.onOpenNativeFallback;
            const POINT pt = anchor;
            Close();
            if (fallbackCb) fallbackCb();
            else cc::OpenTrayOverflow(pt);
            break;
        }
        default: break;
        }
    }

    void DismissFromOutside() {
        POINT pt{};
        const bool overAnchor = !IsRectEmpty(&options.toggleAnchorRect) &&
                                GetCursorPos(&pt) && PtInRect(&options.toggleAnchorRect, pt);
        gLastAnchorDismissTick.store(overAnchor ? GetTickCount64() : 0);
        BeginDismiss();
    }

    void BeginDismiss() {
        if (!window || closing || (!shown && !animatingClose)) return;
        if (animatingClose) return;
        if (PopupTransition::SystemReducedMotion() || lastFrame.pixels.empty()) {
            Close();
            return;
        }
        shown = false;
        animatingClose = true;
        StopWatchingOutside();
        KillTimer(window, kTrayContactTimer);
        KillTimer(window, kTrayMaterialStartTimer);
        transition.BeginClose(PopupMotionPreset::TrayOverflow, options.edge,
                              widthDip, heightDip, kTrayCornerRadius, false);
        if (UseGlass()) {
            surface.Compose(window, {finalRect.left, finalRect.top},
                            {finalRect.right - finalRect.left, finalRect.bottom - finalRect.top}, {}, 1);
            UpdateMaterial();
        }
        SetTimer(window, kTrayCloseGuardTimer, 550, nullptr);
        clock.Start(window, kTrayAnimFrameMsg);
    }

    void Close() {
        if (!window || closing) return;
        shown = false;
        animatingClose = false;
        waitingForGlassReady = false;
        inContextMenu = false;
        clock.Pause();
        transition.Reset();
        StopWatchingOutside();
        KillTimer(window, kTrayContactTimer);
        KillTimer(window, kTrayMaterialStartTimer);
        KillTimer(window, kTrayCloseGuardTimer);
        ShowWindow(window, SW_HIDE);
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
        hoveredIndex = pressedIndex = -1;
    }

    void Destroy() {
        auto keep = shared_from_this();
        if (closing) return;
        Close();
        closing = true;
        const auto old = window;
        window = nullptr;
        material.Detach();
        if (old) {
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
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            EndPaint(hwnd, &paint);
            self->Render();
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case kTrayAnimFrameMsg:
            self->OnAnimFrame();
            return 0;
        case WM_MOUSEMOVE: {
            const int hit = self->HitAt(lp);
            if (hit != self->hoveredIndex) {
                self->hoveredIndex = hit;
                self->Render();
            }
            SetCursor(LoadCursorW(nullptr, hit >= 0 ? IDC_HAND : IDC_ARROW));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoveredIndex != -1) {
                self->hoveredIndex = -1;
                self->Render();
            }
            return 0;
        case WM_LBUTTONDOWN: {
            self->pressedIndex = self->HitAt(lp);
            if (self->pressedIndex >= 0) {
                SetCapture(hwnd);
                self->Render();
            }
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const int hit = self->HitAt(lp);
            if (hit >= 0 && static_cast<std::size_t>(hit) < self->items.size()) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(hwnd, &pt);
                const auto item = self->items[static_cast<std::size_t>(hit)];
                self->Close();
                cc::DispatchTrayItemClick(item, false, pt, true);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const int target = self->pressedIndex;
            const int hit = self->HitAt(lp);
            self->pressedIndex = -1;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (target >= 0 && target == hit && static_cast<std::size_t>(target) < self->items.size()) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(hwnd, &pt);
                const auto item = self->items[static_cast<std::size_t>(target)];
                self->Close();
                cc::DispatchTrayItemClick(item, false, pt, false);
                return 0;
            }
            if (self->shown) self->Render();
            return 0;
        }
        case WM_RBUTTONUP: {
            const int hit = self->HitAt(lp);
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &pt);
            if (hit >= 0 && static_cast<std::size_t>(hit) < self->items.size()) {
                const auto& item = self->items[static_cast<std::size_t>(hit)];
                if (item.callbackMessage != 0 && item.hwnd && IsWindow(item.hwnd)) {
                    const auto copy = item;
                    self->Close();
                    cc::DispatchTrayItemClick(copy, true, pt, false);
                } else {
                    self->ShowBackgroundMenu(pt, hit);
                }
            } else {
                self->ShowBackgroundMenu(pt);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { self->BeginDismiss(); return 0; }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && self->shown && !self->inContextMenu) self->DismissFromOutside();
            return 0;
        case WM_ACTIVATEAPP:
            if (!wp && self->shown && !self->inContextMenu) self->DismissFromOutside();
            return 0;
        case kTrayDismissMsg:
            if (self->shown && !self->inContextMenu) self->DismissFromOutside();
            return 0;
        case WM_TIMER:
            if (wp == kTrayCloseGuardTimer) {
                KillTimer(hwnd, kTrayCloseGuardTimer);
                if (self->animatingClose) self->Close();
                return 0;
            }
            if (wp == kTrayContactTimer && self->shown) {
                POINT c{};
                GetCursorPos(&c);
                if (c.x != self->cursor.x || c.y != self->cursor.y) {
                    self->cursor = c;
                    if (!self->UpdateMaterial()) self->Fallback();
                }
            } else if (wp == kTrayMaterialStartTimer && self->shown) {
                self->CheckMaterial(true);
            }
            return 0;
        case LumeMaterialStatusChangedMessage:
            self->CheckMaterial();
            return 0;
        case LumeAcrylicChangedMessage:
            if (self->shown && !self->UseGlass()) self->Render();
            return 0;
        case WM_DPICHANGED:
            self->Place();
            self->Render();
            return 0;
        case WM_CLOSE:
            self->Close();
            return 0;
        case WM_DESTROY:
            if (self->window == hwnd) {
                self->Close();
                self->window = nullptr;
                self->closing = true;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wp, lp);
        }
    }
};

TrayOverflowWindow::TrayOverflowWindow() = default;
TrayOverflowWindow::~TrayOverflowWindow() {
    if (impl_) impl_->Destroy();
}

bool TrayOverflowWindow::Show(HINSTANCE instance, HWND owner, POINT anchor,
                              ControlCenterWindow::Material material,
                              std::vector<cc::TrayOverflowItem> items,
                              bool english) {
    Options defaults{};
    defaults.dockMaterial = material;
    defaults.materialChoice = SurfaceMaterialChoice::FollowDock;
    return Show(instance, owner, anchor, material, std::move(items), english, std::move(defaults));
}

bool TrayOverflowWindow::Show(HINSTANCE instance, HWND owner, POINT anchor,
                              ControlCenterWindow::Material material,
                              std::vector<cc::TrayOverflowItem> items,
                              bool english, Options options) {
    if (items.empty()) return false;
    if (impl_) { impl_->Destroy(); impl_.reset(); }
    auto state = std::make_shared<Impl>();
    state->instance = instance;
    state->owner = owner;
    state->anchor = anchor;
    state->look = material;
    state->options = std::move(options);
    state->english = english;
    state->items = std::move(items);
    state->ComputeLayout();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Impl::Proc;
    wc.lpszClassName = kTrayClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    const HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kTrayClass, english ? L"Lume system tray" : L"Lume 系统托盘",
        WS_POPUP, 0, 0, 1, 1, owner, nullptr, instance, state.get());
    if (!hwnd) return false;
    impl_ = state;
    window_layer::Register(hwnd, window_layer::Kind::ExplicitTool, owner);
    ConfigureRoundedWindow(hwnd, kTrayCornerRadius * state->Dpi() / 96.f, true);

    state->shown = true;
    state->animatingClose = false;
    state->solidFallback = false;
    state->canvas = std::make_unique<WidgetCanvas>();
    state->Place();
    state->transition.BeginOpen(PopupMotionPreset::TrayOverflow, state->options.edge,
                                state->widthDip, state->heightDip, kTrayCornerRadius,
                                PopupTransition::SystemReducedMotion());
    state->waitingForGlassReady = state->UseGlass() && state->transition.Active() &&
                                  state->material.State() != WidgetMaterialState::Ready;
    if (!state->Render()) { state->Close(); return false; }
    ShowWindow(hwnd, SW_SHOW);
    if (state->closing || !IsWindow(hwnd)) return false;
    SetForegroundWindow(hwnd);
    if (!state->shown) return true;
    state->WatchOutside();
    if (state->transition.Active() && !state->waitingForGlassReady) {
        state->clock.Start(hwnd, kTrayAnimFrameMsg);
    }
    if (state->UseGlass()) {
        SetTimer(hwnd, kTrayContactTimer, 33, nullptr);
        if (!SetTimer(hwnd, kTrayMaterialStartTimer, 1200, nullptr)) state->Fallback();
        else state->CheckMaterial();
    }
    return true;
}

void TrayOverflowWindow::UpdateDockMaterial(ControlCenterWindow::Material dockMaterial) {
    if (!impl_) return;
    impl_->options.dockMaterial = dockMaterial;
    if (impl_->options.materialChoice == SurfaceMaterialChoice::FollowDock) {
        impl_->ApplyMaterialMode(dockMaterial);
    }
}

void TrayOverflowWindow::Dismiss() {
    if (impl_) impl_->BeginDismiss();
}

void TrayOverflowWindow::Close() {
    if (impl_) impl_->Close();
}

bool TrayOverflowWindow::IsOpen() const noexcept {
    return impl_ && impl_->shown && impl_->window && IsWindowVisible(impl_->window);
}

bool TrayOverflowWindow::ShouldSuppressToggle() const noexcept {
    if (impl_ && impl_->animatingClose) return true;
    const ULONGLONG dismissedAt = gLastAnchorDismissTick.load();
    return dismissedAt != 0 && (GetTickCount64() - dismissedAt) < kTrayAnchorToggleSuppressMs;
}

HWND TrayOverflowWindow::Handle() const noexcept {
    return impl_ ? impl_->window : nullptr;
}
}  // namespace lume::platform::windows
