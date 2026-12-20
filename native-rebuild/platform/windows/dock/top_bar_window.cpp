#include "platform/windows/dock/top_bar_window.h"
#include "platform/windows/control_center/panel_worker.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/material_api.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/performance/performance_monitor.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <winrt/base.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lume::platform::windows {
namespace {
namespace cc = control_center;
using Json = nlohmann::json;
constexpr wchar_t kClass[] = L"LumeTopBar";
constexpr float kHeight = 32.f, kPadding = 14.f, kIconBox = 20.f;
constexpr UINT kStateMessage = WM_APP + 0x7b1, kPerformanceMessage = WM_APP + 0x7b2,
               kAppBarMessage = WM_APP + 0x7b3;
constexpr UINT_PTR kClockTimer = 1, kContactTimer = 2, kMaterialStartTimer = 3, kPollTimer = 4, kReserveTimer = 5;
std::atomic<bool> english{false};

std::wstring ClockText(const SYSTEMTIME& now, bool en) {
    wchar_t buffer[96]{};
    if (en) {
        static constexpr const wchar_t* weekdays[]{L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
        static constexpr const wchar_t* months[]{L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                                 L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
        swprintf_s(buffer, L"%s, %s %d  %02d:%02d", weekdays[now.wDayOfWeek % 7],
                   months[(now.wMonth + 11) % 12], now.wDay, now.wHour, now.wMinute);
    } else {
        static constexpr const wchar_t* weekdays[]{L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"};
        swprintf_s(buffer, L"%d月%d日 %s  %02d:%02d", now.wMonth, now.wDay,
                   weekdays[now.wDayOfWeek % 7], now.wHour, now.wMinute);
    }
    return buffer;
}
std::wstring PercentText(std::optional<double> value) {
    if (!value || !std::isfinite(*value)) return L"--";
    return std::to_wstring(static_cast<int>(std::lround(std::clamp(*value, 0., 100.)))) + L"%";
}
std::wstring SpeedText(std::optional<double> value) {
    if (!value || !std::isfinite(*value)) return L"--";
    double amount = std::max(0., *value);
    unsigned unit = 0;
    while (amount >= 1024 && unit < 3) { amount /= 1024; ++unit; }
    static constexpr const wchar_t* units[]{L"B/s", L"KB/s", L"MB/s", L"GB/s"};
    wchar_t number[32]{};
    swprintf_s(number, amount < 10 && unit ? L"%.1f" : L"%.0f", amount);
    return std::wstring(number) + L" " + units[unit];
}
LONG Physical(float dip, unsigned dpi) { return std::lround(dip * dpi / 96.0); }
}  // namespace

struct TopBarWindow::Impl : std::enable_shared_from_this<Impl> {
    enum class Look { Liquid, Frosted, Acrylic, None };
    struct Target { WidgetRect rect; std::string key; };
    struct Status {
        bool fresh = false;
        bool wifiAvailable = false, wifiOn = false, ethernet = false;
        int signal = 0;
        bool audioAvailable = false, muted = false;
        int volume = 0;
        bool batteryAvailable = false, charging = false;
        int battery = 0;
    };
    HWND window = nullptr;
    HINSTANCE instance = nullptr;
    Ports ports;
    RECT monitorBounds{}, barBounds{}, controlCenterScreen{};
    Look look = Look::Liquid;
    bool shown = false, closing = false, solidFallback = false, en = false;
    bool appBar = false, placing = false, appBarRefresh = false, peerHidden = false;
    unsigned long long clockMinute = ~0ull, nextAppBarAttempt = 0;
    std::unique_ptr<WidgetCanvas> canvas;
    LayeredSurface surface;
    WidgetMaterialRuntime material;
    WidgetBitmap lastFrame, inputMask;
    std::uint32_t contentGeneration = 0;
    std::vector<Target> hits;
    std::string hover, pressed;
    Status status;
    POINT cursor{};
    std::shared_ptr<cc::PanelWorker> worker;
    cc::PanelWorker::Generation workerGeneration = 0;
    std::atomic<HWND> performanceTarget{nullptr};
    PerformanceMonitor monitor{[this] {
        if (const HWND target = performanceTarget.load()) PostMessageW(target, kPerformanceMessage, 0, 0);
    }};

    Impl(HINSTANCE i, Ports p) : instance(i), ports(std::move(p)) {
        worker = std::make_shared<cc::PanelWorker>(
            [](cc::PanelWorker::Generation, const cc::PanelWorker::Job&) {
                const auto s = cc::Read(L"", false);
                const Json encoded{
                    {"wifi", {{"available", s.wifi.available}, {"on", s.wifi.on}, {"signal", s.signal}}},
                    {"ethernet", s.ethernet},
                    {"audio", {{"available", s.audioAvailable}, {"volume", s.volume}, {"muted", s.muted}}},
                    {"battery", {{"available", s.batteryAvailable}, {"percent", s.battery}, {"charging", s.charging}}}};
                return encoded.dump(-1, ' ', false, Json::error_handler_t::replace);
            },
            [] { winrt::init_apartment(winrt::apartment_type::multi_threaded); },
            [] { winrt::uninit_apartment(); });
    }

    static unsigned DpiFor(const RECT& bounds) {
        unsigned x = 96, y = 96;
        const auto found = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
        return SUCCEEDED(GetDpiForMonitor(found, MDT_EFFECTIVE_DPI, &x, &y)) && x ? x : 96;
    }
    unsigned Dpi() const { return window ? GetDpiForWindow(window) : DpiFor(monitorBounds); }
    bool Glass() const { return look == Look::Liquid || look == Look::Frosted; }
    bool UseGlass() const { return Glass() && !solidFallback; }

    bool Create() {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance;
        wc.lpfnWndProc = Proc;
        wc.lpszClassName = kClass;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            diag::Log("top-bar", "register class failed win32=" + std::to_string(GetLastError()));
            return false;
        }
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOACTIVATE, kClass,
                                 L"Lume Top Bar", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!window) {
            diag::Log("top-bar", "create window failed win32=" + std::to_string(GetLastError()));
            return false;
        }
        if (!canvas) canvas = std::make_unique<WidgetCanvas>();
        performanceTarget.store(window);
        // Over ordinary and maximized windows, hidden for full-screen apps and
        // games by the shared window policy (the same exclusion the Dock uses).
        if (!window_layer::Register(window, window_layer::Kind::Island, nullptr, true, true)) {
            diag::Log("top-bar", "register window layer failed win32=" + std::to_string(GetLastError()));
            performanceTarget.store(nullptr);
            DestroyWindow(window);
            window = nullptr;
            return false;
        }
        return true;
    }
    // Registering as an app bar makes Windows reserve the strip in the monitor
    // work area, so maximized windows keep their caption buttons below the bar.
    void RegisterAppBar() {
        if (!window || appBar) return;
        APPBARDATA data{};
        data.cbSize = sizeof(data);
        data.hWnd = window;
        data.uCallbackMessage = kAppBarMessage;
        appBar = SHAppBarMessage(ABM_NEW, &data) != 0;
        if (!appBar) diag::Log("top-bar", "appbar register failed win32=" + std::to_string(GetLastError()));
    }
    void UnregisterAppBar() {
        if (!appBar) return;
        APPBARDATA data{};
        data.cbSize = sizeof(data);
        data.hWnd = window;
        if (window) SHAppBarMessage(ABM_REMOVE, &data);
        appBar = false;
    }
    struct PeerSearch {
        RECT monitor{};
        HWND self = nullptr;
        bool found = false;
    };
    static BOOL CALLBACK FindFullscreenPeerProc(HWND candidate, LPARAM param) {
        auto& search = *reinterpret_cast<PeerSearch*>(param);
        if (candidate == search.self || !IsWindowVisible(candidate) || IsIconic(candidate)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(candidate, &pid);
        if (!pid || GetWindow(candidate, GW_OWNER) || window_layer::ShellDesktop(candidate)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(candidate, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return TRUE;
        const LONG_PTR exStyle = GetWindowLongPtrW(candidate, GWL_EXSTYLE);
        if (exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) return TRUE;
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(candidate, GWL_STYLE));
        if (window_layer::OrdinaryFrameStyle(style) || !(style & WS_POPUP)) return TRUE;
        RECT bounds{};
        if (!GetWindowRect(candidate, &bounds)) return TRUE;
        const LONG monitorWidth = search.monitor.right - search.monitor.left;
        const LONG monitorHeight = search.monitor.bottom - search.monitor.top;
        const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        if (monitorWidth <= 0 || monitorHeight <= 0 ||
            width < monitorWidth * 95 / 100 || height < monitorHeight * 85 / 100 ||
            bounds.left > search.monitor.left + 8 || bounds.right < search.monitor.right - 8 ||
            bounds.top > search.monitor.top + std::max<LONG>(64, monitorHeight / 12) ||
            bounds.bottom < search.monitor.bottom - 8) return TRUE;
        search.found = true;
        return FALSE;
    }
    bool HasFullscreenPeer() const {
        if (!window || IsRectEmpty(&monitorBounds)) return false;
        PeerSearch search{monitorBounds, window, false};
        EnumWindows(FindFullscreenPeerProc, reinterpret_cast<LPARAM>(&search));
        return search.found;
    }
    // Windowed work-area reservation only helps while a maximized normal
    // application owns the foreground. Keeping it reserved under launchers,
    // desktop or borderless games would move a fullscreen game down by the
    // bar height (and make its window stop covering the monitor top).
    bool ShouldReserveWorkArea() const {
        if (!window || !shown || closing || peerHidden) return false;
        const HWND foreground = GetForegroundWindow();
        if (!foreground || !IsWindowVisible(foreground) || IsIconic(foreground) ||
            window_layer::ShellDesktop(foreground)) return false;
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(foreground, GWL_STYLE));
        const bool ordinary = window_layer::OrdinaryFrameStyle(style);
        const bool maximized = IsZoomed(foreground) != FALSE;
        DWORD pid = 0;
        GetWindowThreadProcessId(foreground, &pid);
        if (pid == GetCurrentProcessId()) return ordinary && maximized ? true : appBar;
        if (!ordinary || !maximized) return false;
        MONITORINFO info{sizeof(info)};
        const HMONITOR foregroundMonitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
        return foregroundMonitor && GetMonitorInfoW(foregroundMonitor, &info) &&
               EqualRect(&info.rcMonitor, &monitorBounds);
    }
    void UpdateAppBarReservation(bool force = false) {
        if (!window || closing || !shown || peerHidden) return;
        if (ShouldReserveWorkArea()) {
            if (appBar) return;
            const auto now = GetTickCount64();
            if (!force && now < nextAppBarAttempt) return;
            RegisterAppBar();
            if (appBar) {
                barBounds = {};
                Place();
            } else {
                nextAppBarAttempt = now + 2000;
            }
        } else if (appBar) {
            UnregisterAppBar();
        }
    }
    void ReserveTick() {
        if (!window || closing || !shown) return;
        if (HasFullscreenPeer()) {
            if (appBar) UnregisterAppBar();
            if (!peerHidden) {
                peerHidden = true;
                monitor.Stop();
                KillTimer(window, kContactTimer);
                KillTimer(window, kMaterialStartTimer);
                window_layer::WantHidden(window);
                ShowWindow(window, SW_HIDE);
            }
            return;
        }
        if (peerHidden) {
            peerHidden = false;
            if (!monitor.Running()) monitor.Start();
            StartTracking();
            if (Render()) {
                window_layer::WantVisible(window);
                if (!window_layer::Suppressed(window)) ShowWindow(window, SW_SHOWNOACTIVATE);
            }
        }
        UpdateAppBarReservation();
    }
    void Place() {
        if (!window) return;
        if (placing) {
            appBarRefresh = true;
            return;
        }
        const unsigned dpi = DpiFor(monitorBounds);
        const int monitorWidth = std::max<LONG>(1, monitorBounds.right - monitorBounds.left);
        const int height = std::max<LONG>(1, MulDiv(static_cast<int>(kHeight), static_cast<int>(dpi), 96));
        RECT target{monitorBounds.left, monitorBounds.top, monitorBounds.left + monitorWidth, monitorBounds.top + height};
        if (appBar) {
            placing = true;
            APPBARDATA data{};
            data.cbSize = sizeof(data);
            data.hWnd = window;
            data.uCallbackMessage = kAppBarMessage;
            data.uEdge = ABE_TOP;
            data.rc = target;
            if (SHAppBarMessage(ABM_QUERYPOS, &data)) {
                data.rc.bottom = data.rc.top + height;
                if (data.rc.right > data.rc.left && data.rc.top >= monitorBounds.top &&
                    data.rc.top + height <= monitorBounds.bottom)
                    target = data.rc;
            }
            // Replying to ABN_POSCHANGED with an identical ABM_SETPOS makes the
            // shell notify us again, so only commit a genuinely new rectangle.
            if (!EqualRect(&target, &barBounds)) {
                data.rc = target;
                if (SHAppBarMessage(ABM_SETPOS, &data)) barBounds = data.rc;
            }
            placing = false;
        }
        if (IsRectEmpty(&barBounds)) barBounds = target;
        const int width = std::max<LONG>(1, barBounds.right - barBounds.left);
        const int barHeight = std::max<LONG>(1, barBounds.bottom - barBounds.top);
        RECT current{};
        if (!GetWindowRect(window, &current) || !EqualRect(&current, &barBounds))
            SetWindowPos(window, HWND_TOPMOST, barBounds.left, barBounds.top, width, barHeight, SWP_NOACTIVATE);
        if (appBarRefresh) {
            appBarRefresh = false;
            if (shown) PostMessageW(window, kAppBarMessage, ABN_POSCHANGED, 0);
        }
    }
    bool Show(const DisplayMonitor& display, bool frosted, bool acrylic, bool transparent) {
        const Look next = transparent ? Look::None : acrylic ? Look::Acrylic : frosted ? Look::Frosted : Look::Liquid;
        const bool sameMonitor = shown && EqualRect(&monitorBounds, &display.bounds);
        if (shown && sameMonitor && look == next) {
            ReserveTick();
            return true;
        }
        if (!window && !Create()) return false;
        const bool appearance = !shown || look != next;
        if (appearance) {
            material.Detach();
            canvas.reset();
            canvas = std::make_unique<WidgetCanvas>();
            surface.Release();
            lastFrame = {};
            inputMask = {};
            contentGeneration = 0;
            solidFallback = false;
        }
        look = next;
        monitorBounds = display.bounds;
        en = english.load();
        const bool wasShown = shown;
        shown = true;
        Place();
        peerHidden = HasFullscreenPeer();
        if (peerHidden) {
            if (appBar) UnregisterAppBar();
            window_layer::WantHidden(window);
        } else {
            UpdateAppBarReservation(true);
            Place();
        }
        if (!peerHidden) {
            if (!Render()) {
                if (!wasShown) {
                    shown = false;
                    UnregisterAppBar();
                }
                return false;
            }
            ShowWindow(window, SW_SHOWNOACTIVATE);
        }
        StartTracking();
        return true;
    }
    void StartTracking() {
        if (!window) return;
        if (worker && !workerGeneration) {
            workerGeneration = worker->Bind([weak = weak_from_this()](cc::PanelWorker::Generation generation) {
                const auto self = weak.lock();
                return self && self->window && !self->closing &&
                       PostMessageW(self->window, kStateMessage, static_cast<WPARAM>(generation), 0) != FALSE;
            });
            worker->Push(workerGeneration, {"refresh", true});
            SetTimer(window, kPollTimer, 4000, nullptr);
        }
        if (!monitor.Running()) monitor.Start();
        SetTimer(window, kClockTimer, 1000, nullptr);
        SetTimer(window, kReserveTimer, 150, nullptr);
        if (UseGlass()) {
            SetTimer(window, kContactTimer, 33, nullptr);
            if (!SetTimer(window, kMaterialStartTimer, 1200, nullptr)) Fallback();
            else CheckMaterial();
        } else {
            KillTimer(window, kContactTimer);
            KillTimer(window, kMaterialStartTimer);
        }
    }
    void StopTracking() {
        if (window)
            for (const UINT_PTR timer : {kClockTimer, kContactTimer, kMaterialStartTimer, kPollTimer, kReserveTimer})
                KillTimer(window, timer);
        if (workerGeneration) worker->Unbind(std::exchange(workerGeneration, static_cast<cc::PanelWorker::Generation>(0)));
        performanceTarget.store(nullptr);
        monitor.Stop();
    }
    void Destroy() {
        auto keep = shared_from_this();
        if (closing) return;
        StopTracking();
        UnregisterAppBar();
        closing = true;
        shown = false;
        material.Detach();
        canvas.reset();
        surface.Release();
        lastFrame = {};
        inputMask = {};
        hits.clear();
        pressed.clear();
        hover.clear();
        if (window) {
            const auto old = std::exchange(window, nullptr);
            ForgetAcrylicWindow(old);
            SetWindowLongPtrW(old, GWLP_USERDATA, 0);
            DestroyWindow(old);
        }
    }

    // ---- content ---------------------------------------------------------
    void DrawText(const std::wstring& text, WidgetRect rect, float size, float alpha = 1.f, bool semibold = false,
                  WidgetTextAlign align = WidgetTextAlign::Left) {
        if (UseGlass() && look == Look::Liquid) {
            auto shadow = rect;
            shadow.y += 1;
            canvas->Text(text, shadow, size, 0x000000, alpha * .5f, semibold, align);
        }
        canvas->Text(text, rect, size, 0xffffff, alpha, semibold, align);
    }
    void GlyphWifi(float x, float y, float alpha, int level) {
        const float cx = x + 9.f, cy = y + 13.5f;
        for (int i = 0; i < 3; ++i)
            canvas->AnnularSector(cx, cy, 2.4f + i * 3.2f, 3.7f + i * 3.2f, -45, 90, 0xffffff,
                                  alpha * (level >= i + 2 ? 1.f : .3f));
        canvas->Ellipse({cx - 1.6f, cy - 1.6f, 3.2f, 3.2f}, 0xffffff, alpha);
    }
    void GlyphEthernet(float x, float y, float alpha) {
        canvas->Rounded({x + 7, y + 1.5f, 6, 6}, 2, 0xffffff, alpha);
        canvas->Rounded({x + 1.5f, y + 12, 6, 6}, 2, 0xffffff, alpha);
        canvas->Rounded({x + 12.5f, y + 12, 6, 6}, 2, 0xffffff, alpha);
        canvas->Line(x + 10, y + 7.5f, x + 4.5f, y + 12, 0xffffff, alpha, 1.4f);
        canvas->Line(x + 10, y + 7.5f, x + 15.5f, y + 12, 0xffffff, alpha, 1.4f);
    }
    void GlyphVolume(float x, float y, float alpha, bool muted) {
        canvas->Polygon({x + 2, y + 7, x + 6, y + 7, x + 11, y + 3, x + 11, y + 17, x + 6, y + 13, x + 2, y + 13},
                        0xffffff, alpha);
        if (muted) {
            canvas->Line(x + 14, y + 7, x + 19, y + 13, 0xffffff, alpha, 1.6f);
            canvas->Line(x + 19, y + 7, x + 14, y + 13, 0xffffff, alpha, 1.6f);
        } else {
            canvas->AnnularSector(x + 9, y + 10, 4.4f, 5.7f, 45, 90, 0xffffff, alpha);
            canvas->AnnularSector(x + 9, y + 10, 8.0f, 9.3f, 45, 90, 0xffffff, alpha);
        }
    }
    void GlyphBattery(float x, float y, float alpha, int percent) {
        const float fill = std::max(2.f, 15.f * std::clamp(percent, 0, 100) / 100.f);
        canvas->Rounded({x + .5f, y + 4.5f, 20, 11}, 3, 0xffffff, alpha * .28f);
        canvas->Rounded({x + 3, y + 7, fill, 6}, 1.6f, 0xffffff, alpha * .92f);
        canvas->Rounded({x + 21.5f, y + 8.5f, 2.2f, 4}, 1, 0xffffff, alpha * .5f);
    }
    void GlyphControlCenter(float x, float y, float alpha) {
        canvas->Rounded({x + 2, y + 3.6f, 16, 7.2f}, 3.6f, 0xffffff, alpha * .32f);
        canvas->Ellipse({x + 12.2f, y + 4.8f, 5.6f, 5.6f}, 0xffffff, alpha);
        canvas->Rounded({x + 2, y + 11.2f, 16, 7.2f}, 3.6f, 0xffffff, alpha * .32f);
        canvas->Ellipse({x + 4.2f, y + 12.4f, 5.6f, 5.6f}, 0xffffff, alpha);
    }
    void AddHit(WidgetRect rect, std::string key) { hits.push_back({rect, std::move(key)}); }
    int HitAt(float x, float y) const {
        for (std::size_t i = hits.size(); i > 0; --i) {
            const auto& h = hits[i - 1].rect;
            if (x >= h.x && y >= h.y && x < h.x + h.width && y < h.y + h.height) return static_cast<int>(i - 1);
        }
        return -1;
    }
    void DrawContent(float width, float height) {
        const auto large = std::max(14.f, kPadding);
        DrawText(L"Lume", {kPadding, 0, 80, height}, 13, .95f, true);
        const float leftLimit = kPadding + canvas->MeasureText(L"Lume", 13, true) + 16;
        float right = width - large;
        SYSTEMTIME now{};
        GetLocalTime(&now);
        clockMinute = (static_cast<unsigned long long>(now.wDay) << 16) |
                      (static_cast<unsigned long long>(now.wHour) << 8) | now.wMinute;
        const auto clock = ClockText(now, en);
        const float clockSize = 12.5f;
        const float clockWidth = canvas->MeasureText(clock, clockSize, false);
        DrawText(clock, {right - clockWidth, 0, clockWidth, height}, clockSize, .95f, false);
        right -= clockWidth + 10;
        // Control Center button.
        WidgetRect ccRect{right - 26, (height - 24) / 2, 26, 24};
        if (pressed == "controlcenter") canvas->Rounded(ccRect, 7, 0xffffff, .22f);
        else if (hover == "controlcenter") canvas->Rounded(ccRect, 7, 0xffffff, .12f);
        GlyphControlCenter(ccRect.x + 3, (height - kIconBox) / 2, .95f);
        AddHit(ccRect, "controlcenter");
        POINT origin{};
        ClientToScreen(window, &origin);
        const unsigned dpi = Dpi();
        controlCenterScreen = {origin.x + Physical(ccRect.x, dpi), origin.y + Physical(ccRect.y, dpi),
                               origin.x + Physical(ccRect.x + ccRect.width, dpi),
                               origin.y + Physical(ccRect.y + ccRect.height, dpi)};
        right -= 26 + 8;
        if (status.fresh) {
            if (status.batteryAvailable) {
                const auto percent = std::to_wstring(std::clamp(status.battery, 0, 100)) + L"%";
                const float textWidth = canvas->MeasureText(percent, 11.5f, false);
                const float total = 23 + textWidth;
                if (right - total >= leftLimit) {
                    const float start = right - total;
                    GlyphBattery(start, (height - kIconBox) / 2, .95f, status.battery);
                    DrawText(percent, {start + 24, 0, textWidth, height}, 11.5f, .8f, false);
                    right -= total + 8;
                }
            }
            if (status.audioAvailable && right - kIconBox >= leftLimit) {
                GlyphVolume(right - kIconBox, (height - kIconBox) / 2, .9f, status.muted);
                right -= kIconBox + 8;
            }
            if ((status.wifiAvailable || status.ethernet) && right - kIconBox >= leftLimit) {
                const float gx = right - kIconBox, gy = (height - kIconBox) / 2;
                if (status.ethernet && !(status.wifiOn && status.wifiAvailable)) {
                    GlyphEthernet(gx, gy, .9f);
                } else {
                    const int level = status.signal >= 75 ? 4 : status.signal >= 50 ? 3 : status.signal >= 25 ? 2 : 1;
                    GlyphWifi(gx, gy, status.wifiOn ? .92f : .38f, status.wifiOn ? level : 1);
                }
                right -= kIconBox + 8;
            }
        }
        if (const auto snapshot = monitor.Latest()) {
            const auto perf = L"CPU " + PercentText(snapshot->cpu) + (en ? L"  MEM " : L"  内存 ") +
                              PercentText(snapshot->memory) + L"  ↓ " + SpeedText(snapshot->download) +
                              L" ↑ " + SpeedText(snapshot->upload);
            const float textWidth = canvas->MeasureText(perf, 11.5f, false);
            if (right - textWidth >= leftLimit) {
                DrawText(perf, {right - textWidth, 0, textWidth, height}, 11.5f, .72f, false);
                right -= textWidth + 10;
            }
        }
        canvas->Rounded({0, height - 1, width, 1}, 0, 0xffffff, UseGlass() ? .06f : .10f);
    }
    void ApplyStatus(const Json& value) {
        const auto group = [&](const char* key) -> Json {
            const auto found = value.find(key);
            return found != value.end() && found->is_object() ? *found : Json::object();
        };
        const auto wifi = group("wifi");
        const auto audio = group("audio");
        const auto battery = group("battery");
        status.fresh = true;
        status.wifiAvailable = wifi.value("available", false);
        status.wifiOn = wifi.value("on", false);
        status.signal = wifi.value("signal", 0);
        status.ethernet = value.value("ethernet", false);
        status.audioAvailable = audio.value("available", false);
        status.volume = audio.value("volume", 0);
        status.muted = audio.value("muted", false);
        status.batteryAvailable = battery.value("available", false);
        status.battery = battery.value("percent", 0);
        status.charging = battery.value("charging", false);
    }

    // ---- rendering & glass ----------------------------------------------
    bool UpdateMaterial() {
        if (!window || closing || !shown || peerHidden || !UseGlass() || lastFrame.pixels.empty()) return false;
        LumeMaterialParameters parameters{};
        parameters.size = sizeof(parameters);
        parameters.owner = window;
        parameters.frosted = look == Look::Frosted;
        parameters.opticalProfile = look == Look::Frosted ? 1u : 3u;
        parameters.studioScope = glass_scope::Dock;
        parameters.opacityEnabled = 1;
        parameters.opacity = 1;
        parameters.lightForeground = 1;
        parameters.cornerRadius = 0;
        RECT rect{};
        GetClientRect(window, &rect);
        parameters.contentEnabled = 1;
        parameters.contentWidth = rect.right * 96.f / Dpi();
        parameters.contentHeight = rect.bottom * 96.f / Dpi();
        parameters.contentPixels = lastFrame.pixels.data();
        parameters.contentPixelWidth = lastFrame.width;
        parameters.contentPixelHeight = lastFrame.height;
        parameters.contentGeneration = contentGeneration;
        MaterialContact(window, rect.right * 96.f / Dpi(), rect.bottom * 96.f / Dpi(), Dpi(),
                        parameters.contactX, parameters.contactY);
        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        parameters.reducedMotion = !animations;
        return material.State() == WidgetMaterialState::Detached ? material.Attach(parameters)
                                                                  : material.Update(parameters);
    }
    bool Fallback() {
        if (!UseGlass()) return false;
        solidFallback = true;
        KillTimer(window, kMaterialStartTimer);
        KillTimer(window, kContactTimer);
        material.Detach();
        return Render();
    }
    void CheckMaterial(bool expired = false) {
        if (!shown || !UseGlass()) return;
        const auto statusValue = material.Status();
        const bool ready = statusValue.frameReady && statusValue.frames;
        if (statusValue.failed || (expired && !ready)) Fallback();
        else if (ready) KillTimer(window, kMaterialStartTimer);
    }
    bool Render() {
        if (!window || closing || !shown || peerHidden || !canvas) return false;
        RECT client{};
        GetClientRect(window, &client);
        const float width = client.right * 96.f / Dpi(), height = client.bottom * 96.f / Dpi();
        if (!canvas->Begin(width, height, Dpi())) {
            diag::Log("top-bar", "canvas begin failed win32=" + std::to_string(GetLastError()));
            return false;
        }
        if (look == Look::Acrylic) {
            PaintAcrylic(*canvas, window, glass_scope::Dock, {0, 0, width, height}, 0);
        } else {
            canvas->Rounded({0, 0, width, height}, 0, UseGlass() ? 0x000000 : 0x1e1e22, UseGlass() ? .004f : 1.f);
        }
        hits.clear();
        DrawContent(width, height);
        WidgetBitmap bitmap;
        if (!canvas->Finish(bitmap)) {
            diag::Log("top-bar", "canvas finish failed win32=" + std::to_string(GetLastError()));
            return false;
        }
        lastFrame = std::move(bitmap);
        if (UseGlass()) {
            if (inputMask.width != lastFrame.width || inputMask.height != lastFrame.height) {
                inputMask.width = lastFrame.width;
                inputMask.height = lastFrame.height;
                inputMask.pixels.resize(lastFrame.pixels.size());
                for (std::size_t i = 0; i < lastFrame.pixels.size(); ++i)
                    inputMask.pixels[i] = (lastFrame.pixels[i] >> 24) ? 0x01000000u : 0;
            }
            if (!surface.Present(window, inputMask)) {
                diag::Log("top-bar", "present mask failed win32=" + std::to_string(GetLastError()));
                return false;
            }
            if (++contentGeneration == 0) ++contentGeneration;
            if (!UpdateMaterial()) return Fallback();
            return true;
        }
        if (!surface.Present(window, lastFrame, nullptr, 255)) {
            diag::Log("top-bar", "present failed win32=" + std::to_string(GetLastError()));
            return false;
        }
        return true;
    }

    // ---- interaction -----------------------------------------------------
    void Activate(const Target& hit) {
        if (!shown) return;
        if (hit.key == "controlcenter") {
            if (ports.toggleControlCenter) ports.toggleControlCenter(controlCenterScreen);
        }
    }
    void ClockTick() {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        const auto key = (static_cast<unsigned long long>(now.wDay) << 16) |
                         (static_cast<unsigned long long>(now.wHour) << 8) | now.wMinute;
        if (key != clockMinute) Render();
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
        const auto point = [&] {
            return POINT{MulDiv(GET_X_LPARAM(lp), 96, static_cast<int>(self->Dpi())),
                         MulDiv(GET_Y_LPARAM(lp), 96, static_cast<int>(self->Dpi()))};
        };
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd, &paint);
            EndPaint(hwnd, &paint);
            self->Render();
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT:
            if (!self->lastFrame.pixels.empty()) {
                const auto& frame = self->lastFrame;
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = static_cast<LONG>(frame.width);
                info.bmiHeader.biHeight = -static_cast<LONG>(frame.height);
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                SetDIBitsToDevice(reinterpret_cast<HDC>(wp), 0, 0, frame.width, frame.height, 0, 0, 0, frame.height,
                                  frame.pixels.data(), &info, DIB_RGB_COLORS);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            const auto p = point();
            const int hit = self->HitAt(static_cast<float>(p.x), static_cast<float>(p.y));
            self->pressed = hit >= 0 ? self->hits[static_cast<std::size_t>(hit)].key : std::string{};
            self->Render();
            return 0;
        }
        case WM_LBUTTONUP: {
            const auto p = point();
            const int hit = self->HitAt(static_cast<float>(p.x), static_cast<float>(p.y));
            const auto wasPressed = std::exchange(self->pressed, std::string{});
            if (hit >= 0 && wasPressed == self->hits[static_cast<std::size_t>(hit)].key)
                self->Activate(self->hits[static_cast<std::size_t>(hit)]);
            self->Render();
            return 0;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track)};
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            const auto p = point();
            const int hit = self->HitAt(static_cast<float>(p.x), static_cast<float>(p.y));
            const auto next = hit >= 0 ? self->hits[static_cast<std::size_t>(hit)].key : std::string{};
            if (next != self->hover) {
                self->hover = next;
                self->Render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (!self->hover.empty()) {
                self->hover.clear();
                self->Render();
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, self->hover.empty() ? IDC_ARROW : IDC_HAND));
                return TRUE;
            }
            break;
        case WM_TIMER:
            if (wp == kClockTimer) self->ClockTick();
            else if (wp == kReserveTimer) self->ReserveTick();
            else if (wp == kContactTimer) {
                if (self->shown && !self->peerHidden) {
                    POINT cursor{};
                    GetCursorPos(&cursor);
                    if (cursor.x != self->cursor.x || cursor.y != self->cursor.y) {
                        self->cursor = cursor;
                        if (!self->UpdateMaterial()) self->Fallback();
                    }
                }
            } else if (wp == kMaterialStartTimer) {
                if (self->shown && !self->peerHidden) self->CheckMaterial(true);
            } else if (wp == kPollTimer) {
                if (self->workerGeneration) self->worker->Push(self->workerGeneration, {"refresh", true});
            }
            return 0;
        case LumeAcrylicChangedMessage:
            if (self->look == Look::Acrylic) self->Render();
            return 0;
        case LumeMaterialStatusChangedMessage:
            self->CheckMaterial();
            return 0;
        case kStateMessage:
            if (self->workerGeneration && static_cast<cc::PanelWorker::Generation>(wp) == self->workerGeneration) {
                const auto text = self->worker->Take(self->workerGeneration);
                if (!text.empty()) {
                    auto value = Json::parse(text, nullptr, false);
                    if (value.is_object()) {
                        self->ApplyStatus(value);
                        if (self->shown) self->Render();
                    }
                }
            }
            return 0;
        case kPerformanceMessage:
            if (self->shown) self->Render();
            return 0;
        case kAppBarMessage:
            if (wp == ABN_POSCHANGED && self->shown && self->appBar && !self->peerHidden) self->Place();
            return 0;
        case WM_DPICHANGED:
            self->Place();
            self->Render();
            return 0;
        case WM_CLOSE:
            self->Destroy();
            return 0;
        case WM_DESTROY:
            if (self->window == hwnd) {
                self->StopTracking();
                self->UnregisterAppBar();
                self->window = nullptr;
                self->closing = true;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            return 0;
        default: break;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }
};

TopBarWindow::TopBarWindow(HINSTANCE instance, Ports ports) : instance_(instance), ports_(std::move(ports)) {}
TopBarWindow::~TopBarWindow() { Stop(); }
bool TopBarWindow::Show(const DisplayMonitor& monitor, bool frosted, bool acrylic, bool transparent) {
    if (!impl_) impl_ = std::make_shared<Impl>(instance_, ports_);
    return impl_->Show(monitor, frosted, acrylic, transparent);
}
void TopBarWindow::Stop() {
    if (impl_) {
        impl_->Destroy();
        impl_.reset();
    }
}
bool TopBarWindow::Visible() const { return impl_ && impl_->shown && impl_->window && IsWindowVisible(impl_->window); }
HWND TopBarWindow::Handle() const { return impl_ ? impl_->window : nullptr; }
RECT TopBarWindow::ScreenBounds() const { return impl_ ? impl_->barBounds : RECT{}; }
RECT TopBarWindow::ControlCenterBounds() const { return impl_ ? impl_->controlCenterScreen : RECT{}; }
void TopBarWindow::SetEnglish(bool value) { english.store(value); }
}  // namespace lume::platform::windows