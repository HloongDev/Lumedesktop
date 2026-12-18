#include "platform/windows/control_center/tray_overflow_window.h"
#include "platform/windows/control_center/tray_icon_proxy.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/material/material_api.h"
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
constexpr UINT kTrayDismissMsg = WM_APP + 0x731;
}  // namespace

struct TrayOverflowWindow::Impl : std::enable_shared_from_this<Impl> {
    HWND window = nullptr;
    HWND owner = nullptr;
    HINSTANCE instance = nullptr;
    POINT anchor{};
    ControlCenterWindow::Material look = ControlCenterWindow::Material::Liquid;
    bool english = false;
    bool shown = false;
    bool closing = false;
    bool solidFallback = false;
    std::vector<cc::TrayOverflowItem> items;
    std::vector<WidgetRect> cellRects;
    int hoveredIndex = -1;
    int pressedIndex = -1;
    int cols = 1;
    int rows = 1;
    float widthDip = 120.f;
    float heightDip = 90.f;
    POINT cursor{};
    std::unique_ptr<WidgetCanvas> canvas;
    LayeredSurface surface;
    WidgetMaterialRuntime material;
    WidgetBitmap lastFrame;
    WidgetBitmap inputMask;
    std::uint32_t contentGeneration = 0;

    struct OutsideState {
        std::atomic<HWND> window{nullptr};
        std::atomic<DWORD> thread{0};
        std::atomic<bool> stopped{false};
    };
    std::shared_ptr<OutsideState> outside;
    inline static thread_local OutsideState* hookState = nullptr;

    bool UseGlass() const { return look != ControlCenterWindow::Material::None && !solidFallback; }
    unsigned Dpi() const { return window ? GetDpiForWindow(window) : GetDpiForSystem(); }

