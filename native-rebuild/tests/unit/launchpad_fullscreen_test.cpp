#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/dock/launchpad_reveal.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/fullscreen_overlay.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/menu_bar/menu_bar_runtime.h"
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace lume;
namespace win = platform::windows;
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void Pump(unsigned ms = 100) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessageW(&message);
        }
        Sleep(1);
    } while (GetTickCount64() < end);
}
void Click(win::LaunchpadWindow& pad, float x, float y) {
    const auto dpi = static_cast<int>(GetDpiForWindow(pad.Handle()));
    const auto point = MAKELPARAM(MulDiv(static_cast<int>(x), dpi, 96), MulDiv(static_cast<int>(y), dpi, 96));
    SendMessageW(pad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(pad.Handle(), WM_LBUTTONUP, 0, point);
}
void Wheel(HWND window, UINT message, int delta) {
    SendMessageW(window, message, MAKEWPARAM(0, static_cast<WORD>(delta)), 0);
}
bool HasBothPages(const win::WidgetBitmap& image, const win::LaunchpadWindow::Layout& layout, unsigned dpi) {
    const auto px = [dpi](float dip) { return static_cast<unsigned>(dip * dpi / 96); };
    const auto right = std::min(image.width, px(layout.grid.x + layout.grid.width));
    const auto bottom = std::min(image.height, px(layout.grid.y + layout.grid.height));
    bool red = false, blue = false;
    for (auto y = px(layout.grid.y); y < bottom && !(red && blue); y += 6)
        for (auto x = px(layout.grid.x); x < right && !(red && blue); x += 6) {
            const auto pixel = image.pixels[static_cast<std::size_t>(y) * image.width + x] & 0xffffff;
            red |= pixel == 0xf52020;
            blue |= pixel == 0x2040f5;
        }
    return red && blue;
}
void CheckReveal() {
    // An off-centre tile crosses both horizontal and vertical strip boundaries.
    // Follow its rendered pixels, including colours, through a forward/reverse
    // motion. The fixed frame must be clean when the tile returns to rest.
    constexpr unsigned w = 641, h = 361, red = 0xffe04729, fill = 0x01000000;
    win::WidgetBitmap src{w, h, std::vector<std::uint32_t>(w * h, fill)};
    for (int y = 38; y < 70; ++y)
        std::fill_n(src.pixels.begin() + y * w + 21, 32, red);
    win::LaunchpadRevealRaster raster;
    std::vector<std::uint32_t> frame(w * h);
    const auto sample = [&](float progress) {
        raster.Draw(src, frame.data(), win::LaunchpadReveal::At(progress, float(w), float(h)), 92);
        int count = 0, x = 0, y = 0;
        for (unsigned i = 0; i < frame.size(); ++i) {
            if (frame[i] != red) continue;
            ++count;
            x += i % w;
            y += i / w;
        }
        Check(count > 750 && count <= 1024 && (frame.front() >> 24) == 92 &&
              frame.front() == frame.back(), "reveal retains a solid tile and dims both monitor edges equally");
        return POINT{x / count, y / count};
    };
    const auto early = sample(.1f), middle = sample(.5f), late = sample(.95f), reverse = sample(.5f);
    Check(early.x > middle.x && middle.x > late.x && early.y > middle.y && middle.y > late.y &&
          reverse.x == middle.x && reverse.y == middle.y, "grid rises and expands, retracing its path on reversal");
    raster.Draw(src, frame.data(), win::LaunchpadReveal::At(1, float(w), float(h)), 0);
    Check(frame == src.pixels, "resting raster is pixel-exact with no trails");
}
void CheckCustomBoundsAndResize() {
    // 1. Persistence validation & JSON round-trip.
    const auto pathKey = win::dock_sources::PathKey;
    dock::Preferences defaults;
    std::string encoded;
    Check(dock::Valid(defaults, pathKey) && dock::Encode(defaults, encoded), "encode default dock preferences");
    Check(encoded.find("launchpadWidth") == std::string::npos &&
          encoded.find("launchpadCustomPosition") == std::string::npos,
          "default preferences omit optional launchpad bounds keys");
    dock::Preferences decoded;
    Check(dock::Decode(encoded, decoded, pathKey) &&
          decoded.launchpadWidth == 0 && decoded.launchpadHeight == 0 &&
          !decoded.launchpadCustomPosition && decoded.launchpadX == 0 && decoded.launchpadY == 0,
          "decode default preferences cleanly");

    dock::Preferences custom;
    custom.launchpadWidth = 1120;
    custom.launchpadHeight = 680;
    custom.launchpadCustomPosition = true;
    custom.launchpadX = 180;
    custom.launchpadY = 92;
    Check(dock::Valid(custom, pathKey) && dock::Encode(custom, encoded), "encode custom launchpad bounds");
    dock::Preferences customDecoded;
    Check(dock::Decode(encoded, customDecoded, pathKey) &&
          customDecoded.launchpadWidth == 1120 && customDecoded.launchpadHeight == 680 &&
          customDecoded.launchpadCustomPosition && customDecoded.launchpadX == 180 && customDecoded.launchpadY == 92,
          "custom launchpad size and position round-trip across restarts");

    // Reject out-of-range and inconsistent custom bounds.
    Check(!dock::ValidLaunchpadBounds({dock::MinLaunchpadWidth - 1, 500, false, 0, 0}), "reject below min width");
    Check(!dock::ValidLaunchpadBounds({dock::MaxLaunchpadWidth + 1, 500, false, 0, 0}), "reject above max width");
    Check(!dock::ValidLaunchpadBounds({900, dock::MinLaunchpadHeight - 1, false, 0, 0}), "reject below min height");
    Check(!dock::ValidLaunchpadBounds({900, dock::MaxLaunchpadHeight + 1, false, 0, 0}), "reject above max height");
    Check(!dock::ValidLaunchpadBounds({900, 0, false, 0, 0}), "reject half-specified size");
    Check(!dock::ValidLaunchpadBounds({0, 0, false, 100, 0}), "reject coordinates when customPosition is false");
    Check(!dock::ValidLaunchpadBounds({0, 0, true, -1, 0}), "reject negative position");

    // 2. Outer rim & corner resize hit-testing.
    using Pad = win::LaunchpadWindow;
    Check(Pad::ResizeEdgesAt(900, 540, 2, 270) == Pad::ResizeLeft, "left rim detects ResizeLeft");
    Check(Pad::ResizeEdgesAt(900, 540, 896, 270) == Pad::ResizeRight, "right rim detects ResizeRight");
    Check(Pad::ResizeEdgesAt(900, 540, 450, 3) == Pad::ResizeTop, "top rim detects ResizeTop");
    Check(Pad::ResizeEdgesAt(900, 540, 450, 536) == Pad::ResizeBottom, "bottom rim detects ResizeBottom");
    Check(Pad::ResizeEdgesAt(900, 540, 14, 14) == (Pad::ResizeTop | Pad::ResizeLeft), "top-left corner");
    Check(Pad::ResizeEdgesAt(900, 540, 886, 14) == (Pad::ResizeTop | Pad::ResizeRight), "top-right corner");
    Check(Pad::ResizeEdgesAt(900, 540, 14, 526) == (Pad::ResizeBottom | Pad::ResizeLeft), "bottom-left corner");
    Check(Pad::ResizeEdgesAt(900, 540, 886, 526) == (Pad::ResizeBottom | Pad::ResizeRight), "bottom-right corner");
    Check(Pad::ResizeEdgesAt(900, 540, 861, 42) == Pad::ResizeNone, "maximize button stays clear of resize rim");
    Check(Pad::ResizeEdgesAt(900, 540, 20, 270) == Pad::ResizeNone, "inner frame border is move zone, not resize rim");
    Check(Pad::ResizeEdgesAt(900, 540, 2, 270, false) == Pad::ResizeNone, "non-resizable mode disables rim hit");

    // 3. Resize and move clamping limits.
    const RECT work{0, 0, 1920, 1040};
    const RECT start{510, 250, 1410, 790};
    const RECT shrunkLeft = Pad::ResizePanelRect(start, Pad::ResizeLeft, 900, 0, work, 96);
    Check(shrunkLeft.right == start.right && shrunkLeft.right - shrunkLeft.left == dock::MinLaunchpadWidth,
          "shrinking left edge stops at MinLaunchpadWidth without moving right edge");
    const RECT shrunkTop = Pad::ResizePanelRect(start, Pad::ResizeTop, 0, 900, work, 96);
    Check(shrunkTop.bottom == start.bottom && shrunkTop.bottom - shrunkTop.top == dock::MinLaunchpadHeight,
          "shrinking top edge stops at MinLaunchpadHeight without moving bottom edge");
    const RECT stretched = Pad::ResizePanelRect(start, Pad::ResizeRight | Pad::ResizeBottom, 2000, 2000, work, 96);
    Check(stretched.left == start.left && stretched.top == start.top &&
          stretched.right <= work.right - 8 && stretched.bottom <= work.bottom - 8,
          "stretching clamps cleanly inside monitor work area");
    const RECT movedOff = Pad::MovePanelRect(start, -5000, -5000, work, 96);
    Check(movedOff.left == work.left + 8 && movedOff.top == work.top + 8 &&
          movedOff.right - movedOff.left == 900 && movedOff.bottom - movedOff.top == 540,
          "moving preserves size and clamps cleanly to monitor work area");

    // 4. Stretched classic panel scales columns & rows while default 900x540 stays 7x3.
    const auto baseLayout = Pad::LayoutFor(900, 540, false, 100, false);
    const auto bigLayout = Pad::LayoutFor(1360, 780, false, 100, false);
    Check(baseLayout.columns == dock::Columns && baseLayout.rows == dock::Rows,
          "default 900x540 keeps classic 7x3 grid");
    Check(bigLayout.columns > dock::Columns && bigLayout.rows > dock::Rows,
          "stretching classic launchpad adapts grid to show more columns and rows");
}
void Run() {
    CheckReveal();
    CheckCustomBoundsAndResize();
    for (unsigned dpi : {96u, 120u, 192u}) {
        const auto layout = win::LaunchpadWindow::MaximizedLayoutFor({-2560, -1440, 0, 0}, dpi);
        Check(std::abs(layout.search.x + layout.search.width / 2 - layout.width / 2) < .1,
            "fullscreen search is horizontally centered across DPI");
        Check(layout.grid.y >= layout.search.y + layout.search.height && layout.page.y >= layout.grid.y + layout.grid.height &&
            layout.page.y + layout.page.height < layout.height - 70, "grid and paging leave room for the Dock");
        Check(layout.maximize.width > 0 && layout.maximize.height > 0 &&
            layout.maximize.x > layout.search.x + layout.search.width,
            "fullscreen exposes the top-right restore control");
        const auto panel = win::LaunchpadWindow::LayoutFor(900, 540, false, 100, false);
        Check(panel.maximize.width > 0 && panel.maximize.height > 0 &&
            win::LaunchpadWindow::Hit(panel, 21, 0, 2,
                panel.maximize.x + panel.maximize.width / 2, panel.maximize.y + panel.maximize.height / 2).kind ==
                win::LaunchpadWindow::HitKind::Maximize,
            "classic floating panel exposes the top-right maximize control");
    }
    unsigned opens = 0;
    std::vector<dock::Entry> entries;
    for (int i = 0; i < 100; ++i)
        entries.push_back({"C:\\LumeFixture\\app" + std::to_string(i) + ".exe", "App " + std::to_string(i)});
    std::size_t pageSize = entries.size();
    const auto color = [](std::uint32_t pixel) {
        auto image = std::make_shared<win::WidgetBitmap>();
        image->width = image->height = 8;
        image->pixels.assign(64, pixel);
        return image;
    };
    const auto red = color(0xfff52020), blue = color(0xff2040f5);
    win::LaunchpadPorts ports;
    ports.entries = [&] { return entries; };
    ports.filter = [](const auto& source, const auto& query) {
        auto result = source;
        result.erase(std::remove_if(result.begin(), result.end(), [&](const auto& entry) {
            return entry.name.find(query) == std::string::npos;
        }), result.end());
        return result;
    };
    ports.icon = [&](const auto& path) {
        const auto position = path.find("app") + 3;
        return std::stoul(path.substr(position)) < pageSize ? red : blue;
    };
    ports.open = [&](const auto&) { ++opens; };
    // DockSession reads CoversScreen() from the visibility callback. It must
    // not miss the release or see a transient release when closing reverses.
    win::LaunchpadWindow* observed = nullptr;
    bool dockCovered = false;
    unsigned releases = 0;
    ports.visibility = [&] {
        if (!observed) return;
        const bool covered = observed->CoversScreen();
        if (dockCovered && !covered) ++releases;
        dockCovered = covered;
    };
    win::MenuBarRuntime bar;
    win::MenuBarRuntime::Options barOptions;
    barOptions.instance = GetModuleHandleW(nullptr);
    barOptions.systemEffects = false;
    barOptions.foregroundWindow = [] { return static_cast<HWND>(nullptr); };
    menu_bar::Preferences barPreferences;
    barPreferences.enabled = true;
    barPreferences.allDisplays = true;
    barPreferences.hideFullscreen = false;
    Check(bar.Initialize(barOptions, barPreferences), "start real menu bar without external fullscreen hiding");
    HWND padHandle = nullptr;
    std::vector<BYTE> fades;
    bool overlap = true;
    ports.returnOpacity = [&](BYTE alpha) {
        fades.push_back(alpha);
        const auto monitor = MonitorFromWindow(padHandle, MONITOR_DEFAULTTONEAREST);
        overlap &= dockCovered && IsWindowVisible(padHandle) && win::OverlayBarOpacity(monitor) == alpha;
        for (auto handle : bar.Handles()) {
            const auto display = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST);
            overlap &= IsWindowVisible(handle) != FALSE;
            if (display == monitor) overlap &= SendMessageW(handle, WM_NCHITTEST, 0, 0) == HTTRANSPARENT;
            else overlap &= win::OverlayBarOpacity(display) == 255;
        }
    };
    const auto checkBar = [&](bool covered) {
        for (const auto handle : bar.Handles()) {
            const bool sameScreen = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST) ==
                MonitorFromWindow(padHandle, MONITOR_DEFAULTTONEAREST);
            Check((IsWindowVisible(handle) != FALSE) == (!covered || !sameScreen),
                "launchpad coverage controls only its own monitor independent of foreground and user fullscreen preference");
        }
    };
    bool lastMaximizedEvent = false;
    unsigned maximizedEvents = 0;
    ports.maximized = [&](bool value) { lastMaximizedEvent = value; ++maximizedEvents; };
    dock::LaunchpadCustomBounds lastBoundsEvent{};
    bool lastResetScale = false;
    unsigned boundsEvents = 0;
    ports.boundsChanged = [&](const dock::LaunchpadCustomBounds& b, bool resetScale) {
        lastBoundsEvent = b;
        lastResetScale = resetScale;
        ++boundsEvents;
    };
    win::LaunchpadWindow pad(GetModuleHandleW(nullptr), ports);
    observed = &pad;
    // Default (classic floating panel) opens compact and leaves the top menu bar visible.
    Check(pad.Show({}, true), "classic floating panel opens by default");
    padHandle = pad.Handle();
    pad.Settle(); Pump();
    MONITORINFO monitor{sizeof(monitor)};
    RECT bounds{};
    Check(GetMonitorInfoW(MonitorFromWindow(padHandle, MONITOR_DEFAULTTONEAREST), &monitor) &&
        GetWindowRect(padHandle, &bounds) && !pad.Maximized() && !pad.CoversScreen() && !dockCovered &&
        bounds.right - bounds.left < monitor.rcMonitor.right - monitor.rcMonitor.left &&
        bounds.bottom - bounds.top < monitor.rcMonitor.bottom - monitor.rcMonitor.top,
        "classic floating panel stays compact and does not cover the screen");
    checkBar(false);
    // Interactive outer-edge resize, Escape cancel, inner-border move, reopen persistence, and screen-center reset pill.
    {
        const RECT defaultBounds = bounds;
        const auto padDpi = static_cast<int>(GetDpiForWindow(padHandle));
        const auto px = [padDpi](float dip) { return MulDiv(static_cast<int>(dip), padDpi, 96); };
        const int startW = defaultBounds.right - defaultBounds.left;
        const int startH = defaultBounds.bottom - defaultBounds.top;
        // Dragging top-right outer corner stretches panel wider and taller and shows screen-center reset pill.
        const LPARAM trDown = MAKELPARAM(startW - px(3), px(3));
        const LPARAM trDrag = MAKELPARAM(startW + px(120), -px(70));
        SendMessageW(padHandle, WM_LBUTTONDOWN, MK_LBUTTON, trDown);
        Check(pad.ResetHandle() && IsWindowVisible(pad.ResetHandle()),
            "screen-center reset pill appears while resizing");
        SendMessageW(padHandle, WM_MOUSEMOVE, MK_LBUTTON, trDrag);
        SendMessageW(padHandle, WM_LBUTTONUP, 0, trDrag);
        Pump(40);
        RECT resizedBounds{};
        GetWindowRect(padHandle, &resizedBounds);
        Check(resizedBounds.right - resizedBounds.left > startW + px(50) &&
              resizedBounds.bottom - resizedBounds.top > startH + px(30) &&
              boundsEvents == 1 && !lastResetScale && lastBoundsEvent.HasCustomSize() &&
              pad.CustomBounds() == lastBoundsEvent,
              "outer rim resize updates size and persists custom bounds");
        Check(pad.ResetHandle() && IsWindowVisible(pad.ResetHandle()),
            "reset pill stays visible and clickable after resize completes");
        RECT pillRect{};
        GetWindowRect(pad.ResetHandle(), &pillRect);
        const auto& work = IsRectEmpty(&monitor.rcWork) ? monitor.rcMonitor : monitor.rcWork;
        const int workCx = (work.left + work.right) / 2, workCy = (work.top + work.bottom) / 2;
        const int pillCx = (pillRect.left + pillRect.right) / 2, pillCy = (pillRect.top + pillRect.bottom) / 2;
        Check(std::abs(pillCx - workCx) <= 2 && std::abs(pillCy - workCy) <= 2,
            "reset pill is centered on the monitor work area");

        // Pressing Escape mid-resize cancels and reverts cleanly.
        const unsigned eventsBeforeCancel = boundsEvents;
        const int wBeforeCancel = resizedBounds.right - resizedBounds.left;
        SendMessageW(padHandle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(wBeforeCancel - px(3), px(120)));
        SendMessageW(padHandle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(wBeforeCancel - px(160), px(120)));
        SendMessageW(padHandle, WM_KEYDOWN, VK_ESCAPE, 0);
        Pump(30);
        RECT afterCancel{};
        GetWindowRect(padHandle, &afterCancel);
        Check(EqualRect(&afterCancel, &resizedBounds) && boundsEvents == eventsBeforeCancel,
            "Escape cancels in-progress resize without persisting");

        // Dragging top border strip moves the panel and persists position across close/reopen.
        const LPARAM moveDown = MAKELPARAM(px(28), px(30));
        SendMessageW(padHandle, WM_LBUTTONDOWN, MK_LBUTTON, moveDown);
        SendMessageW(padHandle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(px(28) - px(90), px(30) - px(50)));
        SendMessageW(padHandle, WM_LBUTTONUP, 0, MAKELPARAM(px(28) - px(90), px(30) - px(50)));
        Pump(40);
        RECT movedBounds{};
        GetWindowRect(padHandle, &movedBounds);
        Check(movedBounds.left != resizedBounds.left && movedBounds.top != resizedBounds.top &&
              boundsEvents == eventsBeforeCancel + 1 && lastBoundsEvent.customPosition,
              "dragging panel border moves launchpad and persists custom position");
        const auto savedBounds = lastBoundsEvent;
        pad.Hide(); pad.Settle(); Pump();
        Check(!IsWindowVisible(pad.ResetHandle()), "closing launchpad hides reset pill");
        Check(pad.SetCustomBounds(savedBounds) && pad.Show({}, true), "reopen with persisted custom bounds");
        pad.Settle(); Pump();
        RECT reopenedBounds{};
        GetWindowRect(padHandle, &reopenedBounds);
        Check(std::abs(reopenedBounds.left - movedBounds.left) <= 2 &&
              std::abs(reopenedBounds.top - movedBounds.top) <= 2 &&
              std::abs((reopenedBounds.right - reopenedBounds.left) - (movedBounds.right - movedBounds.left)) <= 2 &&
              std::abs((reopenedBounds.bottom - reopenedBounds.top) - (movedBounds.bottom - movedBounds.top)) <= 2,
              "reopened launchpad restores saved size and position");

        // Trigger adjustment slightly to show reset pill, then click the screen-center reset pill.
        SendMessageW(padHandle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(px(28), px(30)));
        SendMessageW(padHandle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(px(28) + px(18), px(30)));
        SendMessageW(padHandle, WM_LBUTTONUP, 0, MAKELPARAM(px(28) + px(18), px(30)));
        Pump(30);
        Check(pad.ResetHandle() && IsWindowVisible(pad.ResetHandle()), "reset pill appears on adjustment");
        RECT pillClient{};
        GetClientRect(pad.ResetHandle(), &pillClient);
        const LPARAM pillCenter = MAKELPARAM(pillClient.right / 2, pillClient.bottom / 2);
        SendMessageW(pad.ResetHandle(), WM_LBUTTONDOWN, MK_LBUTTON, pillCenter);
        SendMessageW(pad.ResetHandle(), WM_LBUTTONUP, 0, pillCenter);
        Pump(40);
        RECT resetBounds{};
        GetWindowRect(padHandle, &resetBounds);
        Check(pad.Visible() && !IsWindowVisible(pad.ResetHandle()) &&
              lastResetScale && !lastBoundsEvent.IsCustom() && !pad.CustomBounds().IsCustom() &&
              EqualRect(&resetBounds, &defaultBounds),
              "clicking screen-center reset pill restores default size and position and hides pill");
    }
    // Opening classic panel with full monitor rect (e.g. from menu bar on a display without Dock) also succeeds.
    pad.Hide(); pad.Settle(); Pump();
    Check(pad.Show(monitor.rcMonitor, true), "classic floating panel opens with full-monitor anchor");
    pad.Settle(); Pump();
    Check(GetWindowRect(padHandle, &bounds) && !pad.Maximized() && !pad.CoversScreen() &&
        bounds.right - bounds.left < monitor.rcMonitor.right - monitor.rcMonitor.left,
        "full-monitor anchor centers classic floating panel cleanly");
    // Clicking the top-right toggle switches smoothly to fullscreen and notifies the owner.
    {
        const auto panelDpi = GetDpiForWindow(padHandle);
        const float wDip = static_cast<float>(bounds.right - bounds.left) * 96.f / panelDpi;
        const float hDip = static_cast<float>(bounds.bottom - bounds.top) * 96.f / panelDpi;
        const auto panelLayout = win::LaunchpadWindow::LayoutFor(wDip, hDip, false, 100, false);
        Click(pad, panelLayout.maximize.x + panelLayout.maximize.width / 2,
              panelLayout.maximize.y + panelLayout.maximize.height / 2);
        pad.Settle(); Pump();
        Check(maximizedEvents == 1 && lastMaximizedEvent && pad.Maximized() && pad.CoversScreen() && dockCovered &&
            GetWindowRect(padHandle, &bounds) && EqualRect(&bounds, &monitor.rcMonitor),
            "top-right maximize button transitions classic panel to fullscreen and hides menu bar");
        checkBar(true);
    }
    pad.Hide(); pad.Settle(); Pump();
    Check(pad.SetMaximized(true) && pad.Show({}, true), "fullscreen mode opens monitor-sized");
    Check(GetMonitorInfoW(MonitorFromWindow(padHandle, MONITOR_DEFAULTTONEAREST), &monitor) &&
        GetWindowRect(padHandle, &bounds) && EqualRect(&bounds, &monitor.rcMonitor) && dockCovered,
        "opening starts with coverage and a monitor-sized input window before settling");
    checkBar(true);
    Check(bar.Apply(barPreferences), "menu bar can rebuild while launchpad owns its monitor");
    checkBar(true);
    pad.Settle(); Pump();
    Check(GetWindowRect(pad.Handle(), &bounds) && EqualRect(&bounds, &monitor.rcMonitor) &&
        pad.Maximized() && pad.CoversScreen(), "actual HWND fills its selected monitor");
    Check(pad.Pages() > 1 && pad.Page() == 0, "large app inventory has multiple pages");
    const auto dpi = GetDpiForWindow(pad.Handle());
    const auto layout = win::LaunchpadWindow::MaximizedLayoutFor(monitor.rcMonitor, dpi);
    pageSize = pad.PageEntries().size();
    pad.Paint();
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    if (animations) {
        // A small touchpad delta exposes part of the next page without
        // changing the selected page. Reversing it restores the original.
        Wheel(pad.SearchHandle(), WM_MOUSEHWHEEL, 30);
        Pump(52);
        Check(pad.Page() == 0 && HasBothPages(pad.ContentSnapshot(), layout, dpi),
            "partial scroll moves both grids while retaining the selected page");
        Wheel(pad.Handle(), WM_MOUSEHWHEEL, -30);
        Pump(290);
        Check(pad.Page() == 0 && !HasBothPages(pad.ContentSnapshot(), layout, dpi),
            "reversing a partial scroll returns to the same page");
    }
    Wheel(pad.Handle(), WM_MOUSEWHEEL, -WHEEL_DELTA);
    if (animations) {
        Pump(55);
        Check(HasBothPages(pad.ContentSnapshot(), layout, dpi), "a notch slides out the old page and brings in the new one");
        Wheel(pad.SearchHandle(), WM_MOUSEWHEEL, WHEEL_DELTA);
        Pump(270);
        Check(pad.Page() == 0 && !HasBothPages(pad.ContentSnapshot(), layout, dpi), "rapid reverse settles on the original page");
        Wheel(pad.Handle(), WM_MOUSEHWHEEL, WHEEL_DELTA);
    }
    Pump(290);
    Check(pad.Page() == 1 && !HasBothPages(pad.ContentSnapshot(), layout, dpi), "fullscreen grid settles on the next page");
    // Restoring to classic floating panel shrinks window and immediately restores the menu bar.
    Check(pad.SetMaximized(false), "restore fullscreen back to classic floating panel");
    pad.Settle(); Pump();
    Check(!pad.Maximized() && !pad.CoversScreen() && !dockCovered &&
        GetWindowRect(pad.Handle(), &bounds) &&
        bounds.right - bounds.left < monitor.rcMonitor.right - monitor.rcMonitor.left,
        "restoring shrinks back to classic floating panel");
    checkBar(false);
    Check(pad.SetMaximized(true), "switch back to fullscreen for remaining checks");
    pad.Settle(); Pump();
    Check(GetWindowRect(pad.Handle(), &bounds) && EqualRect(&bounds, &monitor.rcMonitor),
        "fullscreen fills its monitor again");
    checkBar(true);
    SetWindowTextW(pad.SearchHandle(), L"App 99"); Pump();
    Check(pad.Pages() == 1 && pad.PageEntries().size() == 1 && pad.PageEntries().front().name == "App 99",
        "native search filters fullscreen entries");
    SetWindowTextW(pad.SearchHandle(), L""); Pump();
    const auto first = win::LaunchpadWindow::Cell(layout, 0);
    Click(pad, first.x + first.width / 2, first.y + first.height / 2); Pump();
    Check(opens == 1 && !pad.Visible(), "app click dispatches once and closes fullscreen");
    Check(pad.Show({}, true), "reopen fullscreen"); pad.Settle(); Pump();
    checkBar(true);
    const auto beforeReverse = releases;
    SendMessageW(pad.Handle(), WM_KEYDOWN, VK_ESCAPE, 0);
    Check(!pad.Visible(), "Escape closes fullscreen");
    Check(dockCovered == (animations != FALSE) && dockCovered == pad.CoversScreen(),
        "animated close retains coverage; reduced motion releases it immediately");
    checkBar(dockCovered);
    Check(pad.Show({}, true), "reopen before background click");
    Check(dockCovered && (!animations || releases == beforeReverse),
        "reversing an animated close does not flash the Dock");
    pad.Settle(); Pump();
    checkBar(true);
    const auto beforeClose = releases;
    fades.clear();
    Click(pad, 10, 10); Pump();
    Check(!pad.Visible(), "background click closes fullscreen");
    pad.Hide(); Pump(700);
    Check(!pad.CoversScreen() && !IsWindowVisible(pad.Handle()) && !dockCovered && releases == beforeClose + 1,
        "closing hides the launchpad and notifies the Dock of the release once");
    checkBar(false);
    Check(!animations || (overlap && fades.size() >= 2 && fades.front() < fades.back() &&
        std::is_sorted(fades.begin(), fades.end()) && fades.back() < 255),
        "both bars fade together during closing while input belongs to the launchpad");
    Check(win::OverlayBarOpacity(MonitorFromWindow(padHandle, MONITOR_DEFAULTTONEAREST)) == 255,
        "no partial transparency remains after the last frame");
    for (const auto handle : bar.Handles()) {
        MONITORINFO display{sizeof(display)};
        Check(GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &display) != FALSE,
            "read each available display for launchpad coverage");
        const RECT anchor{display.rcWork.left + 32, display.rcWork.top + 32,
            display.rcWork.left + 96, display.rcWork.top + 96};
        Check(pad.Prepare(anchor, true), "preparing a hidden launchpad does not cover the menu bar");
        checkBar(false);
        for (int repeat = 0; repeat < 2; ++repeat) {
            Check(pad.Show(anchor, true), "show fullscreen on each available display");
            checkBar(true);
            pad.Hide();
            checkBar(pad.CoversScreen());
            Check(pad.Show(anchor, true), "reverse closing without exposing the menu bar");
            checkBar(true);
            SendMessageW(pad.Handle(), WM_DISPLAYCHANGE, 32, 0);
            Check(!pad.CoversScreen(), "display change closes fullscreen and releases coverage");
            checkBar(false);
        }
    }
    Check(pad.Show({}, true), "show before abrupt shutdown");
    checkBar(true);
    pad.Stop();
    observed = nullptr;
    checkBar(false);
    win::LaunchpadWindow collection(GetModuleHandleW(nullptr), ports, win::LaunchpadWindow::Presentation::CollectionPopup);
    Check(collection.SetMaximized(true) && collection.Show({}, true), "Dock collection still opens");
    collection.Settle(); Pump();
    Check(GetWindowRect(collection.Handle(), &bounds) && !collection.Maximized() && !collection.CoversScreen() &&
        bounds.right - bounds.left < monitor.rcMonitor.right - monitor.rcMonitor.left, "Dock collection remains compact");
    for (const auto handle : bar.Handles())
        Check(IsWindowVisible(handle) != FALSE, "compact collection leaves every menu bar visible");
    collection.Stop();
    bar.Shutdown();
}
}
int wmain(int argc, wchar_t** argv) {
    if (argc == 1) {
        const auto name = L"LumeFullscreen-" + std::to_wstring(GetCurrentProcessId());
        const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desktop) return 2;
        STARTUPINFOW startup{sizeof(startup)}; startup.lpDesktop = const_cast<wchar_t*>(name.c_str());
        PROCESS_INFORMATION child{};
        auto command = std::wstring(L"\"") + argv[0] + L"\" --isolated";
        DWORD code = 1;
        if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &child)) {
            if (WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(child.hProcess, &code);
            else TerminateProcess(child.hProcess, 1);
            CloseHandle(child.hThread); CloseHandle(child.hProcess);
        }
        CloseDesktop(desktop); return static_cast<int>(code);
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 2;
    win::window_layer::contextReader = [] { return win::window_layer::Context{}; };
    int result = 0;
    try { Run(); } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; result = 1; }
    win::window_layer::contextReader = {}; CoUninitialize();
    if (!result) std::cout << "PASS: fullscreen monitor bounds, search, pagination, app activation, Escape, background close and compact collections\n";
    return result;
}
