#include "platform/windows/dynamic_island/island_window.h"
#include "platform/windows/dynamic_island/island_tools_data.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <objbase.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace lume;
using namespace lume::platform::windows;
constexpr UINT FrameMessage = WM_APP + 0x6e4;

void Check(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}

// The title is static: a paused track has no moving bars in this region.
// For an empty layout, sample the first line of the placeholder instead.
int FirstInk(const WidgetBitmap& bitmap, RECT bounds, int height, bool music) {
    const auto top = height * (music ? 16 : 46) / 100;
    const auto bottom = height * (music ? 32 : 63) / 100;
    const int width = bounds.right - bounds.left;
    Check(width > 0 && static_cast<unsigned>(width) <= bitmap.width &&
        static_cast<unsigned>(bottom) <= bitmap.height, "window has a matching pixel surface");
    if (bottom >= bounds.bottom - bounds.top) return -1;
    for (int x = width / 24; x < width / 2; ++x)
        for (int y = top; y < bottom; ++y)
            if ((bitmap.pixels[static_cast<std::size_t>(y) * bitmap.width + x] & 255u) > 110)
                return bounds.left + x;
    return -1;
}

int TopEdge(const WidgetBitmap& bitmap, const RECT& bounds) {
    // The first visible scanline measures the rounded shoulder independently
    // of title changes and any background artwork.
    for (int x = 0; x < (bounds.right - bounds.left) / 2; ++x)
        if ((bitmap.pixels.at(x) >> 24) >= 128) return bounds.left + x;
    throw std::runtime_error("no visible top scanline");
}

void CheckMenuBarOverlap() {
    const auto instance = GetModuleHandleW(nullptr);
    IslandWindow island(instance, [](dynamic_island::Action){}, []{ return true; });
    auto tools = std::make_shared<IslandToolsData>();
    tools->clipboardEnabled = tools->stashEnabled = false;
    island.SetToolsData(tools);
    MONITORINFO screen{sizeof(screen)};
    Check(GetMonitorInfoW(MonitorFromPoint({0,0}, MONITOR_DEFAULTTOPRIMARY), &screen), "read primary screen");
    island.SetMonitor({L"MenuBarOverlap", screen.rcMonitor, screen.rcWork, true});
    widget::Preferences prefs;
    prefs.enabled = true;
    IslandDisplay display;
    display.topmost = true;
    display.autoHide = false;
    display.shape = IslandShape::Standard;
    display.material = IslandMaterial::None;
    Check(island.Start(prefs, display), "start attached island");
    island.Settle();
    const HWND hwnd = island.Handle();
    RECT bounds{};
    Check(GetWindowRect(hwnd, &bounds), "read attached island");
    const POINT edge{(bounds.left + bounds.right) / 2, bounds.top + 1};
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = instance;
    wc.lpszClassName = window_ids::MenuBarClass;
    Check(RegisterClassW(&wc) != 0, "register isolated menu bar");
    const auto bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"", WS_POPUP, bounds.left, bounds.top, bounds.right - bounds.left,
        bounds.bottom - bounds.top, nullptr, nullptr, instance, nullptr);
    Check(bar && SetWindowPos(bar, HWND_TOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW), "cover island with menu bar");
    Check(WindowFromPoint(edge) == bar, "menu bar initially receives the top edge");
    SendMessageW(hwnd, window_ids::MenuBarStackChanged, 0, 0);
    Check(WindowFromPoint(edge) == hwnd, "island regains its own hover area");
    DestroyWindow(bar);
    UnregisterClassW(wc.lpszClassName, instance);
    ShowWindow(hwnd, SW_HIDE);
    Check(!IsWindowVisible(hwnd), "simulate external hide");
    const auto deadline = GetTickCount64() + 2000;
    while (!IsWindowVisible(hwnd) && GetTickCount64() < deadline) {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_TIMER);
    }
    Check(IsWindowVisible(hwnd) && !IsIconic(hwnd), "enabled island recovers without a settings change");
    island.Stop();
}