    static bool Contains(HWND hwnd, POINT pt) {
        RECT r{};
        return hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) && PtInRect(&r, pt);
    }
    static LRESULT CALLBACK OutsideMouse(int code, WPARAM message, LPARAM data) {
        if (code >= 0 && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN)) {
            const auto pt = reinterpret_cast<const MSLLHOOKSTRUCT*>(data)->pt;
            if (const auto state = hookState; state && !state->stopped.load()) {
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
        const LONG left = std::clamp<LONG>(anchor.x - widthPx / 2, work.left, std::max<LONG>(work.left, work.right - widthPx));
        const LONG top = std::clamp<LONG>(anchor.y - heightPx, work.top, std::max<LONG>(work.top, work.bottom - heightPx));
        SetWindowPos(window, HWND_TOPMOST, left, top, widthPx, heightPx, SWP_NOACTIVATE);
    }

    bool UpdateMaterial() {
        if (!window || closing || !shown || !UseGlass() || lastFrame.pixels.empty()) return false;
        LumeMaterialParameters parameters{};
        parameters.size = sizeof(parameters);
        parameters.owner = window;
        parameters.frosted = look == ControlCenterWindow::Material::Frosted;
        parameters.opticalProfile = look == ControlCenterWindow::Material::Frosted ? 1u : 3u;
        parameters.studioScope = lume::platform::windows::glass_scope::Dock;
        parameters.opacityEnabled = 1;
        parameters.opacity = 1.f;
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
        MaterialContact(window, wDip, hDip, Dpi(), parameters.contactX, parameters.contactY);
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        parameters.reducedMotion = !animations;
        return material.State() == WidgetMaterialState::Detached ? material.Attach(parameters) : material.Update(parameters);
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
                    canvas->Rounded(cell, 12.f, 0xffffff, pressed ? .18f : .11f);
                }
            } else if (liquid) {
                canvas->Rounded(cell, 12.f, 0x121418, .16f);
            }
            if (items[i].icon) {
                const float iconSize = pressed ? kTrayIconSize - 1.5f : kTrayIconSize;
                const WidgetRect dst{
                    cell.x + (cell.width - iconSize) * .5f,
                    cell.y + (cell.height - iconSize) * .5f,
                    iconSize,
                    iconSize};
                canvas->ImageBitmap(items[i].icon, dst, 1.f);
            }
        }

        // Subtle separator & footer caption showing hovered app name.
        const float footerY = height - kTrayPadBottom - kTrayFooterHeight;
        canvas->Line(kTrayPadX, footerY - 3.f, width - kTrayPadX, footerY - 3.f, 0xffffff, .09f, 1.f);
        std::wstring label;
        if (hoveredIndex >= 0 && static_cast<std::size_t>(hoveredIndex) < items.size() && !items[static_cast<std::size_t>(hoveredIndex)].name.empty()) {
            label = items[static_cast<std::size_t>(hoveredIndex)].name;
        } else {
            label = english ? L"System tray icons" : L"系统托盘图标";
        }
        DrawTextFit(label, {kTrayPadX, footerY + 2.f, width - kTrayPadX * 2.f, kTrayFooterHeight - 4.f}, 11.5f,
            hoveredIndex >= 0 ? .94f : .68f);

        WidgetBitmap bitmap;
        if (!canvas->Finish(bitmap)) return false;
        lastFrame = std::move(bitmap);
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
        return surface.Present(window, lastFrame, nullptr, 255);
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
        if (status.failed || (expired && !ready)) Fallback();
        else if (ready) KillTimer(window, kTrayMaterialStartTimer);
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

    void Close() {
        if (!window || closing) return;
        shown = false;
        StopWatchingOutside();
        KillTimer(window, kTrayContactTimer);
        KillTimer(window, kTrayMaterialStartTimer);
        ShowWindow(window, SW_HIDE);
        material.Detach();
        canvas.reset();
        surface.Release();
        lastFrame = {};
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
                cc::DispatchTrayItemClick(item, false, pt);
                return 0;
            }
            if (self->shown) self->Render();
            return 0;
        }
        case WM_RBUTTONUP: {
            const int hit = self->HitAt(lp);
            if (hit >= 0 && static_cast<std::size_t>(hit) < self->items.size()) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ClientToScreen(hwnd, &pt);
                const auto item = self->items[static_cast<std::size_t>(hit)];
                self->Close();
                cc::DispatchTrayItemClick(item, true, pt);
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { self->Close(); return 0; }
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && self->shown) self->Close();
            return 0;
        case WM_ACTIVATEAPP:
            if (!wp && self->shown) self->Close();
            return 0;
        case kTrayDismissMsg:
            if (self->shown) self->Close();
            return 0;
        case WM_TIMER:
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
    if (items.empty()) return false;
    if (impl_) { impl_->Destroy(); impl_.reset(); }
    auto state = std::make_shared<Impl>();
    state->instance = instance;
    state->owner = owner;
    state->anchor = anchor;
    state->look = material;
    state->english = english;
    state->items = std::move(items);
    state->ComputeLayout();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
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
    state->solidFallback = false;
    state->canvas = std::make_unique<WidgetCanvas>();
    state->Place();
    if (!state->Render()) { state->Close(); return false; }
    ShowWindow(hwnd, SW_SHOW);
    if (state->closing || !IsWindow(hwnd)) return false;
    SetForegroundWindow(hwnd);
    if (!state->shown) return true;
    state->WatchOutside();
    if (state->UseGlass()) {
        SetTimer(hwnd, kTrayContactTimer, 33, nullptr);
        if (!SetTimer(hwnd, kTrayMaterialStartTimer, 1200, nullptr)) state->Fallback();
        else state->CheckMaterial();
    }
    return true;
}

void TrayOverflowWindow::Close() {
    if (impl_) impl_->Close();
}

bool TrayOverflowWindow::IsOpen() const noexcept {
    return impl_ && impl_->shown && impl_->window && IsWindowVisible(impl_->window);
}

HWND TrayOverflowWindow::Handle() const noexcept {
    return impl_ ? impl_->window : nullptr;
}
}  // namespace lume::platform::windows
