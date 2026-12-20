#include "platform/windows/dynamic_island/island_window.h"
#include <objbase.h>
#include <gdiplus.h>
#include <shellscalingapi.h>
#include <windows.h>
#include <iostream>
#include <string>
#include <thread>

using namespace lume;
using namespace lume::platform::windows;

namespace {
void Check(bool ok, const char* reason) {
    if (!ok) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
void Pump(unsigned duration) {
    const auto end = GetTickCount64() + duration;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    } while (GetTickCount64() < end);
}
int IslandPx(int dip, int dpi) {
    return MulDiv(dip, static_cast<int>(std::lround(static_cast<float>(dpi) * 1.2f)), 96);
}
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LumeIslandInsetTest-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create isolated desktop");
    bool ok = true;
    std::thread runner([&] {
        ok = SetThreadDesktop(desktop) != FALSE;
        if (!ok) return;
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token = 0;
        ok = Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
        if (!ok) return;
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        {
            widget::Preferences prefs;
            prefs.enabled = true;
            IslandDisplay display;
            display.topmost = true;
            display.hideFullscreen = false;
            display.autoPopupEnabled = false;
            display.material = IslandMaterial::None;
            IslandMonitor monitor;
            monitor.device = L"\\\\.\\DISPLAY1";
            monitor.bounds = {0, 0, 1920, 1080};
            monitor.work = {0, 0, 1920, 1080};
            monitor.primary = true;
            int inset = 32;
            IslandWindow window(GetModuleHandleW(nullptr), {});
            window.SetTopInsetProvider([&](const RECT& bounds) {
                return EqualRect(&bounds, &monitor.bounds) ? inset : 0;
            });
            window.SetMonitor(monitor);
            Check(window.Start(prefs, display), "start native island under top bar");
            const auto hwnd = window.Handle();
            Check(hwnd && IsWindowVisible(hwnd), "island window is visible");
            const int dpi = static_cast<int>(GetDpiForWindow(hwnd));
            const int margin = IslandPx(8, dpi);

            Pump(3200);
            window.Settle();
            RECT tucked{};
            Check(GetWindowRect(hwnd, &tucked), "read tucked island bounds");
            Check(tucked.bottom > 32 && tucked.bottom <= 32 + IslandPx(8, dpi),
                  "tucked hover sliver sits just below the top bar instead of behind it");

            display.autoHide = false;
            Check(window.SetDisplay(display), "show floating capsule");
            window.Settle();
            Pump(30);
            window.Settle();
            RECT floating{};
            Check(GetWindowRect(hwnd, &floating), "read floating island bounds");
            Check(floating.top == 32 + margin, "floating capsule clears the 32px top bar");

            inset = 0;
            window.SetTopInsetProvider([&](const RECT& bounds) {
                return EqualRect(&bounds, &monitor.bounds) ? inset : 0;
            });
            window.Settle();
            Pump(30);
            window.Settle();
            RECT plain{};
            Check(GetWindowRect(hwnd, &plain), "read island bounds without top bar");
            Check(plain.top == margin && floating.top - plain.top == 32,
                  "removing the top bar returns the capsule to the monitor top margin");
        }
        CoUninitialize();
        Gdiplus::GdiplusShutdown(token);
    });
    runner.join();
    const BOOL closed = CloseDesktop(desktop);
    if (!ok) { std::cerr << "FAIL: fixture setup\n"; return 1; }
    Check(closed != FALSE, "close isolated desktop");
    std::cout << "ISLAND_TOP_INSET_PASS floatClear=32 tuckedSliverBelowBar=verified\n";
    return 0;
}