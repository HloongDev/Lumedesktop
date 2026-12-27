#pragma once
#include <windows.h>
#include "platform/windows/desktop_host.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <cwchar>

namespace lume::platform::windows::desktop_level {
// Desktop widgets sit directly above Explorer's desktop host. That host can
// change after a widget was shown: a late desktop during boot, a wallpaper's
// 0x052C WorkerW split on Win10/early Win11, or an Explorer restart. Widgets
// restack themselves when they receive Message().
inline UINT Message() {
    static const UINT message = RegisterWindowMessageW(L"Lume.DesktopLevel.v1");
    return message;
}
// Explorer's control-message sink. Folder windows and file dialogs parent
// their icon view to one, and while they navigate it is briefly a top-level
// window: hidden near the top of the z-order, or visible with nonempty bounds.
// It is neither the desktop nor an application, so it must never become an
// anchor for moving visible desktop content.
inline bool NotificationSink(HWND window) {
    wchar_t name[32]{};
    return GetClassNameW(window,name,32) && wcscmp(name,L"CtrlNotifySink")==0;
}
// Explorer keeps the desktop's icon view in Progman or a WorkerW. Any other
// top-level window that parents a SHELLDLL_DefView (a navigating folder
// window's sink, an old-style file dialog) is not the desktop: taken for it,
// widgets and the Dock restack above that window, over every application.
// A window of this process may stand in for the host: isolated tests have no
// Explorer of their own.
inline bool HostsDesktopIcons(HWND window) {
    // Class-name comparison: FindWindowExW cannot match a SHELLDLL_DefView
    // registered in the local atom range (Windows 11 26H2, build 26300).
    if (!lume::platform::windows::HasDesktopIconView(window) || NotificationSink(window)) return false;
    DWORD pid = 0, shell = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId()) return true;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    wchar_t name[16]{};
    return shell && pid == shell && GetClassNameW(window, name, 16) &&
        (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}
inline HWND Host() {
    HWND host = nullptr;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        if (!HostsDesktopIcons(window)) return TRUE;
        *reinterpret_cast<HWND*>(out) = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&host));
    // Before the icon view exists, stay above the shell window: HWND_BOTTOM
    // would leave the widget behind Progman once Explorer finishes starting.
    return host ? host : GetShellWindow();
}
inline bool IsDesktopWidget(HWND window) {
    if (GetPropW(window, lume::window_ids::DesktopWidgetProp)) return true;
    wchar_t name[64]{};
    return GetClassNameW(window, name, 64) && lume::window_ids::HasDesktopClassPrefix(name);
}
// The widget a glass surface or click-through display window draws for.
inline HWND SurfaceOwner(HWND window) {
    if (const auto owner = GetPropW(window, lume::window_ids::GlassSurfaceOwnerProp)) return reinterpret_cast<HWND>(owner);
    return reinterpret_cast<HWND>(GetPropW(window, lume::window_ids::DesktopCompanionOwnerProp));
}
// Lume's desktop layer: its widgets, their glass surfaces and display
// windows, which sit right below each owner. Hidden windows do not separate the layer.
inline bool InDesktopLayer(HWND window) {
    if (!IsWindowVisible(window)) return true;
    // Another Lume process counts too: taken for applications, two instances
    // would keep pushing their widgets below each other.
    if (IsDesktopWidget(window)) return true;
    const HWND owner = SurfaceOwner(window);
    return owner && IsDesktopWidget(owner);
}
inline bool AtBottom(HWND window) { return GetPropW(window, lume::window_ids::DesktopBottomProp) != nullptr; }
// Fixed bands inside the desktop layer, bottom to top: decorations that only
// show (the spectrum), ordinary widgets, the icon organizer, the Dock. A click
// reorders windows within a band only, so a widget never covers the icons or
// the Dock it happens to overlap. Surfaces share their owner's band.
enum class Band { Bottom = 0, Widget = 1, Shelf = 2, Dock = 3 };
inline Band BandOf(HWND window) {
    if (const HWND owner = SurfaceOwner(window)) window = owner;
    if (AtBottom(window)) return Band::Bottom;
    if (lume::window_ids::IsClass(window, lume::window_ids::DockIconsClass) ||
        lume::window_ids::IsClass(window, lume::window_ids::DockBarClass)) return Band::Dock;
    if (GetPropW(window, lume::window_ids::DesktopShelfProp)) return Band::Shelf;
    return Band::Widget;
}
// The window itself or one of its own surfaces.
inline bool SameFamily(HWND window, HWND other) { return other == window || SurfaceOwner(other) == window; }
// The lowest visible window of a higher band in the layer above `host`: a
// window of `window`'s band belongs directly below it (and its surfaces).
inline HWND BandCeiling(HWND window, HWND host) {
    if (!host) return nullptr;
    const auto band = BandOf(window);
    for (HWND above = GetWindow(host, GW_HWNDPREV); above && InDesktopLayer(above); above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || SameFamily(window, above)) continue;
        if (BandOf(above) > band) return above;
    }
    return nullptr;
}
// A window of a higher band lies below `window` inside the layer.
inline bool BandViolated(HWND window, HWND host) {
    if (!host) return false;
    const auto band = BandOf(window);
    for (HWND above = GetWindow(host, GW_HWNDPREV); above && above != window && InDesktopLayer(above);
         above = GetWindow(above, GW_HWNDPREV))
        if (IsWindowVisible(above) && !SameFamily(window, above) && BandOf(above) > band) return true;
    return false;
}
// An application window (Lume's manager included) lies over part of `window`.
inline bool CoveredByApplication(HWND window) {
    RECT bounds{};
    if (!GetWindowRect(window, &bounds)) return false;
    for (HWND above = GetWindow(window, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above) || InDesktopLayer(above)) continue;
        if (GetWindowLongW(above, GWL_EXSTYLE) & (WS_EX_TOPMOST | WS_EX_TRANSPARENT)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(above, &pid);
        // A widget's own popups (menu, editor) and glass do not cover it.
        if (pid == GetCurrentProcessId() && (GetWindow(above, GW_OWNER) == window || SurfaceOwner(above))) continue;
        RECT other{}, overlap{};
        if (GetWindowRect(above, &other) && IntersectRect(&overlap, &bounds, &other)) return true;
    }
    return false;
}
inline bool Above(HWND window, HWND other) {
    if (!window || !other) return false;
    for (HWND below = GetWindow(window, GW_HWNDNEXT); below; below = GetWindow(below, GW_HWNDNEXT))
        if (below == other) return true;
    return false;
}
inline thread_local HWND foregroundDesktop = nullptr;
inline bool IsDesktopForegroundWindow(HWND window, HWND host) {
    if (!window || !host) return false;
    if (window == host || GetAncestor(window, GA_ROOT) == host) return true;
    DWORD shellPid = 0, hostPid = 0, windowPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    GetWindowThreadProcessId(host, &hostPid);
    GetWindowThreadProcessId(window, &windowPid);
    wchar_t name[32]{};
    return shellPid && shellPid == hostPid && shellPid == windowPid &&
        GetClassNameW(window, name, 32) && (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}
inline bool OwnDesktopInteraction(HWND window) {
    window=GetAncestor(window,GA_ROOT);
    for(unsigned depth=0;window&&depth<16;++depth) {
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        if(pid!=GetCurrentProcessId())return false;
        const auto found=window_layer::windows.find(window);
        if(found!=window_layer::windows.end()) {
            if(window_layer::ResidentDesktop(found->second))return true;
            if(found->second.owner){window=found->second.owner;continue;}
        }
        if(IsDesktopWidget(window))return true;
        wchar_t name[64]{};
        if (GetClassNameW(window, name, 64) && wcscmp(name, lume::window_ids::LaunchpadClass) == 0) return true;
        const HWND surfaceOwner=SurfaceOwner(window);
        window=surfaceOwner?surfaceOwner:GetWindow(window,GW_OWNER);
    }
    return false;
}
inline bool IsDesktopInteractionForeground(HWND window,HWND host) {
    // Widget menus and the launchpad keep an existing desktop interaction
    // without bringing back applications that Explorer covered with Win+D.
    // They can also open while an application covers the desktop.
    return IsDesktopForegroundWindow(window,host)||
        (host&&foregroundDesktop==host&&OwnDesktopInteraction(window));
}
inline bool DesktopForeground(HWND host = Host()) {
    const HWND foreground = GetForegroundWindow();
    if (!host) return false;
    return foregroundDesktop == host || IsDesktopForegroundWindow(foreground, host);
}
// Explorer can temporarily rise above the manager during desktop transitions.
// The manager remains a ceiling even when it is below the selected host.
inline HWND ManagerCeiling() {
    HWND result = nullptr;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window)) return TRUE;
        wchar_t name[64]{};
        if (GetClassNameW(window, name, 64) && wcscmp(name, lume::window_ids::ManagerClass) == 0)
            *reinterpret_cast<HWND*>(out) = window;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    if (!result) return nullptr;
    const HWND manager = result;
    for (HWND below = GetWindow(manager, GW_HWNDNEXT); below; below = GetWindow(below, GW_HWNDNEXT))
        if (IsWindowVisible(below) && GetPropW(below, lume::window_ids::GlassSurfaceOwnerProp) == manager) result = below;
    return result;
}
// Every normal application is a ceiling, including one Explorer temporarily
// moved below the desktop host. Never exempt an entire process: manager windows
// in this process must still cover its desktop widgets.
inline HWND ApplicationCeiling(HWND host) {
    struct Scan { HWND host, last; bool desktop; } scan{host, nullptr, DesktopForeground(host)};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Scan*>(data);
        if (s.desktop && window == s.host) return FALSE;
        if (window == s.host || !IsWindowVisible(window) || IsIconic(window) || InDesktopLayer(window) ||
            window_layer::DesktopFamily(window) || window_layer::ShellDesktop(window) || NotificationSink(window) ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) return TRUE;
        DWORD cloak = 0; RECT bounds{};
        if (!GetWindowRect(window, &bounds) || IsRectEmpty(&bounds) ||
            (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloak, sizeof(cloak))) && cloak)) return TRUE;
        s.last = window; return TRUE;
    }, reinterpret_cast<LPARAM>(&scan));
    return scan.last;
}
// Directly below a widget: its display window, then its glass.
inline void KeepOwnedGlassBelow(HWND owner) {
    struct Search { HWND owner, glass, display; } search{owner, nullptr, nullptr};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& result = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId()) return TRUE;
        if (!result.glass && GetPropW(window, lume::window_ids::GlassSurfaceOwnerProp) == result.owner) result.glass = window;
        if (!result.display && GetPropW(window, lume::window_ids::DesktopCompanionOwnerProp) == result.owner)
            result.display = window;
        return !(result.glass && result.display);
    }, reinterpret_cast<LPARAM>(&search));
    HWND above = owner;
    for (const HWND surface : {search.display, search.glass}) {
        if (!surface || !IsWindowVisible(surface)) continue;
        if (GetWindow(above, GW_HWNDNEXT) != surface) {
            const bool otherThread = GetWindowThreadProcessId(surface, nullptr) != GetCurrentThreadId();
            if (surface == search.glass && otherThread) {
                // WGC can block this worker in a compositor RPC. Waiting for
                // its window procedure here freezes every desktop component.
                // The worker resolves its current family order when it resumes;
                // repeated Explorer events leave at most one request queued.
                if (!GetPropW(surface, lume::window_ids::GlassRestackPendingProp)) {
                    const bool marked = SetPropW(surface, lume::window_ids::GlassRestackPendingProp,
                        reinterpret_cast<HANDLE>(1)) != FALSE;
                    if (!PostMessageW(surface, lume::window_ids::GlassRestackMessage, 0, 0) && marked)
                        RemovePropW(surface, lume::window_ids::GlassRestackPendingProp);
                }
            } else {
                SetWindowPos(surface, above, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                    (otherThread ? SWP_ASYNCWINDOWPOS : 0));
            }
        }
        above = surface;
    }
}
// Set while Place() restacks, so Changing() lets that move through.
inline thread_local HWND placingWindow = nullptr;
// Retained for existing callers; selection never grants cross-application order.
inline thread_local HWND selectedWidget = nullptr;
inline void RequestAll(bool immediate = false);
// Ignore implicit activation/owned-popup reorders. Place() and a direct
// Select() authorize only their own HWND, including during nested messages.
inline void Changing(LPARAM l) {
    auto* position = reinterpret_cast<WINDOWPOS*>(l);
    if (position && position->hwnd != placingWindow && !(position->flags & SWP_NOZORDER))
        position->flags |= SWP_NOZORDER;
}
// An owned popup (search box, title editor) sits directly above its owner,
// not at the top of the Z-order where it would float over other programs.
inline void KeepAbove(HWND popup, HWND owner) {
    const HWND above = GetWindow(owner, GW_HWNDPREV);
    if (above != popup)
        SetWindowPos(popup, above ? above : HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
struct PlacementScope {
    HWND previous;
    explicit PlacementScope(HWND current) : previous(placingWindow) { placingWindow = current; }
    ~PlacementScope() { placingWindow = previous; }
};
// raise: move to the top of the window's band even when it already sits in it.
inline void Place(HWND window, bool show, bool raise = false);
// A click only changes order inside the desktop band, never above applications.
inline void Select(HWND window) {
    if (!IsDesktopWidget(window) || !IsWindowVisible(window) || AtBottom(window)) return;
    selectedWidget = window;
    Place(window, false, true);
}
// A click on a Lume desktop surface that is not a widget (the Dock): a widget
// lifted over an application returns to the desktop layer.
inline void Deselect() {
    if (!selectedWidget) return;
    selectedWidget = nullptr;
    RequestAll();
}
inline void ManagerSelected() {
    selectedWidget = nullptr;
    RequestAll();
}
inline void Forget(HWND window) {
    if (selectedWidget == window) selectedWidget = nullptr;
}
// A hidden, unowned normal window gives desktop restorations a concrete
// insert-after sibling even when Explorer is the highest non-topmost window.
// Creation places a top-level window at the top of its normal band without
// showing or activating it. Keep it until Explorer moves above it; recreating
// it after every placement would feed the Dock's create/destroy event hooks.
class DesktopPlacementAnchor {
public:
    ~DesktopPlacementAnchor() { Reset(); }
    HWND Get() const { return window_; }
    void Reset() {
        const HWND old = window_; window_ = nullptr;
        if (old && IsWindow(old) && GetWindowThreadProcessId(old, nullptr) == GetCurrentThreadId())
            DestroyWindow(old);
    }
    HWND AboveHost(HWND host) {
        if (!host || !IsWindow(host)) return nullptr;
        if (Valid(host)) return window_;
        if (!Owned()) {
            Reset();
            window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC",
                L"Lume desktop placement anchor", WS_POPUP | WS_DISABLED,
                0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        }
        // Show Desktop (Win+D) raises Explorer to the top of the normal band,
        // and a window this background process creates or raises with
        // HWND_TOP stays below it. Leaving the topmost band is always honoured
        // and lands at the top of the normal band: above the raised desktop.
        if (Owned() && !Valid(host)) {
            constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, flags);
            SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
        }
        if (!Valid(host)) Reset();
        return window_;
    }
private:
    bool Owned() const {
        return window_ && IsWindow(window_) && GetWindowThreadProcessId(window_, nullptr) == GetCurrentThreadId();
    }
    bool Valid(HWND host) const {
        return window_ && IsWindow(window_) &&
            GetWindowThreadProcessId(window_, nullptr) == GetCurrentThreadId() &&
            !IsWindowVisible(window_) && !GetWindow(window_, GW_OWNER) &&
            !(GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) && Above(window_, host);
    }
    HWND window_ = nullptr;
};
inline thread_local DesktopPlacementAnchor desktopPlacementAnchor;
// Placement is a z-order request. Windows refuses it when the insert-after
// window belongs to a higher-integrity or protected process (a system overlay
// sitting right above the desktop), and the refusal covers the whole call --
// including its show -- with ERROR_ACCESS_DENIED. Fall back to the desktop
// host only. If that also fails, hide instead of trying higher applications.
inline bool RequestPlacement(HWND window, HWND anchor, UINT flags, HWND host) {
    if(anchor&&anchor!=HWND_BOTTOM&&anchor!=HWND_TOPMOST&&anchor!=HWND_NOTOPMOST&&
       (GetWindowLongPtrW(anchor,GWL_EXSTYLE)&WS_EX_TOPMOST)) {
        const HWND ceiling=ApplicationCeiling(host);
        anchor=ceiling?ceiling:HWND_TOP;
    }
    if (!(flags & SWP_NOZORDER) && anchor == HWND_TOP && host && DesktopForeground(host)) {
        if (const HWND ceiling = ApplicationCeiling(host)) anchor = ceiling;
        else if (const HWND sibling = desktopPlacementAnchor.AboveHost(host)) {
            // Creating the sibling can dispatch messages. A newly raised app
            // remains the upper boundary even if desktop state changed meanwhile.
            const HWND currentCeiling = ApplicationCeiling(host);
            anchor = currentCeiling ? currentCeiling : sibling;
        }
    }
    if (SetWindowPos(window, anchor, 0, 0, 0, 0, flags)) return true;
    // The desktop host keeps the window in its own layer (below applications),
    // so it is the correct fallback; walking up would insert the widget under
    // some application and leave it above the ones below that.
    if (host && host != anchor && SetWindowPos(window, host, 0, 0, 0, 0, flags)) return true;
    // Failure cannot grant permission to rise above a protected/system anchor.
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, (flags & ~SWP_SHOWWINDOW) | SWP_HIDEWINDOW);
    return false;
}
inline void Place(HWND window, bool show, bool raise) {
    PlacementScope scope(window);
    if(show&&window_layer::Suppressed(window))window_layer::WantVisible(window);
    if (window_layer::Suppressed(window)) return;
    // Calendar/weather own even-hidden topmost tooltip windows. Windows must
    // not reorder that owner group as a side effect of moving a glass/widget.
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                       (show ? SWP_SHOWWINDOW : 0);
    const HWND host = Host();
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, flags & ~SWP_SHOWWINDOW);
    HWND ceiling = ApplicationCeiling(host);
    if(selectedWidget && selectedWidget!=window && IsWindowVisible(selectedWidget) &&
       BandOf(selectedWidget)==BandOf(window) && (!ceiling || !Above(selectedWidget,ceiling)))ceiling=selectedWidget;
    // Show Desktop (Win+D, taskbar corner) raises Explorer above still-visible
    // application windows. Those covered windows are no longer a ceiling until
    // an app is restored, even while another shell surface (tray overflow,
    // Alt+Tab) holds the foreground. Otherwise leaving the desktop foreground
    // would insert desktop components below the raised host.
    if (DesktopForeground(host) && Above(host, ceiling)) ceiling = nullptr;
    if (!host) { RequestPlacement(window, HWND_BOTTOM, flags, nullptr); KeepOwnedGlassBelow(window); return; }
    if (AtBottom(window)) {
        // Right below the lowest of Lume's other desktop windows (Dock, widgets,
        // their glass), found walking up from the host. Inserting after one of
        // our own windows cannot be refused; inserting after a foreign window
        // above the host (a wallpaper or overlay) can be, and the usual
        // walk-up fallback would then lift this clear window over the Dock and
        // even over applications. Stop at the first application window.
        HWND anchor = nullptr, first = nullptr;
        for (HWND above = GetWindow(host, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            if (SameFamily(window, above)) continue;
            if (!IsWindowVisible(above)) continue;
            if (!first) first = above;
            DWORD pid = 0;
            GetWindowThreadProcessId(above, &pid);
            if (pid == GetCurrentProcessId()) {
                if (InDesktopLayer(above)) { anchor = above; break; }
                continue;
            }
            if ((GetWindowLongW(above, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) break;
        }
        if (!anchor) anchor = first;
        if (ceiling && (!anchor || Above(anchor, ceiling))) anchor = ceiling;
        // Already directly below the anchor: leave the order alone.
        HWND below = anchor ? GetWindow(anchor, GW_HWNDNEXT) : nullptr;
        while (below && below != window && !IsWindowVisible(below)) below = GetWindow(below, GW_HWNDNEXT);
        if (!anchor || below == window) {
            if (show) RequestPlacement(window, nullptr, flags | SWP_NOZORDER, host);
            KeepOwnedGlassBelow(window);
            return;
        }
        // Never fall back to a higher anchor: keep the order rather than rise.
        RequestPlacement(window, anchor, flags, host);
        KeepOwnedGlassBelow(window);
        return;
    }
    // Already in the layer directly above the host, under every window of a
    // higher band: leave the order alone. Inserting after the window above
    // the host would put the widget below its own glass surface, and the
    // surface would then jump back (flicker).
    const bool reorder = raise || BandViolated(window, host);
    HWND after = GetWindow(host, GW_HWNDPREV);
    for (; after && InDesktopLayer(after); after = GetWindow(after, GW_HWNDPREV)) {
        if (after != window || Above(window, ceiling) || reorder) continue;
        if (show && !IsWindowVisible(window)) {
            // ShowWindow(SW_SHOWNA) raises a hidden top-level window to the
            // top of the normal band. That would put a recovered Dock above
            // the manager even though its layer slot was below it. Show it
            // explicitly below the ceiling (or its previous upper neighbor)
            // instead, so a recovery never changes the layer.
            const HWND anchor = ceiling ? ceiling : GetWindow(window, GW_HWNDPREV);
            RequestPlacement(window, anchor, flags | SWP_SHOWWINDOW, host);
        } else if (show) {
            RequestPlacement(window, nullptr, flags | SWP_NOZORDER, host);
        }
        KeepOwnedGlassBelow(window);
        return;
    }
    // Below a higher band (the organizer, the Dock): directly under its
    // lowest window. Inserting after one of our own windows cannot be refused.
    if (const HWND upper = BandCeiling(window, host); upper && (!ceiling || !Above(upper, ceiling))) {
        RequestPlacement(window, upper, flags, host);
        KeepOwnedGlassBelow(window);
        return;
    }
    // Otherwise join the top of that layer, above every glass surface in it.
    // A non-topmost window cannot be inserted after a topmost one (Windows
    // ignores that); the top of the normal band is the same place.
    if (ceiling && (!after || Above(after, ceiling))) after = ceiling;
    const bool band = !after || (GetWindowLongW(after, GWL_EXSTYLE) & WS_EX_TOPMOST);
    // While the desktop is shown (Win+D, taskbar corner) Explorer holds the
    // foreground and Windows ignores HWND_TOP from a background process, so
    // the widget would stay under the raised desktop. Inserting after the
    // window directly above the host is still honoured.
    RequestPlacement(window, band ? HWND_TOP : after, flags, host);
    KeepOwnedGlassBelow(window);
}
inline thread_local bool restackingDesktop = false;
namespace detail {
inline void RequestAllImpl(bool immediate, HWND (WINAPI* foreground)()) {
    // Explorer may raise the desktop during Win+D before queued widget
    // messages or the fallback timer run. Our own UI-thread windows can
    // repair their order now; never wait on another window/render thread.
    const bool direct = immediate && !restackingDesktop;
    struct Scope {
        bool previous;
        explicit Scope(bool value) : previous(restackingDesktop) { if (value) restackingDesktop = true; }
        ~Scope() { restackingDesktop = previous; }
    } scope(direct);
    struct Request { bool direct; HWND (WINAPI* foreground)(); } request{direct, foreground};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        const auto& request = *reinterpret_cast<Request*>(data);
        DWORD pid = 0;
        const DWORD thread = GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId() || (!IsWindowVisible(window) && !window_layer::WantsDesktop(window)) ||
            !IsDesktopWidget(window)) return TRUE;
        if (request.direct && thread == GetCurrentThreadId() && IsDesktopInteractionForeground(request.foreground(), Host()))
            SendMessageW(window, Message(), 0, 0);
        else PostMessageW(window, Message(), 0, 0);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&request));
}
} // namespace detail
inline void RequestAll(bool immediate) { detail::RequestAllImpl(immediate, &GetForegroundWindow); }

