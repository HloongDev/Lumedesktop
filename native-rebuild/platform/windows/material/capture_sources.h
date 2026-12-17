#pragma once
#include "../lume_window_ids.h"

namespace lume_glass {

// Native glass feeds are resolved before this check. A tool-window style by
// itself does not rule out useful backgrounds (including ordinary palettes).
inline bool CaptureWindowEligible(const wchar_t* name, bool sameProcess, bool widget) noexcept {
    using namespace lume::window_ids;
    // Only FindDesktopHost can select an Explorer host. During an Explorer
    // restart GetShellWindow can be null even while old hosts still exist.
    if (wcscmp(name, L"Progman") == 0 || wcscmp(name, L"WorkerW") == 0 ||
        wcscmp(name, L"SHELLDLL_DefView") == 0 ||
        wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0 ||
        wcscmp(name, L"LumeNativeGlassSurfaceV3") == 0 || wcscmp(name, GlassSurfaceClass) == 0)
        return false;
    return !sameProcess || (!widget && !HasDesktopClassPrefix(name) &&
        wcscmp(name, WidgetDisplayClass) != 0);
}

inline bool CaptureDesktopEligible(LONG extended) noexcept {
    return !(extended & WS_EX_NOREDIRECTIONBITMAP);
}

} // namespace lume_glass
