#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <cstdint>
#include <cwchar>

namespace lume_glass {

// Only the top-level Explorer host is a capture target. The child identifies
// the wallpaper currently visible on this monitor, not the capture bounds.
struct WallpaperLayer {
    HWND host{}, player{};
    RECT bounds{};
    explicit operator bool() const noexcept { return host && player; }
};

namespace wallpaper_layer {
inline DWORD Process(HWND window) noexcept {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid;
}

inline bool ClassIs(HWND window, const wchar_t* expected) noexcept {
    wchar_t name[64]{};
    return GetClassNameW(window, name, ARRAYSIZE(name)) && !std::wcscmp(name, expected);
}

inline bool Visible(HWND window, RECT& bounds) noexcept {
    if (!IsWindowVisible(window) || IsIconic(window) ||
        !GetWindowRect(window, &bounds) || IsRectEmpty(&bounds)) return false;
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_LAYERED) {
        // WS_EX_TRANSPARENT on its own is common on click-through players.
        COLORREF key{};
        BYTE alpha{};
        DWORD flags{};
        if (GetLayeredWindowAttributes(window, &key, &alpha, &flags) &&
            (flags & LWA_ALPHA) && !alpha) return false;
    }
    RECT region{};
    if (GetWindowRgnBox(window, &region) == NULLREGION) return false;
    DWORD cloaked = 0;
    return FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
}

inline bool Covers(RECT area, RECT monitor) noexcept {
    RECT overlap{};
    if (!IntersectRect(&overlap, &area, &monitor)) return false;
    // Allow small insets (for example the taskbar), never a narrow widget or
    // the few pixels of an adjacent display that happen to cross this seam.
    const auto enough = [](std::int64_t first, std::int64_t last,
                           std::int64_t start, std::int64_t end) {
        return (last - first) * 10 >= (end - start) * 9;
    };
    return enough(overlap.left, overlap.right, monitor.left, monitor.right) &&
           enough(overlap.top, overlap.bottom, monitor.top, monitor.bottom);
}

template<class ProcessOf>
WallpaperLayer Resolve(HWND iconHost, RECT monitor, DWORD shell, ProcessOf processOf) noexcept {
    RECT bounds{}, contained{};
    if (!shell || !iconHost || IsRectEmpty(&monitor) || processOf(iconHost) != shell ||
        GetAncestor(iconHost, GA_ROOT) != iconHost ||
        !(ClassIs(iconHost, L"Progman") || ClassIs(iconHost, L"WorkerW")) ||
        !Visible(iconHost, bounds) || !IntersectRect(&contained, &monitor, &bounds) ||
        !EqualRect(&contained, &monitor)) return {};
    const auto icons = FindWindowExW(iconHost, nullptr, L"SHELLDLL_DefView", nullptr);
    if (!icons || processOf(icons) != shell) return {};

    // Walk only siblings below the icon view, or children of the dedicated
    // background WorkerW. Never descend into the icon tree or an application.
    const auto firstPlayer = [&](HWND parent, HWND first, bool allowWorker) {
        for (auto child = first; child; child = GetWindow(child, GW_HWNDNEXT)) {
            RECT rect{};
            if (GetParent(child) != parent || !Visible(child, rect) || !Covers(rect, monitor)) continue;
            const auto pid = processOf(child);
            if (pid && pid != shell) return child;
            if (!allowWorker || pid != shell || !ClassIs(child, L"WorkerW") ||
                FindWindowExW(child, nullptr, L"SHELLDLL_DefView", nullptr)) continue;
            for (auto nested = GetWindow(child, GW_CHILD); nested; nested = GetWindow(nested, GW_HWNDNEXT)) {
                RECT clipped{};
                const auto owner = processOf(nested);
                if (owner && owner != shell && GetParent(nested) == child && Visible(nested, clipped) &&
                    IntersectRect(&clipped, &clipped, &rect) && Covers(clipped, monitor)) return nested;
            }
        }
        return HWND{};
    };
    const auto selected = [&](HWND host, HWND player) -> WallpaperLayer {
        // Our own foreground wallpaper already has a sign-in still. Do not
        // mistake a third-party window behind it for the visible wallpaper.
        const auto pid = processOf(player);
        if (!pid || pid == shell || pid == GetCurrentProcessId() ||
            processOf(host) != shell || GetAncestor(player, GA_ROOT) != host) return {};
        return {host, player, bounds};
    };
    if (auto player = firstPlayer(iconHost, GetWindow(icons, GW_HWNDNEXT), true))
        return selected(iconHost, player);

    // Split desktop: only the first matching full-size Explorer WorkerW is
    // the wallpaper host, even if another one behind it still has children.
    for (auto worker = FindWindowExW(nullptr, iconHost, L"WorkerW", nullptr); worker;
         worker = FindWindowExW(nullptr, worker, L"WorkerW", nullptr)) {
        RECT area{};
        if (processOf(worker) != shell || !Visible(worker, area) || !EqualRect(&area, &bounds) ||
            FindWindowExW(worker, nullptr, L"SHELLDLL_DefView", nullptr)) continue;
        if (auto player = firstPlayer(worker, GetWindow(worker, GW_CHILD), false))
            return selected(worker, player);
        break;
    }
    return {};
}
} // namespace wallpaper_layer

inline WallpaperLayer FindWallpaperLayer(HWND iconHost, RECT monitor) noexcept {
    return wallpaper_layer::Resolve(iconHost, monitor, wallpaper_layer::Process(GetShellWindow()),
                                    wallpaper_layer::Process);
}
} // namespace lume_glass
