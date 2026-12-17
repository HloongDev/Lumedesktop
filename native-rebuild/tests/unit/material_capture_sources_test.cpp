#include "platform/windows/material/capture_sources.h"
#include <cstdlib>
#include <iostream>

namespace {
void Expect(bool ok, const char* reason) {
    if (!ok) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
}

int main() {
    using namespace lume_glass;
    for (const auto* name : {L"LumeNativeDesktopWidget", L"LumeNativeDesktopCalendar",
                             L"LumeWidgetDisplaySurface", L"LumeSharedMaterialSurfaceV1"}) {
        Expect(!CaptureWindowEligible(name, true, false), "own foregrounds cannot enter WGC");
    }
    Expect(!CaptureWindowEligible(L"STATIC", true, true), "widget properties cover private foreground classes");
    for (const auto* name : {L"Progman", L"WorkerW", L"SHELLDLL_DefView"})
        Expect(!CaptureWindowEligible(name, false, false), "a rebuilding shell cannot bypass the desktop check");
    Expect(!CaptureWindowEligible(L"Shell_TrayWnd", false, false), "ignore Explorer taskbar");
    Expect(!CaptureWindowEligible(L"Shell_SecondaryTrayWnd", false, false), "ignore secondary taskbars");
    Expect(CaptureWindowEligible(L"STATIC", true, false), "ordinary same-process backgrounds still work");
    Expect(CaptureWindowEligible(L"ApplicationFrameWindow", false, false), "normal apps remain eligible");
    Expect(!CaptureDesktopEligible(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP),
           "never activate a raised desktop host without a redirected bitmap");
    Expect(CaptureDesktopEligible(WS_EX_TOOLWINDOW), "a composited desktop can still deliver the icons");
    std::cout << "PASS material capture source eligibility\n";
}
