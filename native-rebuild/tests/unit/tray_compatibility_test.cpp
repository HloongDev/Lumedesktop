#include "platform/windows/control_center/tray_chevron.h"
#include "platform/windows/control_center/tray_geometry.h"
#include <cstdlib>
#include <iostream>

using namespace lume::platform::windows::control_center;
namespace {
void Require(bool ok, int line) {
    if (!ok) {
        std::cerr << "Tray compatibility failure at line " << line << '\n';
        std::exit(1);
    }
}
#define Check(condition) Require((condition), __LINE__)

void ClassicToolbar() {
    // Model the Windows 10 child hierarchy under a hidden parent. These
    // controls belong to this process and never interact with Explorer.
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"TrayNotifyWnd";
    cls.lpfnWndProc = DefWindowProcW;
    Check(RegisterClassW(&cls) != 0);
    auto make = [&](HWND parent, const wchar_t* name, const wchar_t* text, DWORD style) {
        return CreateWindowExW(0, name, text, style, 0, 0, 50, 32, parent, nullptr, cls.hInstance, nullptr);
    };
    const auto bar = make(nullptr, L"STATIC", L"", WS_POPUP);
    const auto area = make(bar, cls.lpszClassName, L"", WS_CHILD | WS_VISIBLE);
    const auto button = make(area, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW);
    Check(bar && area && button && !IsWindowVisible(button));
    Check(Win10Chevron(bar) == button);
    const auto other = make(area, L"BUTTON", L"", WS_CHILD | WS_VISIBLE);
    Check(other && !Win10Chevron(bar));
    Check(SetWindowTextW(button, L"Show hidden icons") && Win10Chevron(bar) == button);
    EnableWindow(button, FALSE);
    Check(!Win10Chevron(bar));
    Check(DestroyWindow(bar));
    Check(UnregisterClassW(cls.lpszClassName, cls.hInstance));
}

void Selection() {
    const TrayChevronCandidate app{50, 90, L"NotifyItemIcon", true, true, false};
    const TrayChevronCandidate ime{100, 140, L"SystemTrayIcon", false, true, false};
    auto arrow = TrayChevronCandidate{0, 40, L"SystemTrayIcon", false, true, false};
    Check(ChooseTrayChevron({ime, app, arrow}) == 2);
    Check(ChooseTrayChevron({ime, app, arrow}, true) == 0);
    Check(ChooseTrayChevron({ime, arrow}) < 0);
    Check(ChooseTrayChevron({ime, app}) < 0);
    Check(ChooseTrayChevron({app, arrow, {-50, -10, L"SystemTrayIcon", false, true, false}}) < 0);
    Check(ChooseTrayChevron({{0, 40, L"NotifyItemIcon", false, true, true}}) < 0);
    for (const auto caption : {L"显示隐藏的图标", L"顯示隱藏的圖示", L"Show hidden icons"}) {
        arrow.namedChevron = IsTrayChevronName(caption);
        Check(ChooseTrayChevron({ime, arrow}) == 1);
    }
    Check(!IsTrayChevronName(L"Show hidden icons.exe"));
    Check(ChooseTrayChevron({arrow, arrow}) < 0);
    arrow.enabled = false;
    Check(ChooseTrayChevron({app, arrow, ime}) < 0);
}

void Placement() {
    using Side = TrayPlacement;
    const RECT work{-1920, -1040, 0, 0};
    const POINT anchor{-960, -520};
    const auto test = [&](Side side, LONG x, LONG y) {
        const auto p = TrayOrigin(anchor, side, work, 301, 197);
        Check(p.x == x && p.y == y);
    };
    test(Side::Above, -1110, -717);
    test(Side::Below, -1110, -520);
    test(Side::Left, -1261, -618);
    test(Side::Right, -960, -618);
    // New size after a per-monitor DPI transition; the right and bottom
    // edges must both stay inside the usable part of the second monitor.
    for (const auto scale : {96, 120, 144, 192}) {
        const LONG w = MulDiv(260, scale, 96), h = MulDiv(180, scale, 96);
        const auto p = TrayOrigin({3690, 1020}, Side::Below, {1920, 30, 3700, 1000}, w, h);
        Check(p.x + w == 3700 && p.y + h == 1000);
    }
    const auto large = TrayOrigin(anchor, Side::Above, work, 2200, 1300);
    Check(large.x == work.left && large.y == work.top);
}

void TooltipAvoidance() {
    const LONG_PTR xamlTip = WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST;
    Check(IsTrayOverflowTooltipStyle(xamlTip, L"Xaml_WindowedPopupClass"));
    Check(!IsTrayOverflowTooltipStyle(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST,
        L"Xaml_WindowedPopupClass"));
    Check(IsTrayOverflowTooltipStyle(WS_EX_TOPMOST, L"tooltips_class32"));
    Check(!IsTrayOverflowTooltipStyle(WS_EX_NOACTIVATE | WS_EX_TOPMOST, L"#32768"));
    const LONG_PTR clickThrough = ClickThroughTooltipExStyle(xamlTip);
    Check((clickThrough & WS_EX_LAYERED) != 0 && (clickThrough & WS_EX_TRANSPARENT) != 0 &&
          (clickThrough & WS_EX_NOREDIRECTIONBITMAP) != 0 && (clickThrough & WS_EX_NOACTIVATE) != 0);
    Check(ClickThroughTooltipExStyle(clickThrough) == clickThrough);
}
}
int main() {
    ClassicToolbar();
    Selection();
    Placement();
    TooltipAvoidance();
    std::cout << "PASS: tray button ambiguity, RTL, localization, placement and tooltip avoidance\n";
}