void CheckCompactPlayback() {
    IslandWindow window(GetModuleHandleW(nullptr),[](dynamic_island::Action){},[]{return true;});
    auto tools=std::make_shared<IslandToolsData>();
    tools->clipboardEnabled=tools->stashEnabled=false;
    window.SetToolsData(tools);
    IslandDisplay display;
    display.topmost=true;display.autoHide=false;display.hideFullscreen=false;
    display.compactCanvas=display.compactWidgetsOnly=display.compactPlayback=true;
    display.leftWidget=dynamic_island::CompactWidget::Date;
    display.expandedWidgets.clear();
    window.SetMonitor({L"CompactPlayback",{0,0,1920,1080},{0,0,1920,1040},true});
    widget::Preferences prefs; prefs.enabled=true;
    Check(window.Start(prefs,display),"start playback fixture");
    IslandPresentation view;view.media.available=true;view.media.id="local";view.media.title=L"A test song";
    const auto render=[&](bool playing){
        view.media.playing=playing;window.Update(view);window.Settle();
        Check(!window.Expanded() && !window.Frame().pixels.empty(),"player stays collapsed");
        return window.Frame().pixels;
    };
    const auto date=render(false);
    Check(render(true)!=date,"playing replaces the compact date without adding an expanded widget");
    Check(render(false)==date,"pausing restores the selected readout");
    display.compactPlayback=false;
    Check(window.SetDisplay(display) && render(true)==date,"compact playback opt-out keeps the readout");
    // Recreating a window while reading history can leave the last selected
    // page in memory. A collapsed notification still owns the whole capsule.
    window.SetHistorySource(std::make_shared<std::vector<IslandHistoryEntry>>());
    window.Expand(true);
    window.Settle();
    SendMessageW(window.Handle(), WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    window.Settle();
    Check(window.Page()==IslandPage::History,"select history before recreating the island");
    window.Stop();
    Check(window.Start(prefs,display) && !window.Expanded(),"restart the island collapsed");
    int starts=0, activations=0;
    IslandNotification notice{"qq:signal:1",L"QQ",L"New notification",[&]{++activations;},"qq","qq"};
    notice.shown=[&]{++starts;};
    Check(window.ShowNotification(notice),"alert visible before the system preview");
    window.Settle();const auto initial=window.Frame().pixels;
    Check(window.RefreshNotification(notice.id,L"QQ",L"Preview received"),"update the active capsule");
    window.Settle();
    Check(starts==1 && window.Frame().pixels!=initial,"new text appears without another notification");
    RECT client{};
    Check(GetClientRect(window.Handle(), &client)!=FALSE,"read notification bounds");
    const auto center=MAKELPARAM(client.right/2, client.bottom/2);
    SendMessageW(window.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, center);
    SendMessageW(window.Handle(), WM_LBUTTONUP, 0, center);
    window.Settle();
    Check(activations==1 && !window.Expanded(),"clicking a QQ notification activates it exactly once");
    Check(!window.RefreshNotification(notice.id,L"QQ",L"Late preview") && starts==1 && activations==1,
          "a late preview cannot reopen or reactivate a clicked notification");
    window.Stop();
}

void CheckUnreadPage() {
    IslandWindow window(GetModuleHandleW(nullptr), [](dynamic_island::Action) {}, [] { return true; });
    auto tools = std::make_shared<IslandToolsData>();
    tools->clipboardEnabled = tools->stashEnabled = false;
    window.SetToolsData(tools);
    IslandDisplay display;
    display.topmost = true;
    display.autoHide = false;
    display.hideFullscreen = false;
    window.SetMonitor({L"Unread", {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, true});
    widget::Preferences prefs;
    prefs.enabled = true;
    std::uint64_t opened = 0;
    unsigned cleared = 0;
    const std::function<bool(std::uint64_t)> openEntry = [&](std::uint64_t id) { opened = id; return true; };
    std::function<void()> clearEntries;
    clearEntries = [&] {
        ++cleared;
        window.SetUnreadSource(std::make_shared<std::vector<IslandHistoryEntry>>(), openEntry, clearEntries);
    };
    auto rows = std::make_shared<std::vector<IslandHistoryEntry>>();
    for (std::uint64_t i = 1; i <= 8; ++i)
        rows->push_back({L"QQ", L"", L"", L"12:0" + std::to_wstring(i), false, i, "qq"});
    window.SetUnreadSource(rows, openEntry, clearEntries);
    Check(window.Start(prefs, display), "start unread fixture");
    window.Settle();
    RECT collapsed{};
    Check(GetClientRect(window.Handle(), &collapsed) != FALSE, "read collapsed capsule bounds");
    const auto center = MAKELPARAM(collapsed.right / 2, collapsed.bottom / 2);
    SendMessageW(window.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, center);
    SendMessageW(window.Handle(), WM_LBUTTONUP, 0, center);
    window.Settle();
    Check(window.Expanded() && window.Page() == IslandPage::Music,
          "clicking the capsule with unread messages still opens the default page");
    SendMessageW(window.Handle(), WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    window.Settle();
    Check(window.Page() == IslandPage::Unread, "horizontal wheel reaches the unread page");
    const auto clickLogical = [&](int width, int height, int x, int y) {
        RECT client{};
        Check(GetClientRect(window.Handle(), &client) != FALSE, "read unread panel bounds");
        const auto point = MAKELPARAM(MulDiv(x, client.right, width), MulDiv(y, client.bottom, height));
        SendMessageW(window.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(window.Handle(), WM_LBUTTONUP, 0, point);
        window.Settle();
    };
    clickLogical(460, 360, 412, 44);
    Check(cleared == 1 && window.Expanded() && window.Page() == IslandPage::Music,
          "clearing the unread list returns the expanded panel to its default page");
    opened = 0;
    auto next = std::make_shared<std::vector<IslandHistoryEntry>>();
    next->push_back({L"WeChat", L"", L"", L"12:30", false, 9, "wechat"});
    window.SetUnreadSource(next, openEntry, clearEntries);
    window.Settle();
    SendMessageW(window.Handle(), WM_MOUSEHWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    window.Settle();
    Check(window.Page() == IslandPage::Unread, "new unread messages restore the unread page in the page ring");
    clickLogical(460, 360, 100, 121);
    Check(opened == 9 && !window.Expanded(), "clicking an unread row opens the message and collapses the island");
    window.Stop();
}

bool Scenario(bool music, IslandSize panel, unsigned scale, IslandShape shape) {
    using dynamic_island::Action;
    std::vector<Action> pressed;
    IslandWindow window(GetModuleHandleW(nullptr), [&](Action action) {
        if (action == Action::Previous || action == Action::Toggle || action == Action::Next)
            pressed.push_back(action);
    });
    auto tools = std::make_shared<IslandToolsData>();
    tools->clipboardEnabled = tools->stashEnabled = false;
    window.SetToolsData(tools);
    IslandDisplay display;
    display.compactCanvas = true;
    display.topmost = true;
    display.autoHide = panel == IslandSize::Small;
    display.hideFullscreen = false;
    display.shape = shape;
    display.expandedSize = panel;
    display.scalePercent = scale;
    if (!music) display.expandedWidgets.clear();
    window.SetMonitor({L"IslandAnchor", {0,0,1920,1080}, {0,0,1920,1040}, true});
    widget::Preferences prefs;
    prefs.enabled = true;
    Check(window.Start(prefs, display), "start isolated island");
    const auto hwnd = window.Handle();
    KillTimer(hwnd, 1);
    IslandPresentation view;
    view.english = true;
    view.media.available = music;
    view.media.title = L"Stationary title";
    view.media.artist = L"Artist";
    view.media.id = "paused";
    view.media.duration = 185;
    window.Update(view);
    window.Expand(true);
    window.Settle();
    RECT open{};
    GetWindowRect(hwnd, &open);
    const int openHeight = open.bottom - open.top;
    const int reference = FirstInk(window.Frame(), open, openHeight, music);
    Check(reference >= 0, "read settled text from actual window pixels");
    if (music) {
        const auto click = [&](int column) {
            const auto pos = MAKELPARAM((open.right-open.left)/2 + MulDiv(column*72,openHeight,182),
                                       MulDiv(140,openHeight,182));
            SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
            SendMessageW(hwnd, WM_LBUTTONUP, 0, pos);
        };
        click(-1); click(0); click(1);
        Check(pressed == std::vector{Action::Previous, Action::Toggle, Action::Next},
              "music controls dispatch the matching actions");
    }
    window.Expand(false);
    window.Settle();
    RECT closed{};
    GetWindowRect(hwnd, &closed);
    int maxCenter2 = 0, maxTop = 0, maxText = 0;
    bool sufficient = true;
    for (const bool opening : {true, false}) {
        int frames = 0, changing = 0, ink = 0;
        LONG lastWidth = 0;
        const auto observe = [&] {
            RECT current{};
            Check(GetWindowRect(hwnd, &current) != FALSE, "read live window bounds");
            ++frames;
            const auto width = current.right - current.left;
            if (lastWidth && lastWidth != width) ++changing;
            lastWidth = width;
            maxCenter2 = std::max<int>(maxCenter2, std::abs(current.left + current.right - 1920));
            maxTop = std::max<int>(maxTop, std::abs(current.top - closed.top));
            if (current.bottom - current.top >= openHeight * 95 / 100) {
                const int x = FirstInk(window.Frame(), current, openHeight, music);
                if (x >= 0) {
                    ++ink;
                    maxText = std::max(maxText, std::abs(x - reference));
                }
            }
        };
        const int edge = TopEdge(window.Frame(),opening ? closed : open);
        window.Expand(opening);
        observe();
        RECT first{};
        GetWindowRect(hwnd,&first);
        const int edgeShift=std::abs(TopEdge(window.Frame(),first)-edge);
        const auto start = GetTickCount64();
        auto last = start;
        while (GetTickCount64() - start < 2500 && GetTickCount64() - last < 250) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.hwnd == hwnd && (msg.message == WM_MOUSEMOVE || msg.message == WM_MOUSELEAVE)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (msg.hwnd == hwnd && msg.message == FrameMessage) {
                    observe();
                    last = GetTickCount64();
                }
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 2, QS_ALLINPUT);
        }
        std::cout << (music ? "music" : "empty") << " scale=" << scale
                  << (opening ? " open" : " close") << " frames=" << frames
                  << " width-changes=" << changing << " title-samples=" << ink
                  << " max cumulative offset (px): center=" << maxCenter2 * .5
                  << " top=" << maxTop << " text=" << maxText
                  << " initial-edge-shift=" << edgeShift << '\n';
        sufficient &= changing >= 3 && ink >= (opening ? 2 : 1) && edgeShift <= 1;
    }
    window.Stop();
    return sufficient && maxCenter2 == 0 && maxTop == 0 && maxText <= 1;
}
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    if (!animations) return 77;
    const auto name = L"LumeIslandAnchor-" + std::to_wstring(GetCurrentProcessId());
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 1;
    bool success = false;
    std::thread fixture([&] {
        if (!SetThreadDesktop(desktop) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
        Gdiplus::GdiplusStartupInput input;
        ULONG_PTR token{};
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok) {
            window_layer::contextReader = [] { return window_layer::Context{}; };
            try {
                CheckMenuBarOverlap();
                CheckCompactPlayback();
                CheckUnreadPage();
                const bool smallPanel = Scenario(true, IslandSize::Small, 85, IslandShape::Capsule);
                const bool empty = Scenario(false, IslandSize::Standard, 100, IslandShape::Capsule);
                const bool large = Scenario(true, IslandSize::Large, 115, IslandShape::Standard);
                success = smallPanel && empty && large;
            } catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
            window_layer::contextReader = {};
            Gdiplus::GdiplusShutdown(token);
        }
        CoUninitialize();
    });
    fixture.join();
    CloseDesktop(desktop);
    if (!success) std::cerr << "FAIL: island must resize around a fixed top center without moving its text\n";
    return success ? 0 : 1;
}
