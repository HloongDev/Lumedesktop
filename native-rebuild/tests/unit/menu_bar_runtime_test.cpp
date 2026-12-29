#include "platform/windows/menu_bar/menu_bar_runtime.h"
#include "platform/windows/menu_bar/start_menu.h"
#include "platform/windows/fullscreen_overlay.h"
#include "platform/windows/menu_bar/menu_bar_actions.h"
#include "platform/windows/menu_bar/menu_bar_appearance.h"
#include "platform/windows/menu_bar/menu_bar_wallpaper.h"
#include "platform/windows/menu_bar/native_application_menu.h"
#include "platform/windows/control_center/battery_status.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using lume::platform::windows::MenuBarRuntime;
using lume::platform::windows::WidgetBitmap;
namespace native_menu = lume::platform::windows::menu_bar_native;
namespace appearance = lume::platform::windows::menu_bar_appearance;
namespace wallpaper_sample = lume::platform::windows::menu_bar_wallpaper;
using Icon = lume::platform::windows::control_center::StatusStrip::Icon;
using Page = lume::platform::windows::ControlCenterWindow::Page;
using Material = lume::menu_bar::Material;
using MenuKind = lume::platform::windows::control_center::StatusStrip::MenuKind;
namespace start = lume::platform::windows::start_menu;
namespace {
unsigned menuPresentations = 0;
UINT menuSelection = 0;
MenuKind menuKind = MenuKind::Standard;
std::vector<LumeWidgetMenu::Entry> menuEntries;
std::optional<UINT> PresentFixtureMenu(HWND, POINT, const std::vector<LumeWidgetMenu::Entry>& entries, MenuKind kind) {
    ++menuPresentations;
    menuEntries = entries;
    menuKind = kind;
    return menuSelection;
}
struct FakeSystem final : start::SystemActions {
    std::vector<start::Command> executed;
    std::wstring prompt;
    UINT flags = 0;
    int answer = IDCANCEL;
    bool succeed = true;
    int Prompt(HWND, const wchar_t* text, UINT style) override {
        prompt = text;
        flags = style;
        return answer;
    }
    bool Execute(HWND, start::Command action) override {
        executed.push_back(action);
        return succeed;
    }
};
void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(std::string(message) + " Win32=" + std::to_string(GetLastError()));
}
void VerifyPowerTransitions() {
    using lume::platform::windows::control_center::BatteryFromPower;
    SYSTEM_POWER_STATUS power{};
    power.BatteryLifePercent = 72;
    const auto unplugged = BatteryFromPower(power);
    power.ACLineStatus = AC_LINE_ONLINE;
    const auto paused = BatteryFromPower(power);
    power.BatteryFlag = BATTERY_FLAG_CHARGING | BATTERY_FLAG_HIGH;
    const auto charging = BatteryFromPower(power);
    Require(unplugged.percent == 72 && !unplugged.plugged && paused.plugged && !paused.charging &&
        charging.charging && charging.plugged && unplugged != paused && paused != charging,
        "same percentage, different power source or charging state");
    power.BatteryLifePercent = 100;
    Require(!BatteryFromPower(power).charging, "full takes precedence over a lingering charging flag");
    power.BatteryLifePercent = 0;
    power.ACLineStatus = AC_LINE_UNKNOWN;
    Require(BatteryFromPower(power).charging, "zero percent charging with unknown AC status");
    power.BatteryLifePercent = BATTERY_PERCENTAGE_UNKNOWN;
    Require(BatteryFromPower(power).percent < 0, "unknown percentage cannot show a battery");
    power.BatteryLifePercent = 72;
    for (const auto flag : {BATTERY_FLAG_UNKNOWN, BATTERY_FLAG_NO_BATTERY}) {
        power.BatteryFlag = static_cast<BYTE>(flag);
        Require(BatteryFromPower(power).percent < 0 && !BatteryFromPower(power).charging,
            "unknown or absent battery cannot report a charge");
    }
}
void VerifyAppearanceAndProjection() {
    using namespace lume::platform::windows;
    for (const bool dark : {false, true}) {
        WindowsThemeColors theme;
        theme.dark = dark; theme.background = dark ? 0x202124u : 0xf3f3f3u;
        theme.foreground = dark ? 0xffffffu : 0x1f1f1fu;
        const auto fallback = appearance::Resolve(theme, {});
        Require(!fallback.sampled && fallback.dark == dark && fallback.background == theme.background &&
            fallback.foreground == theme.foreground, "no wallpaper follows system theme");
        Require(appearance::Contrast(fallback.foreground, BlendThemeColor(dark ? 0xffffffu : 0u,
            fallback.background, fallback.opacity)) >= 4.5f, "fallback readable over opposite extreme");
        const auto overlay = appearance::Resolve(theme, {dark ? 0xffffffu : 0u}, false);
        Require(!overlay.sampled && overlay.dark == dark && overlay.background == fallback.background &&
            overlay.foreground == fallback.foreground && overlay.opacity == fallback.opacity,
            "overlay ignores wallpaper and uses conservative system tint");
        for (const auto background : {0u, 0xffffffu}) Require(appearance::Contrast(overlay.foreground,
            BlendThemeColor(background, overlay.background, overlay.opacity)) >= 4.5f,
            "overlay readable over light and dark application content");
        for (const auto color : {0u, 0xffffffu}) {
            const auto result = appearance::Resolve(theme, {color});
            Require(result.sampled && result.dark == (color == 0), "wallpaper light and dark adaptation");
            Require(result.opacity < .56f && appearance::Contrast(result.foreground,
                BlendThemeColor(color, result.background, result.opacity)) >= 4.5f, "sample contrast with visible wallpaper");
        }
        const std::vector<std::uint32_t> mixed{0, 0xffffff, 0x867f48, 0x324857};
        const auto result = appearance::Resolve(theme, mixed);
        for (const auto color : mixed) Require(appearance::Contrast(result.foreground,
            BlendThemeColor(color, result.background, result.opacity)) >= 4.5f, "mixed wallpaper text contrast");
        const auto frostedFallback = appearance::Resolve(theme, {}, true, Material::Frosted);
        Require(frostedFallback.background == 0x53585du && frostedFallback.dark &&
            frostedFallback.foreground == 0xffffffu && !frostedFallback.sampled, "neutral gray frosted fallback");
        for (const auto color : {0u, 0xffffffu})
            Require(appearance::Contrast(frostedFallback.foreground, BlendThemeColor(color,
                frostedFallback.background, frostedFallback.opacity)) >= 4.5f, "frosted fallback contrast");
        for (const auto& samples : {std::vector<std::uint32_t>{0}, std::vector<std::uint32_t>{0xffffff}, mixed}) {
            const auto frosted = appearance::Resolve(theme, samples, true, Material::Frosted);
            Require(frosted.background == frostedFallback.background && frosted.sampled &&
                frosted.opacity >= .32f && frosted.opacity <= .91f, "bounded neutral frosted tint");
            for (const auto color : samples)
                Require(appearance::Contrast(frosted.foreground, BlendThemeColor(color,
                    frosted.background, frosted.opacity)) >= 4.5f, "frosted sampled contrast");
        }
        const auto transparent = appearance::Resolve(theme, mixed, true, Material::Transparent);
        Require(transparent.sampled && transparent.opacity == appearance::TransparentHitOpacity,
            "transparent material does not add readable tint");
        const auto transparentFallback = appearance::Resolve(theme, {}, false, Material::Transparent);
        Require(!transparentFallback.sampled && transparentFallback.foreground == theme.foreground &&
            transparentFallback.opacity == appearance::TransparentHitOpacity, "transparent no sample follows text theme");
        Require(appearance::Resolve(theme, {0}, true, Material::Transparent).dark &&
            !appearance::Resolve(theme, {0xffffff}, true, Material::Transparent).dark, "transparent text color adapts");
    }
    Require(menu_bar_actions::ControlPage(Icon::Bluetooth) == Page::Bluetooth, "bluetooth page mapping");
    Require(menu_bar_actions::ControlPage(Icon::Sound) == Page::Sound, "sound page mapping");
    Require(!menu_bar_actions::ControlPage(Icon::Display), "displays are reached through control center");
    Require(menu_bar_actions::ControlPage(Icon::Battery) == Page::Battery, "power page mapping");
    Require(!menu_bar_actions::ControlPage(Icon::Focus), "no top bar focus action");
    Require(!menu_bar_actions::ControlPage(Icon::Input), "input remains separate action");
    wallpaper::StaticImage image;
    image.width = 4; image.height = 4; image.sourceWidth = 2000; image.sourceHeight = 1000;
    image.pixels = {0xffffff,0xffffff,0,0, 0xffffff,0xffffff,0,0, 0xffffff,0xffffff,0,0, 0xffffff,0xffffff,0,0};
    const RECT desktop{-1000, -200, 1000, 800}, left{-1000,-200,0,800}, right{0,-200,1000,800};
    const auto first = wallpaper_sample::ProjectColors(left, 96, desktop, DWPOS_SPAN, 0, image);
    const auto second = wallpaper_sample::ProjectColors(right, 192, desktop, DWPOS_SPAN, 0, image);
    Require(first.size() == 192 && second.size() == 192, "bounded mixed DPI sample count");
    const auto mean = [](const auto& samples) {
        float sum = 0; for (const auto color : samples) sum += appearance::Luminance(color);
        return sum / static_cast<float>(samples.size());
    };
    Require(mean(first) > .70f && mean(second) < .15f, "spanned wallpaper negative origin projection");
    const RECT translated{0,0,1000,1000};
    const auto moved = wallpaper_sample::ProjectColors(translated, 96, translated, DWPOS_FILL, 0, image);
    const auto negative = wallpaper_sample::ProjectColors(left, 96, left, DWPOS_FILL, 0, image);
    Require(moved == negative, "monitor-local sampling is translation invariant");
    image.sourceWidth = 160; image.sourceHeight = 120;
    image.pixels = {0,0,0,0, 0xffffff,0xffffff,0xffffff,0xffffff,
        0xffffff,0xffffff,0xffffff,0xffffff, 0xffffff,0xffffff,0xffffff,0xffffff};
    const RECT shortScreen{-160,-120,0,0};
    const auto standardDpi = wallpaper_sample::ProjectColors(shortScreen, 96, shortScreen, DWPOS_FILL, 0, image);
    const auto highDpi = wallpaper_sample::ProjectColors(shortScreen, 192, shortScreen, DWPOS_FILL, 0, image);
    Require(mean(highDpi) > mean(standardDpi) + .15f, "top strip follows monitor DPI in physical pixels");
    Require(wallpaper_sample::ProjectColors(shortScreen, 0, shortScreen, DWPOS_FILL, 0, image).empty(), "invalid DPI sample");
}
struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Apartment() { if (FAILED(result)) throw std::runtime_error("COM apartment=" + std::to_string(static_cast<long>(result))); }
    ~Apartment() { CoUninitialize(); }
};
struct PrivateDesktop {
    HDESK original = GetThreadDesktop(GetCurrentThreadId());
    HDESK desktop = nullptr;
    PrivateDesktop() {
        const auto name = L"Lume.MenuBar.Test." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
        desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0,
            DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU | DESKTOP_ENUMERATE | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS, nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) {
            if (desktop) CloseDesktop(desktop);
            desktop = nullptr;
            throw std::runtime_error("private desktop unavailable");
        }
    }
    ~PrivateDesktop() { SetThreadDesktop(original); if (desktop) CloseDesktop(desktop); }
};
struct Fixture {
    HWND window = nullptr;
    HMENU menu = nullptr;
    Fixture(RECT screen) {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = instance; wc.lpfnWndProc = DefWindowProcW; wc.lpszClassName = L"Lume.MenuBar.Test.Fixture";
        Require(RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "fixture class");
        menu = CreateMenu();
        const auto file = CreatePopupMenu(), child = CreatePopupMenu();
        Require(menu && file && child, "fixture menus");
        AppendMenuW(child, MF_STRING, 41, L"子命令");
        AppendMenuW(file, MF_STRING, 11, L"打开(&O)");
        AppendMenuW(file, MF_STRING | MF_CHECKED, 12, L"已选中");
        AppendMenuW(file, MF_STRING | MF_DISABLED, 13, L"不可用");
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_POPUP, reinterpret_cast<UINT_PTR>(child), L"更多");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"文件(&F)");
        window = CreateWindowExW(0, wc.lpszClassName, L"菜单栏隔离窗口", WS_OVERLAPPEDWINDOW,
            screen.left + 80, screen.top + 100, 440, 280, nullptr, menu, instance, nullptr);
        Require(window != nullptr, "fixture window");
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }
    ~Fixture() { if (window) { SetMenu(window, nullptr); DestroyWindow(window); } if (menu) DestroyMenu(menu); }
};
std::vector<MONITORINFO> Displays() {
    std::vector<MONITORINFO> result;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        MONITORINFO value{sizeof(value)};
        if (GetMonitorInfoW(monitor, &value)) reinterpret_cast<std::vector<MONITORINFO>*>(data)->push_back(value);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    return result;
}
void Pump(DWORD duration) {
    const auto until = GetTickCount64() + duration;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (GetTickCount64() >= until) break;
        Sleep(2);
    } while (true);
}
bool Apply(MenuBarRuntime& runtime, const lume::menu_bar::Preferences& preferences) {
    const bool applied = runtime.Apply(preferences);
    if (!applied) throw std::runtime_error("runtime apply failed Error=" + runtime.Error() + " Win32=" + std::to_string(GetLastError()));
    return true;
}
void Empty(const MenuBarRuntime& runtime) {
    const auto state = runtime.Inspect();
    Require(!runtime.Running() && runtime.Handles().empty(), "disabled windows");
    Require(state.bars == 0 && state.registeredAppBars == 0 && state.foregroundHooks == 0 &&
        state.objectHooks == 0 && state.statusTimer == 0 && state.eventTimer == 0 && state.autoHideTimer == 0 &&
        state.wallpaperSampler == 0 && state.wallpaperSamples == 0, "disabled resources and sampler");
}
void Verify() {
    PrivateDesktop desktop;
    Apartment apartment;
    const auto displays = Displays();
    Require(!displays.empty(), "monitor enumeration");
    auto primary = std::find_if(displays.begin(), displays.end(), [](const auto& value) { return value.dwFlags & MONITORINFOF_PRIMARY; });
    Require(primary != displays.end(), "primary monitor");
    Fixture fixture(primary->rcMonitor);
    HWND wallpaperOwner = nullptr;
    RECT wallpaperAnchor{};
    unsigned toggles = 0, dismissals = 0;
    FakeSystem system;
    MenuBarRuntime runtime;
    MenuBarRuntime::Options options;
    options.instance = GetModuleHandleW(nullptr);
    options.systemEffects = false;
    options.isolatedActions = &system;
    unsigned settingsRequests = 0, exitRequests = 0;
    bool launchpadEnabled = true;
    unsigned launchpadRequests = 0;
    HMONITOR launchpadMonitor = nullptr;
    options.launchpadAvailable = [&] { return launchpadEnabled; };
    options.openLaunchpad = [&](HMONITOR monitor) {
        ++launchpadRequests;
        launchpadMonitor = monitor;
        return lume::platform::windows::SetFullscreenOverlay(fixture.window, monitor);
    };
    options.openSettings = [&settingsRequests] { ++settingsRequests; };
    options.requestExit = [&exitRequests] { ++exitRequests; };
    options.foregroundWindow = [&fixture] { return fixture.window; };
    std::vector<std::uint32_t> wallpaperColors;
    options.wallpaperColors = [&wallpaperColors](RECT) { return wallpaperColors; };
    POINT injectedCursor{primary->rcMonitor.left + 200, primary->rcMonitor.top + 400};
    options.cursorPosition = [&injectedCursor](POINT& out) { out = injectedCursor; return true; };
    lume::menu_bar::Preferences preferences;
    preferences.enabled = false;
    Require(runtime.Initialize(options, preferences), "initialize disabled");
    Empty(runtime);
    preferences.enabled = true;
    Require(Apply(runtime, preferences), "enable runtime");
    const auto handles = runtime.Handles();
    Require(handles.size() == displays.size(), "all monitor bars");
    const auto absentAnchor = runtime.WallpaperAnchor(handles.front());
    Require(IsRectEmpty(&absentAnchor), "no wallpaper button without a handler");
    runtime.SetWallpaperHandler([&](HWND owner, RECT anchor) {
        wallpaperAnchor = anchor;
        if (owner) ++toggles;
        else ++dismissals;
        wallpaperOwner = wallpaperOwner == owner ? nullptr : owner;
    });
    const auto clickWallpaper = [&](HWND handle) {
        const auto button = runtime.WallpaperAnchor(handle);
        RECT bounds{};
        Require(GetWindowRect(handle, &bounds) && !IsRectEmpty(&button) &&
            button.left >= bounds.left && button.right <= bounds.right &&
            button.top == bounds.top && button.bottom == bounds.bottom, "screen-space wallpaper anchor");
        const auto items = runtime.StatusItems(handle);
        Require(!items.empty() && items.front().bounds.left == button.right,
            "wallpaper button abuts the status strip without overlap");
        LONG edge = button.right;
        for (const auto& item : items) {
            Require(item.icon != static_cast<unsigned>(Icon::Focus) && item.icon != static_cast<unsigned>(Icon::Display) &&
                item.bounds.left == edge && item.bounds.right > edge, "contiguous status buttons without focus or display targets");
            edge = item.bounds.right;
        }
        const auto point = MAKELPARAM((button.left + button.right) / 2 - bounds.left, (button.bottom - button.top) / 2);
        const auto before = toggles;
        SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, point);
        Require(toggles == before, "wallpaper button waits for mouse release");
        SendMessageW(handle, WM_LBUTTONUP, 0, point);
        Require(toggles == before + 1 && EqualRect(&wallpaperAnchor, &button), "wallpaper toggle uses its own monitor anchor");
    };
    for (const auto handle : handles) {
        clickWallpaper(handle);
        Require(wallpaperOwner == handle, "wallpaper opens for the selected bar");
        clickWallpaper(handle);
        Require(!wallpaperOwner, "same button toggles once without immediate reopen");
    }
    {
        const auto window = handles.front();
        clickWallpaper(window);
        const auto previous = runtime.WallpaperAnchor(window);
        const auto count = toggles;
        const auto before = dismissals;
        const auto last = runtime.StatusItems(window).back().bounds;
        preferences.wallpaperShortcut = false;
        Require(Apply(runtime, preferences) && !wallpaperOwner && dismissals == before + 1 &&
            runtime.Handles() == handles, "hiding the shortcut closes its panel without recreating bars");
        for (const auto handle : handles) {
            const auto hidden = runtime.WallpaperAnchor(handle);
            Require(IsRectEmpty(&hidden), "no wallpaper hit area on any monitor when disabled");
        }
        const auto after = runtime.StatusItems(window).back().bounds;
        Require(EqualRect(&last, &after), "disabling the shortcut keeps the status row anchored");
        RECT bounds{}; GetWindowRect(window, &bounds);
        const auto point = MAKELPARAM((previous.left + previous.right) / 2 - bounds.left,
                                      (previous.bottom - previous.top) / 2);
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(window, WM_LBUTTONUP, 0, point);
        Require(toggles == count, "the old target cannot reopen a disabled shortcut");
        preferences.wallpaperShortcut = true;
        Require(Apply(runtime, preferences) && runtime.Handles() == handles, "reenable without rebuilding bars");
        clickWallpaper(window);
        clickWallpaper(window);
    }
    {
        using StatusStrip = lume::platform::windows::control_center::StatusStrip;
        struct ResetPresenter { ~ResetPresenter() { StatusStrip::SetMenu(nullptr); } } reset;
        StatusStrip::SetMenu(PresentFixtureMenu);
        const auto handle = handles.front();
        const auto dpi = GetDpiForWindow(handle);
        const auto click = [&](int x = 20) {
            const auto point = MAKELPARAM(MulDiv(x, dpi, 96), MulDiv(15, dpi, 96));
            SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(handle, WM_LBUTTONUP, 0, point);
        };
        menuPresentations = 0; menuSelection = 1;
        clickWallpaper(handle);
        const auto before = dismissals;
        click();
        Require(!wallpaperOwner && dismissals == before + 1, "another menu dismisses the wallpaper popup");
        Require(menuPresentations == 1 && settingsRequests == 1 && menuKind == MenuKind::Start,
            "preferences opens settings from the dedicated start menu");
        const auto verifyRows = [](std::initializer_list<const wchar_t*> labels) {
            using Role = LumeWidgetMenu::Role;
            Require(menuEntries.size() == labels.size(), "six items in four groups");
            size_t index = 0;
            for (auto text : labels) {
                const auto& row = menuEntries[index++];
                Require(row.label == text && row.role == (*text ? Role::Action : Role::Separator) &&
                    !row.checked && !row.color && row.children.empty(), "localized text-only menu");
            }
        };
        verifyRows({L"偏好设置", L"", L"启动台", L"任务管理器", L"", L"重新启动", L"关机", L"", L"退出 Lumedesktop"});
        menuSelection = 0; click();
        Require(menuPresentations == 2 && settingsRequests == 1, "shared dropdown cancellation has no action");
        runtime.SetLanguage("zh-TW"); click();
        verifyRows({L"偏好設定", L"", L"啟動台", L"工作管理員", L"", L"重新啟動", L"關機", L"", L"結束 Lumedesktop"});
        runtime.SetLanguage("en"); click();
        verifyRows({L"Preferences", L"", L"Launchpad", L"Task Manager", L"", L"Restart", L"Shut Down", L"", L"Quit Lumedesktop"});
        menuSelection = menuEntries[2].command; click();
        Require(launchpadRequests == 1 && launchpadMonitor == MonitorFromWindow(handle, MONITOR_DEFAULTTONULL) &&
            !IsWindowVisible(handle) && system.executed.empty() && system.prompt.empty(),
            "launchpad covers the originating bar immediately after closing the menu");
        Require(lume::platform::windows::SetFullscreenOverlay(fixture.window, nullptr) && IsWindowVisible(handle),
            "launchpad release restores the menu bar");
        launchpadEnabled = false; click();
        Require(!menuEntries[2].enabled && launchpadRequests == 1 && system.executed.empty(),
            "a disabled Dock or launchpad cannot be activated by a stale command");
        launchpadEnabled = true;
        menuSelection = menuEntries[3].command; click();
        Require(system.executed == std::vector<start::Command>{start::TaskManager} && system.prompt.empty(),
            "task manager has no power prompt");
        for (const auto action : {start::Restart, start::ShutDown}) {
            menuSelection = menuEntries[action == start::Restart ? 5 : 6].command;
            const auto previous = system.executed.size();
            system.answer = IDCANCEL;
            click();
            Require(system.executed.size() == previous && (system.flags & MB_TYPEMASK) == MB_OKCANCEL &&
                (system.flags & MB_DEFMASK) == MB_DEFBUTTON2 &&
                system.prompt.find(action == start::Restart ? L"Restart" : L"Shut down") != std::wstring::npos,
                "each power command identifies the action and defaults to cancel");
            system.answer = 0; click();
            Require(system.executed.size() == previous, "failed prompt cannot approve a power command");
            system.answer = IDOK; click();
            Require(system.executed.size() == previous + 1 && system.executed.back() == action,
                "confirmation submits exactly the selected power command");
        }
        system.succeed = false; click();
        Require((system.flags & MB_ICONMASK) == MB_ICONERROR && system.prompt.find(L"Could not shut down") == 0,
            "Windows rejection has a visible action-specific error");
        menuSelection = menuEntries[8].command; click();
        Require(exitRequests == 1 && settingsRequests == 1 && system.executed.size() == 4,
            "quit requests shell teardown only");
        menuSelection = 4; click();
        menuSelection = start::Restart; click(52);
        Require(menuKind == MenuKind::Standard && system.executed.size() == 4 && exitRequests == 1 &&
            settingsRequests == 1, "obsolete and cross-menu commands cannot reach the start menu");
        runtime.SetLanguage("zh-CN");
    }
    Require(runtime.Inspect().registeredAppBars == 0, "isolated appbar effects");
    Require(runtime.Inspect().statusTimer == 1, "visible status timer");
    Require(runtime.Inspect().wallpaperSampler == 0 && runtime.Inspect().wallpaperSamples == 0, "isolated no wallpaper sampler");
    for (const auto& backdrop : runtime.Backdrops()) Require(!backdrop.wallpaperSampled, "no wallpaper runtime fallback");
    const auto captions = native_menu::Captions(fixture.window);
    Require(captions.size() == 1 && captions.front().text == L"文件" && captions.front().position == 0,
            "the top caption drops only the accelerator suffix and keeps the native command position");
    for (const auto handle : handles) {
        RECT bounds{}; Require(GetWindowRect(handle, &bounds) != FALSE, "bar geometry");
        const auto dpi = GetDpiForWindow(handle);
        if (MulDiv(bounds.right - bounds.left, 96, static_cast<int>(dpi)) >= 1000) {
            const auto items = runtime.StatusItems(handle);
            for (const auto icon : {Icon::Bluetooth, Icon::Sound, Icon::Center})
                Require(std::any_of(items.begin(), items.end(), [&](const auto& item) {
                    return item.icon == static_cast<unsigned>(icon) && !IsRectEmpty(&item.bounds);
                }), "visible control center page entrance");
        }
        Require(bounds.bottom - bounds.top == MulDiv(30, static_cast<int>(dpi), 96), "30 DIP height");
        WidgetBitmap frame;
        Require(runtime.CaptureFrame(handle, frame), "frame capture");
        Require(frame.width == static_cast<unsigned>(bounds.right - bounds.left) &&
            frame.height == static_cast<unsigned>(bounds.bottom - bounds.top) &&
            frame.pixels.size() == static_cast<std::size_t>(frame.width) * frame.height, "frame dimensions");
        Require(std::any_of(frame.pixels.begin(), frame.pixels.end(), [](auto pixel) { return (pixel >> 24) != 0; }), "visible frame pixels");
    }
    for (const auto color : {0u, 0xffffffu}) {
        wallpaperColors = {color};
        runtime.Refresh();
        for (const auto& backdrop : runtime.Backdrops()) {
            Require(backdrop.wallpaperSampled && backdrop.dark == (color == 0), "runtime theme follows injected wallpaper");
            if (backdrop.requestAccepted) Require(backdrop.tintOpacity < .56f && appearance::Contrast(backdrop.foregroundColor,
                lume::platform::windows::BlendThemeColor(color, backdrop.tintColor, backdrop.tintOpacity)) >= 4.5f,
                "runtime tint preserves sampled contrast");
        }
        Require(runtime.Inspect().wallpaperSampler == 0, "injected samples create no worker");
    }
    const auto materialHandles = runtime.Handles();
    const auto materialResources = runtime.Inspect();
    for (const auto material : {Material::Frosted, Material::Liquid, Material::Transparent, Material::Automatic}) {
        preferences.material = material;
        Require(Apply(runtime, preferences) && runtime.Handles() == materialHandles, "material applies without recreating windows");
        const auto resources = runtime.Inspect();
        Require(resources.registeredAppBars == materialResources.registeredAppBars &&
            resources.foregroundHooks == materialResources.foregroundHooks &&
            resources.objectHooks == materialResources.objectHooks &&
            resources.wallpaperSampler == materialResources.wallpaperSampler,
            "material applies without recreating registrations or workers");
        for (const auto& backdrop : runtime.Backdrops()) {
            Require(backdrop.material == material, "runtime reports selected material");
            if (material == Material::Transparent && !backdrop.accessibilityFallback) {
                Require(backdrop.transparent && !backdrop.requestAccepted && !backdrop.readableFallback &&
                    backdrop.accentState == 0 && backdrop.tintOpacity == appearance::TransparentHitOpacity,
                    "transparent disables native blur and painted tint");
                WidgetBitmap frame;
                Require(runtime.CaptureFrame(backdrop.window, frame), "transparent frame capture");
                const auto bottom = frame.pixels.begin() + static_cast<std::size_t>(frame.height-1)*frame.width;
                Require(std::all_of(bottom, frame.pixels.end(), [](auto pixel) { return (pixel >> 24) <= 1; }),
                    "transparent has no bottom separator");
                const auto clearPixels = std::count_if(frame.pixels.begin(), frame.pixels.end(),
                    [](auto pixel) { return (pixel >> 24) == 1; });
                Require(static_cast<std::size_t>(clearPixels) > frame.pixels.size()/2,
                    "transparent retains only minimum layered-window hit surface");
            } else if (material == Material::Frosted || material == Material::Liquid) {
                Require(!backdrop.transparent && !backdrop.widgetMaterial && !backdrop.requestAccepted &&
                    backdrop.readableFallback && backdrop.accentState == 0,
                    "isolated glass uses solid fallback without material or native blur");
            }
        }
        Require(resources.materialLeases == 0 && resources.materialsReady == 0,
            "isolated runtime does not start shared material");
    }
    auto invalidMaterial = preferences;
    invalidMaterial.material = static_cast<Material>(255);
    Require(!runtime.Apply(invalidMaterial) && runtime.Handles() == materialHandles && runtime.Error().empty(),
        "invalid material preserves live runtime");
    preferences.reserveWorkArea = false;
    wallpaperColors = {0, 0xffffff};
    clickWallpaper(runtime.Handles().front());
    Require(Apply(runtime, preferences), "disable work area reservation");
    Require(!wallpaperOwner, "rebuilding the bars dismisses the wallpaper popup");
    const auto systemTheme = lume::platform::windows::WindowsTheme();
    for (const auto& backdrop : runtime.Backdrops()) {
        Require(!backdrop.wallpaperSampled && backdrop.dark == systemTheme.dark,
            "overlay runtime uses system theme instead of wallpaper");
        if (backdrop.requestAccepted) for (const auto color : {0u, 0xffffffu})
            Require(appearance::Contrast(backdrop.foregroundColor, lume::platform::windows::BlendThemeColor(
                color, backdrop.tintColor, backdrop.tintOpacity)) >= 4.5f, "overlay runtime application contrast");
    }
    Require(runtime.Inspect().wallpaperSampler == 0, "overlay has no wallpaper worker");
    preferences.reserveWorkArea = true;
    wallpaperColors.clear(); Require(Apply(runtime, preferences), "restore work area reservation");
    Pump(100);
    const auto idle = runtime.Inspect().paintCount;
    Pump(1250);
    Require(runtime.Inspect().paintCount <= idle + displays.size(), "idle repaint budget");
    for (const auto handle : runtime.Handles()) {
        RECT bounds{};
        if (GetWindowRect(handle, &bounds) && PtInRect(&primary->rcMonitor, {bounds.left, bounds.top}))
            clickWallpaper(handle);
    }
    Require(wallpaperOwner != nullptr, "wallpaper popup on the primary display before fullscreen");
    SetWindowLongPtrW(fixture.window, GWL_STYLE, WS_POPUP);
    const auto screen = primary->rcMonitor;
    SetWindowPos(fixture.window, nullptr, screen.left, screen.top, screen.right - screen.left, screen.bottom - screen.top,
        SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
    runtime.Refresh();
    std::size_t hidden = 0;
    for (const auto handle : runtime.Handles()) if (!IsWindowVisible(handle)) ++hidden;
    Require(hidden == 1, "fullscreen only hides its monitor");
    Require(!wallpaperOwner, "fullscreen dismisses the wallpaper popup on its hidden bar");
    Require(runtime.Inspect().statusTimer == (displays.size() == 1 ? 0u : 1u), "fullscreen timer suspension");
    preferences.hideFullscreen = false;
    Require(Apply(runtime, preferences), "apply fullscreen preference");
    for (const auto handle : runtime.Handles()) Require(IsWindowVisible(handle) != FALSE, "fullscreen opt out");
    preferences.allDisplays = false;
    Require(Apply(runtime, preferences) && runtime.Handles().size() == 1, "primary monitor selection");
    RECT one{}; GetWindowRect(runtime.Handles().front(), &one);
    Require(one.left == screen.left && one.top == screen.top, "primary geometry");
    for (int cycle = 0; cycle < 3; ++cycle) {
        preferences.enabled = false; Require(Apply(runtime, preferences), "disable lifecycle"); Empty(runtime);
        preferences.enabled = true; Require(Apply(runtime, preferences), "enable lifecycle");
    }
    // Auto-hide top menu bar: hidden by default, reveals on top-edge hover, stays open for owned popups,
    // retracts after leaving, and respects fullscreen suppression.
    {
        preferences.allDisplays = true;
        preferences.hideFullscreen = true;
        preferences.reserveWorkArea = true;
        preferences.autoHide = true;
        SetWindowLongPtrW(fixture.window, GWL_STYLE, WS_OVERLAPPEDWINDOW);
        SetWindowPos(fixture.window, nullptr, screen.left + 80, screen.top + 100, 440, 280,
            SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
        injectedCursor = {screen.left + 200, screen.top + 400};
        Require(Apply(runtime, preferences), "enable auto-hide menu bar");
        const auto autoHandles = runtime.Handles();
        Require(autoHandles.size() == displays.size(), "auto-hide creates bar windows for active monitors");
        Require(runtime.Inspect().autoHideTimer == 1 && runtime.Inspect().registeredAppBars == 0 &&
            runtime.Inspect().statusTimer == 0, "auto-hide starts timer, drops AppBar reservation and suspends status timer");
        for (const auto handle : autoHandles)
            Require(!IsWindowVisible(handle), "auto-hide starts all bars hidden when cursor is away from top edge");
        HWND primaryBar = nullptr;
        for (const auto handle : autoHandles) {
            if (MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST) ==
                MonitorFromRect(&screen, MONITOR_DEFAULTTONEAREST)) { primaryBar = handle; break; }
        }
        Require(primaryBar != nullptr, "locate primary monitor bar for auto-hide");
        // Move cursor to primary monitor top edge -> reveals primary bar only.
        injectedCursor = {screen.left + 200, screen.top};
        Pump(360);
        Require(IsWindowVisible(primaryBar) != FALSE && runtime.Inspect().statusTimer == 1,
            "moving cursor to top edge reveals that monitor's menu bar");
        for (const auto handle : autoHandles) {
            if (handle != primaryBar)
                Require(!IsWindowVisible(handle), "other monitor bars stay hidden when cursor is on primary top edge");
        }
        // Keep cursor inside bar hover strip -> bar stays visible.
        injectedCursor = {screen.left + 200, screen.top + 20};
        Pump(380);
        Require(IsWindowVisible(primaryBar) != FALSE, "hovering over the revealed menu bar keeps it open");
        // An owned popup keeps the revealed bar open even when the cursor moves away.
        HWND ownedPopup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP,
            screen.left + 120, screen.top + 60, 120, 120, primaryBar, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(ownedPopup != nullptr, "create owned popup fixture");
        ShowWindow(ownedPopup, SW_SHOWNOACTIVATE);
        injectedCursor = {screen.left + 200, screen.top + 400};
        Pump(420);
        Require(IsWindowVisible(primaryBar) != FALSE, "visible owned popup keeps auto-hide menu bar open");
        DestroyWindow(ownedPopup);
        // After popup closes and cursor stays away, bar retracts after leave delay + animation.
        Pump(650);
        Require(!IsWindowVisible(primaryBar) && runtime.Inspect().statusTimer == 0,
            "menu bar retracts after popup closes and cursor leaves");
        // Fullscreen window suppresses auto-hide reveal even when cursor moves to top edge.
        SetWindowLongPtrW(fixture.window, GWL_STYLE, WS_POPUP);
        SetWindowPos(fixture.window, nullptr, screen.left, screen.top, screen.right - screen.left, screen.bottom - screen.top,
            SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
        runtime.Refresh();
        injectedCursor = {screen.left + 200, screen.top};
        Pump(300);
        Require(!IsWindowVisible(primaryBar), "fullscreen window suppresses auto-hide top-edge reveal");
        SetWindowLongPtrW(fixture.window, GWL_STYLE, WS_OVERLAPPEDWINDOW);
        SetWindowPos(fixture.window, nullptr, screen.left + 80, screen.top + 100, 440, 280,
            SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
        // Disabling auto-hide restores always-visible bars and stops auto-hide timer.
        preferences.autoHide = false;
        preferences.allDisplays = false;
        Require(Apply(runtime, preferences) && runtime.Inspect().autoHideTimer == 0 &&
            IsWindowVisible(runtime.Handles().front()) != FALSE,
            "disabling auto-hide restores always-visible menu bar");
    }
    clickWallpaper(runtime.Handles().front());
    runtime.Shutdown();
    Require(!wallpaperOwner, "shutdown dismisses the wallpaper popup");
    Pump(30);
    Empty(runtime);
    WidgetBitmap absent;
    Require(!runtime.CaptureFrame(handles.front(), absent) && absent.pixels.empty(), "released frame");
}
}
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try { VerifyPowerTransitions(); VerifyAppearanceAndProjection(); Verify(); std::cout << "menu-bar isolated runtime passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << "menu-bar runtime failed: " << error.what() << '\n'; return 1; }
}
