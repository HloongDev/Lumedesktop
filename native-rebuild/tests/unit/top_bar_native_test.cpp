#include "platform/windows/dock/top_bar_window.h"
#include <shellscalingapi.h>
#include <objbase.h>
#include <windowsx.h>
#include <cstdlib>
#include <iostream>
#include <vector>
using namespace lume::platform::windows;
namespace {
void Check(bool value, const char* text) {
    if (!value) { std::cerr << "FAIL: " << text << '\n'; std::exit(1); }
}
constexpr wchar_t kHostClass[] = L"LumeTopBarTestHost";
void Pump(unsigned duration = 10) {
    const auto end = GetTickCount64() + duration;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        Sleep(2);
    } while (GetTickCount64() < end);
}
void ForceForeground(HWND window) {
    if (!window) return;
    const HWND current = GetForegroundWindow();
    const DWORD foregroundThread = current ? GetWindowThreadProcessId(current, nullptr) : 0;
    const DWORD self = GetCurrentThreadId();
    const bool attached = foregroundThread && foregroundThread != self && AttachThreadInput(self, foregroundThread, TRUE);
    BringWindowToTop(window);
    SetForegroundWindow(window);
    SetFocus(window);
    if (attached) AttachThreadInput(self, foregroundThread, FALSE);
    if (GetForegroundWindow() != window) {
        DWORD timeout = 0;
        SystemParametersInfoW(SPI_GETFOREGROUNDLOCKTIMEOUT, 0, &timeout, 0);
        SystemParametersInfoW(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, nullptr, SPIF_SENDCHANGE);
        SetForegroundWindow(window);
        if (timeout) SystemParametersInfoW(SPI_SETFOREGROUNDLOCKTIMEOUT, 0,
                                           reinterpret_cast<void*>(static_cast<std::uintptr_t>(timeout)), SPIF_SENDCHANGE);
    }
}
HWND MakeHostWindow(DWORD style, int x, int y, int width, int height, const wchar_t* title) {
    return CreateWindowExW(0, kHostClass, title, style, x, y, width, height, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}
struct Capture {
    RECT rect{};
    std::vector<std::uint32_t> pixels;
    explicit Capture(HWND window) {
        GetClientRect(window, &rect);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = rect.right;
        info.bmiHeader.biHeight = -rect.bottom;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        const auto dc = CreateCompatibleDC(nullptr);
        void* bits = nullptr;
        const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        Check(dc && bitmap && bits, "capture buffer");
        const auto old = SelectObject(dc, bitmap);
        SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        GdiFlush();
        pixels.assign(static_cast<std::uint32_t*>(bits),
                      static_cast<std::uint32_t*>(bits) + static_cast<std::size_t>(rect.right) * static_cast<std::size_t>(rect.bottom));
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
    std::uint32_t At(int x, int y) const {
        if (x < 0 || y < 0 || x >= rect.right || y >= rect.bottom) return 0;
        return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(rect.right) + static_cast<std::size_t>(x)];
    }
    unsigned LightPixels(int left, int top, int right, int bottom) const {
        unsigned count = 0;
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x) {
                const auto pixel = At(x, y);
                if ((pixel & 0xff) > 200 && ((pixel >> 8) & 0xff) > 200 && ((pixel >> 16) & 0xff) > 200) ++count;
            }
        return count;
    }
};
}  // namespace

