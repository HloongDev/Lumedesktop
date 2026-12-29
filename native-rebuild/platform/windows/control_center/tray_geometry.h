#pragma once
#include "platform/windows/control_center/system_controls.h"
#include <algorithm>
#include <string_view>

namespace lume::platform::windows::control_center {
// Work in physical screen coordinates, including monitors left/above primary.
// Explorer owns the size. Recompute from its actual bounds after a DPI change.
inline POINT TrayOrigin(POINT anchor, TrayPlacement placement, RECT work, LONG width, LONG height) {
    const LONG left = placement == TrayPlacement::Left ? anchor.x - width :
        placement == TrayPlacement::Right ? anchor.x : anchor.x - width / 2;
    const LONG top = placement == TrayPlacement::Above ? anchor.y - height :
        placement == TrayPlacement::Below ? anchor.y : anchor.y - height / 2;
    return {std::clamp(left, work.left, std::max(work.left, work.right - width)),
            std::clamp(top, work.top, std::max(work.top, work.bottom - height))};
}

// Identify non-interactive Explorer tooltip popups so interactive context menus
// (#32768 or activatable XAML flyouts) are never modified.
inline bool IsTrayOverflowTooltipStyle(LONG_PTR exStyle, std::wstring_view className) noexcept {
    if (className == L"tooltips_class32") return true;
    return className == L"Xaml_WindowedPopupClass" && (exStyle & WS_EX_NOACTIVATE) != 0;
}

// Non-interactive WinUI XAML tooltips (WS_EX_NOREDIRECTIONBITMAP) require both
// WS_EX_LAYERED and WS_EX_TRANSPARENT so mouse hover and clicks pass straight
// through to the tray icons underneath without breaking DirectComposition.
inline LONG_PTR ClickThroughTooltipExStyle(LONG_PTR exStyle) noexcept {
    return exStyle | WS_EX_LAYERED | WS_EX_TRANSPARENT;
}
}