// Taskbar clicks, the tray overflow and the Alt+Tab switcher belong to the
// desktop interaction. While one of them holds the foreground the desktop host
// is still the reference for placement; treating them as an application would
// drop components behind a raised host (and make the shell appear to flicker).
inline bool ShellSurface(HWND window) {
    if (!window) return false;
    const HWND root = GetAncestor(window, GA_ROOT);
    if (!root) return false;
    wchar_t name[48]{};
    if (!GetClassNameW(root, name, 48)) return false;
    const bool taskbar = !wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd");
    const bool overflow = !wcscmp(name, L"NotifyIconOverflowWindow") || !wcscmp(name, L"TopLevelWindowForOverflowXamlIsland");
    const bool switcher = !wcscmp(name, L"MultitaskingViewFrame") || !wcscmp(name, L"XamlExplorerHostIslandWindow") ||
                          !wcscmp(name, L"ForegroundStaging");
    if (!taskbar && !overflow && !switcher) return false;
    DWORD pid = 0, shell = 0;
    GetWindowThreadProcessId(root, &pid);
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    // Alt+Tab and the taskbar always live in the shell process. Explorer's
    // XAML overflow host may be owned by it or by a shell host process, so the
    // unique class name is sufficient there.
    return overflow || (shell && pid == shell);
}
// Explorer's Show Desktop (Win+D) can leave desktop components hidden or
// below the raised host. Briefly showing a transparent foreground window and
// destroying it makes Windows hand the foreground back to the desktop,
// repeating the desktop activation so the ordinary restore path repairs them.
inline bool NeedsDesktopRepair(HWND host) {
    if (!host) return false;
    for (const auto& pair : window_layer::windows) {
        const HWND window = pair.first;
        const auto& entry = pair.second;
        if (!window_layer::ResidentDesktop(entry) || !entry.wanted || entry.suppressed ||
            window_layer::Suppressed(window) || !IsWindow(window)) continue;
        if (!IsWindowVisible(window) || IsIconic(window) || !Above(window, host)) return true;
    }
    return false;
}
// True while no visible normal application window covers the desktop host.
inline bool DesktopShown(HWND host) {
    if (!host || !IsWindowVisible(host)) return false;
    for (HWND above = GetWindow(host, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above) || InDesktopLayer(above) ||
            window_layer::ShellDesktop(above) || NotificationSink(above) ||
            (GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        return false;
    }
    return true;
}
inline HWND CreateTransparentWindow() {
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT,
        L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (window) SetLayeredWindowAttributes(window, 0, 0, LWA_ALPHA);
    return window;
}
inline void ActivateTransparentWindow(HWND window) {
    if (!window) return;
    ShowWindow(window, SW_SHOWNOACTIVATE);
    const HWND foreground = GetForegroundWindow();
    const DWORD foregroundThread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD currentThread = GetCurrentThreadId();
    const bool attached = foregroundThread && foregroundThread != currentThread &&
        AttachThreadInput(currentThread, foregroundThread, TRUE);
    BringWindowToTop(window);
    SetForegroundWindow(window);
    if (attached) AttachThreadInput(currentThread, foregroundThread, FALSE);
}

// Watches Explorer for desktop host changes and asks widgets to restack.
// Owned by the UI thread; it relies on that thread's message loop.
class Watcher {
public:
    Watcher() = default;
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;
    ~Watcher() { Stop(); }
    bool Start(HINSTANCE instance, bool protectFullscreen = true) {
        if (window_) return true;
        if (current_) return false;
        WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.hInstance = instance;
        wc.lpfnWndProc = Procedure; wc.lpszClassName = L"LumeDesktopLevelWatch";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        // HWND_MESSAGE would not receive Explorer's TaskbarCreated broadcast.
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
                                  0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (!window_) return false;
        current_ = this;
        window_layer::applicationCeiling=[] { return ApplicationCeiling(Host()); };
        window_layer::desktopForeground=[] { return DesktopForeground(Host()); };
        window_layer::Start(protectFullscreen);
        SetTimer(window_, PolicyTimer, 250, nullptr);
        Hook();
        // A clicked widget is lifted above other windows. Once the user moves on
        // to anything else, it returns to the desktop layer; otherwise closing or
        // minimizing that other window would reveal the widget over the user's work.
        foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, Foreground, 0, 0,
                                          WINEVENT_OUTOFCONTEXT);
        locationHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, Location, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        Sweep();
        return true;
    }
    void Stop() {
        if (current_ == this) {
            window_layer::Stop();
            desktopPlacementAnchor.Reset();
        }
        foregroundDesktop = nullptr;
        if (window_) KillTimer(window_, NudgeTimer);
        nudgePending_ = false;
        if (hook_) { UnhookWinEvent(hook_); hook_ = nullptr; }
        if (foregroundHook_) { UnhookWinEvent(foregroundHook_); foregroundHook_ = nullptr; }
        if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
        if (nudgeWindow_) { DestroyWindow(nudgeWindow_); nudgeWindow_ = nullptr; }
        nudgeReturnPending_ = false;
        nudgeNotBefore_ = 0;
        nudgeAttempts_ = 0;
        if (window_) { DestroyWindow(window_); window_ = nullptr; }
        if (current_ == this) current_ = nullptr;
    }
private:
    static constexpr UINT_PTR SweepTimer = 1, SettleTimer = 2, DesktopTimer = 3, PolicyTimer = 4, NudgeTimer = 5;
    static constexpr UINT PolicyMessage = WM_APP + 0x7d1;
    static constexpr UINT NudgeDelayMs = 180, NudgeHoldMs = 70, NudgeCooldownMs = 600;
    static constexpr unsigned MaxNudgeAttempts = 2;
    static bool DesktopActive(HWND host) {
        return host && IsDesktopInteractionForeground(GetForegroundWindow(), host);
    }
    // A foreign application, including the taskbar, owns the foreground: never
    // pull focus away from it for a desktop repair.
    static bool SafeForDesktopForeground(HWND foreground, HWND nudge) {
        if (!foreground || !IsWindow(foreground) || foreground == nudge) return true;
        DWORD pid = 0;
        GetWindowThreadProcessId(foreground, &pid);
        return pid == GetCurrentProcessId() || window_layer::ShellDesktop(foreground);
    }
    // Queue one transparent-window activation only when desktop components
    // are actually missing while the desktop itself is shown and active.
    void QueueNudge() {
        if (!window_ || nudgeWindow_ || nudgePending_ || GetTickCount64() < nudgeNotBefore_) return;
        const HWND host = Host();
        if (!host || !NeedsDesktopRepair(host)) { nudgeAttempts_ = 0; nudgeNotBefore_ = 0; return; }
        if (nudgeAttempts_ >= MaxNudgeAttempts || !DesktopShown(host) || !DesktopActive(host)) return;
        nudgePending_ = SetTimer(window_, NudgeTimer, NudgeDelayMs, nullptr) != 0;
    }
    void NudgeTick() {
        if (!window_) return;
        if (!nudgeWindow_) {
            nudgePending_ = false;
            const HWND host = Host();
            if (!host || !NeedsDesktopRepair(host)) {
                nudgeAttempts_ = 0; nudgeNotBefore_ = 0; nudgeReturnPending_ = false;
                KillTimer(window_, NudgeTimer);
                return;
            }
            if (nudgeAttempts_ >= MaxNudgeAttempts || GetTickCount64() < nudgeNotBefore_ ||
                !DesktopShown(host) || !DesktopActive(host)) {
                KillTimer(window_, NudgeTimer);
                return;
            }
            const HWND nudge = CreateTransparentWindow();
            if (!nudge) { KillTimer(window_, NudgeTimer); return; }
            nudgeReturnPending_ = false;
            nudgeWindow_ = nudge;
            ++nudgeAttempts_;
            ActivateTransparentWindow(nudge);
            if (GetForegroundWindow() != nudge) {
                nudgeWindow_ = nullptr;
                DestroyWindow(nudge);
                nudgeNotBefore_ = GetTickCount64() + NudgeCooldownMs;
                KillTimer(window_, NudgeTimer);
                return;
            }
            SetTimer(window_, NudgeTimer, NudgeHoldMs, nullptr);
            return;
        }
        const HWND nudge = nudgeWindow_;
        KillTimer(window_, NudgeTimer);
        // Keep the handle marked until destruction finishes so foreground events
        // raised by the helper itself never look like another application.
        nudgeReturnPending_ = true;
        if (IsWindow(nudge)) DestroyWindow(nudge);
        nudgeWindow_ = nullptr;
        // If Windows did not hand the foreground back to the desktop on its
        // own, nudge it there while this process still has activation rights.
        // Never take the foreground from an unrelated application or the taskbar.
        const HWND host = Host();
        const HWND after = GetForegroundWindow();
        if (host && DesktopShown(host) && !IsDesktopInteractionForeground(after, host) &&
            SafeForDesktopForeground(after, nudge)) {
            SetForegroundWindow(host);
        }
        nudgeNotBefore_ = GetTickCount64() + NudgeCooldownMs;
    }
    static void CALLBACK Location(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
        if (current_ && !current_->policyPending_ && object == OBJID_WINDOW && window == GetForegroundWindow())
            current_->policyPending_=PostMessageW(current_->window_, PolicyMessage, 0, 0)!=FALSE;
    }
    // While the desktop is in front, Explorer raises it again without a new
    // foreground change: after Win+D's animation and on every click on the
    // desktop (any monitor). Widgets restack this often until it leaves.
    static constexpr UINT DesktopMs = 250;
    static constexpr UINT SweepMs = 2000, SettleMs = 300, SweepCount = 30;
    static DWORD ShellProcess() {
        DWORD pid = 0;
        if (const auto shell = GetShellWindow()) GetWindowThreadProcessId(shell, &pid);
        return pid;
    }
    void Hook() {
        if (hook_) { UnhookWinEvent(hook_); hook_ = nullptr; }
        hookProcess_ = ShellProcess();
        hook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, nullptr, Event, hookProcess_, 0,
                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    // Startup and Explorer restarts: restack periodically for one minute in
    // case the desktop host appears without a visible top-level show event.
    void Sweep() {
        sweeps_ = 0;
        SetTimer(window_, SweepTimer, SweepMs, nullptr);
        RequestAll();
    }
    static void CALLBACK Event(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG child, DWORD, DWORD) {
        if (!current_ || object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
        if (GetAncestor(window, GA_PARENT) != GetDesktopWindow()) return;
        wchar_t name[16]{};
        if (!GetClassNameW(window, name, 16) || (wcscmp(name, L"WorkerW") && wcscmp(name, L"Progman"))) return;
        if (IsDesktopInteractionForeground(GetForegroundWindow(), Host())) {
            window_layer::Refresh();
            RequestAll(true);
        }
        SetTimer(current_->window_, SettleTimer, SettleMs, nullptr);
        current_->QueueNudge();
    }
    static void CALLBACK Foreground(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
        if (!current_) return;
        // A foreground event can outlive the window it names (notably the
        // short-lived transparent helper). Resolve it against the real
        // foreground and ignore the helper instead of clearing desktop state.
        if (!window || !IsWindow(window)) {
            const HWND actual = GetForegroundWindow();
            if (actual && IsWindow(actual)) window = actual;
        }
        if (window && window == current_->nudgeWindow_) return;
        ForegroundChanged(window);
    }
public:
    // Called for every foreground change; public for tests.
    static void ForegroundChanged(HWND window) {
        if (current_ && window && window == current_->nudgeWindow_) return;
        // Shell surfaces of the desktop interaction keep desktop semantics;
        // QueueNudge still checks the actual foreground so no repair runs while
        // the taskbar, tray overflow or Alt+Tab switcher is active.
        if (ShellSurface(window)) window = Host();
        window_layer::Refresh();
        const bool wasDesktop = foregroundDesktop != nullptr;
        const bool nudging = current_ && (current_->nudgeWindow_ || current_->nudgeReturnPending_);
        const HWND host = Host();
        foregroundDesktop = IsDesktopInteractionForeground(window, host) ? host : nullptr;
        if (foregroundDesktop) {
            if(IsDesktopForegroundWindow(window,host))selectedWidget = nullptr;
            RequestAll(true);
            if (current_) {
                // A nudge returns the foreground to the desktop itself. That
                // is not a fresh desktop arrival: keep the attempt budget so
                // a failed repair cannot loop forever.
                if (!wasDesktop && !nudging && IsDesktopForegroundWindow(window, host)) current_->nudgeAttempts_ = 0;
                current_->nudgeReturnPending_ = false;
                SetTimer(current_->window_, SettleTimer, SettleMs, nullptr);
                SetTimer(current_->window_, DesktopTimer, DesktopMs, nullptr);
                if (!nudging) current_->QueueNudge();
            }
            return;
        }
        if (current_) {
            KillTimer(current_->window_, DesktopTimer);
            current_->nudgeReturnPending_ = false;
            if (!wasDesktop && !nudging) current_->nudgeAttempts_ = 0;
        }
        if (wasDesktop) RequestAll();
        if (!selectedWidget || !window) {
            if (current_) current_->QueueNudge();
            return;
        }
        // The selected widget itself, its glass and its popups (menus, editors) keep it selected.
        for (HWND w = window; w; w = GetWindow(w, GW_OWNER)) {
            if (w == selectedWidget || InDesktopLayer(w)) {
                if (current_) current_->QueueNudge();
                return;
            }
            const HWND owner = SurfaceOwner(w);
            if (owner && (owner == selectedWidget || IsDesktopWidget(owner))) {
                if (current_) current_->QueueNudge();
                return;
            }
        }
        selectedWidget = nullptr;
        RequestAll();
        if (current_) current_->QueueNudge();
    }
private:
    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Watcher*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Watcher*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, message, w, l);
        if (message == PolicyMessage || (message == WM_TIMER && w == PolicyTimer)) {
            self->policyPending_=false;
            window_layer::Refresh();
            if(self->slowPolicy_!=window_layer::balancedPolicyIdle) {
                self->slowPolicy_=window_layer::balancedPolicyIdle;
                SetTimer(window,PolicyTimer,self->slowPolicy_ ? 1500 : 250,nullptr);
            }
            self->QueueNudge();
            return 0;
        }
        if (message == WM_TIMER && w == NudgeTimer) {
            self->NudgeTick();
            return 0;
        }
        if (message == self->taskbarCreated_ && self->taskbarCreated_) {
            self->Hook(); self->Sweep(); return 0;
        }
        if (message == WM_TIMER && w == DesktopTimer) {
            // Stop if the foreground left the desktop without an event reaching us.
            const HWND foreground = GetForegroundWindow();
            if (IsDesktopInteractionForeground(foreground, Host()) || ShellSurface(foreground)) { RequestAll(); self->QueueNudge(); }
            else { foregroundDesktop = nullptr; self->nudgeReturnPending_ = false; KillTimer(window, DesktopTimer); RequestAll(); }
            return 0;
        }
        if (message == WM_TIMER && w == SettleTimer) {
            KillTimer(window, SettleTimer); RequestAll(); self->QueueNudge(); return 0;
        }
        if (message == WM_TIMER && w == SweepTimer) {
            if (!self->hookProcess_ && ShellProcess()) self->Hook();
            RequestAll();
            if (++self->sweeps_ >= SweepCount) KillTimer(window, SweepTimer);
            return 0;
        }
        return DefWindowProcW(window, message, w, l);
    }
    static inline Watcher* current_ = nullptr;
    HWND window_ = nullptr;
    HWINEVENTHOOK hook_ = nullptr, foregroundHook_ = nullptr, locationHook_ = nullptr;
    HWND nudgeWindow_ = nullptr;
    DWORD hookProcess_ = 0;
    UINT taskbarCreated_ = 0;
    ULONGLONG nudgeNotBefore_ = 0;
    unsigned sweeps_ = 0, nudgeAttempts_ = 0;
    bool policyPending_ = false, slowPolicy_ = false;
    bool nudgePending_ = false, nudgeReturnPending_ = false;
};
}  // namespace lume::platform::windows::desktop_level