int main() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Check(SUCCEEDED(com), "UI COM apartment");
    MONITORINFO monitor{sizeof(monitor)};
    const auto monitorHandle = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    Check(monitorHandle && GetMonitorInfoW(monitorHandle, &monitor), "primary monitor");
    RECT workBefore{};
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workBefore, 0) != FALSE, "read initial work area");
    DisplayMonitor display;
    display.bounds = monitor.rcMonitor;
    display.work = workBefore;
    display.primary = (monitor.dwFlags & MONITORINFOF_PRIMARY) != 0;
    display.device = L"\\\\.\\DISPLAY1";
    unsigned dpiX = 96, dpiY = 96;
    Check(SUCCEEDED(GetDpiForMonitor(monitorHandle, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)), "monitor DPI");
    WNDCLASSEXW hostClass{sizeof(hostClass)};
    hostClass.lpfnWndProc = DefWindowProcW;
    hostClass.hInstance = GetModuleHandleW(nullptr);
    hostClass.lpszClassName = kHostClass;
    Check(RegisterClassExW(&hostClass) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "register test window class");
    const HWND host = MakeHostWindow(WS_OVERLAPPEDWINDOW | WS_VISIBLE, monitor.rcMonitor.left + 80,
                                     monitor.rcMonitor.top + 80, 720, 520, L"LumeTopBarTestHost");
    Check(host && IsWindow(host), "create maximized ordinary host window");
    ShowWindow(host, SW_SHOWMAXIMIZED);
    ForceForeground(host);
    Pump(60);
    Check(IsZoomed(host) && GetForegroundWindow() == host, "maximized ordinary host owns the foreground");
    unsigned clicks = 0;
    RECT anchor{};
    TopBarWindow bar(GetModuleHandleW(nullptr), {{[&](const RECT& rect) { ++clicks; anchor = rect; }}});
    TopBarWindow::SetEnglish(false);
    Check(bar.Show(display, false, false, true), "top bar shows in solid mode");
    const HWND hwnd = bar.Handle();
    Check(hwnd && IsWindow(hwnd) && bar.Visible(), "top bar window is visible");
    RECT bounds = bar.ScreenBounds();
    const LONG barHeight = MulDiv(32, static_cast<int>(dpiX), 96);
    Check(bounds.left == monitor.rcMonitor.left && bounds.right == monitor.rcMonitor.right &&
          bounds.top == workBefore.top && bounds.bottom == bounds.top + barHeight,
          "bar sits along the top edge of the monitor");
    RECT workDuring{};
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workDuring, 0) != FALSE &&
          workDuring.left == workBefore.left && workDuring.right == workBefore.right &&
          workDuring.bottom == workBefore.bottom && workDuring.top == workBefore.top + barHeight,
          "bar reserves its strip in the work area");
    RECT client{};
    GetClientRect(hwnd, &client);
    Check(client.right == bounds.right - bounds.left && client.bottom == barHeight, "client fills the top strip");
    Check(bar.Show(display, false, false, true) && bar.Handle() == hwnd, "same monitor and material keeps the window");

    auto Rgb = [](std::uint32_t pixel) {
        return RGB((pixel >> 16) & 0xff, (pixel >> 8) & 0xff, pixel & 0xff);
    };
    const auto frame = Capture(hwnd);
    Check(Rgb(frame.At(client.right - 2, client.bottom / 2)) == RGB(30, 30, 34),
          "solid mode paints the opaque dark panel");
    const int clockLeft = client.right - MulDiv(280, static_cast<int>(dpiX), 96);
    Check(frame.LightPixels(clockLeft, 0, client.right, client.bottom) > 20, "clock text is drawn at the right end");
    Check(frame.LightPixels(0, 0, MulDiv(80, static_cast<int>(dpiX), 96), client.bottom) > 20, "Lume wordmark is drawn at the left end");

    const RECT cc = bar.ControlCenterBounds();
    Check(!IsRectEmpty(&cc) && cc.left >= bounds.left && cc.right <= bounds.right &&
          cc.top >= bounds.top && cc.bottom <= bounds.bottom, "control center hit area stays on the bar");
    const int sx = cc.left - bounds.left + MulDiv(9, static_cast<int>(dpiX), 96);
    const int sy = cc.top - bounds.top + MulDiv(7, static_cast<int>(dpiX), 96);
    const auto idlePixel = frame.At(sx, sy);
    const int cx = cc.left - bounds.left + (cc.right - cc.left) / 2;
    const int cy = cc.top - bounds.top + (cc.bottom - cc.top) / 2;
    SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(cx, cy));
    const auto hovered = Capture(hwnd);
    Check(Rgb(hovered.At(sx, sy)) != Rgb(idlePixel) && hovered.At(sx, sy) > idlePixel,
          "hovering highlights the control center button");
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
    Check(clicks == 1 && EqualRect(&anchor, &cc), "clicking the button asks for the control center at its anchor");
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 2));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(2, 2));
    Check(clicks == 1, "clicking outside the button does not open the control center");
    Pump(30);

    // A borderless fullscreen game pushed down by the reserved strip must be
    // recognized even without owning the foreground, release the work area and
    // hide the top bar until that window goes away.
    const RECT shiftedGame{monitor.rcMonitor.left, workBefore.top + barHeight,
                           monitor.rcMonitor.right, workBefore.top + barHeight +
                           (monitor.rcMonitor.bottom - monitor.rcMonitor.top)};
    const HWND game = MakeHostWindow(WS_POPUP | WS_VISIBLE, shiftedGame.left, shiftedGame.top,
                                     shiftedGame.right - shiftedGame.left, shiftedGame.bottom - shiftedGame.top,
                                     L"LumeTopBarTestGame");
    Check(game && IsWindow(game), "create borderless fullscreen peer fixture");
    ShowWindow(game, SW_SHOWNOACTIVATE);
    Pump(450);
    Check(!bar.Visible(), "top bar hides while a borderless fullscreen peer exists");
    RECT workWhileGame{};
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workWhileGame, 0) != FALSE &&
          EqualRect(&workWhileGame, &workBefore), "fullscreen peer releases the reserved work area");
    DestroyWindow(game);
    ForceForeground(host);
    Pump(500);
    Check(bar.Visible(), "top bar returns after the borderless fullscreen peer closes");
    RECT workAfterGame{};
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workAfterGame, 0) != FALSE &&
          workAfterGame.top == workBefore.top + barHeight, "work area is reserved again for the maximized host");

    bar.Stop();
    Check(!bar.Visible() && bar.Handle() == nullptr && !IsWindow(hwnd), "stopping destroys the top bar window");
    RECT workRestored{};
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workRestored, 0) != FALSE &&
          EqualRect(&workRestored, &workBefore), "stopping releases the reserved work area");
    Check(bar.Show(display, false, false, true), "top bar can show again after stopping");
    Check(bar.Handle() != nullptr && bar.Visible(), "recreated top bar is visible");
    bar.Stop();

    // Default liquid material: must expose a usable bar whether the glass
    // service is ready immediately or the solid fallback takes over.
    Check(bar.Show(display, false, false, false), "liquid mode starts the bar");
    const HWND liquid = bar.Handle();
    Check(liquid && IsWindowVisible(liquid) && bar.Visible(), "liquid bar stays visible");
    Pump(80);
    Check(IsWindow(liquid) && bar.Visible(), "liquid bar survives its first material callbacks");
    TopBarWindow::SetEnglish(true);
    Pump(30);
    bar.Stop();
    Check(SystemParametersInfoW(SPI_GETWORKAREA, 0, &workRestored, 0) != FALSE &&
          EqualRect(&workRestored, &workBefore), "final stop restores the work area");
    DestroyWindow(host);
    if (SUCCEEDED(com)) CoUninitialize();
    std::cout << "TOP_BAR_NATIVE_PASS heightDIP=32 anchorClick=1 hover=verified liquidSmoke=verified\n";
    return 0;
}