#include "apps/settings-shell/dock/dock_controller.h"
#include "core/window/screen_fit.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/dock/dock_text.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"

#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace lume;
using remake::DockController;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

class Files final : public settings::IFileStore {
public:
    bool Exists(const std::string& path) const override { return values.count(path) != 0; }
    bool Read(const std::string& path, std::string& bytes) const override {
        const auto found = values.find(path);
        if (found == values.end()) return false;
        bytes = found->second;
        return true;
    }
    bool Write(const std::string& path, const std::string& bytes) override {
        if (failWrites) return false;
        values[path] = bytes;
        return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto found = values.find(from);
        if (failWrites || found == values.end()) return false;
        values[to] = std::move(found->second);
        values.erase(found);
        return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
    bool failWrites = false;
    std::map<std::string, std::string> values;
};

void Pump(unsigned milliseconds = 30) {
    const auto until = GetTickCount64() + milliseconds;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    } while (GetTickCount64() < until);
}

template<class Predicate>
bool PumpUntil(Predicate condition, unsigned timeout = 2200) {
    const auto until = GetTickCount64() + timeout;
    while (!condition() && GetTickCount64() < until) Pump(15);
    return condition();
}

HWND Find(const wchar_t* name) {
    struct Search { const wchar_t* name; HWND found = nullptr; } search{name};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
        auto& value = *reinterpret_cast<Search*>(data);
        if (window_ids::IsClass(window, value.name)) { value.found = window; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

unsigned DockWindows() {
    unsigned count = 0;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
        wchar_t name[80]{};
        GetClassNameW(window, name, 80);
        if (std::wstring_view(name).find(L"LumeNativeDesktopDock") == 0 ||
            window_ids::IsClass(window, window_ids::LaunchpadClass) ||
            window_ids::IsClass(window, window_ids::CollectionPopupClass))
            ++*reinterpret_cast<unsigned*>(data);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&count));
    return count;
}

LPARAM ManagerRunningIconPoint(HWND dock) {
    // The isolated scenario disables every fixed icon, leaving the running
    // section's separator and Lume entry.
    const std::vector<dock::Item> layout{
        {dock::Kind::Separator, {}, {}, false},
        {dock::Kind::Running, "C:\\Lume\\LumeRemake.exe", "Lume", true}
    };
    RECT client{};
    Check(GetClientRect(dock, &client) != FALSE, "read the Dock input-layer bounds");
    UINT displayDpi = GetDpiForWindow(dock);
    if (!displayDpi) displayDpi = 96;
    const float scale = static_cast<float>(displayDpi) *
        static_cast<float>(window::FitScale(1280.0 * 96 / displayDpi, 900.0 * 96 / displayDpi)) / 96.f;
    const float overlayWidth = static_cast<float>(client.right) / scale;
    const float restWidth = platform::windows::DockWindow::Width(layout, platform::windows::DockWindow::Gap);
    const float barLeft = std::max(0.f, (overlayWidth - restWidth) / 2);
    const auto slot = platform::windows::DockWindow::Slot(layout, 1, platform::windows::DockWindow::Gap);
    const auto x = static_cast<int>(std::lround((barLeft + slot.x + slot.width / 2) * scale));
    const auto y = static_cast<int>(std::lround(
        (platform::windows::DockWindow::Headroom + slot.y + slot.height / 2) * scale));
    return MAKELPARAM(x, y);
}

void ClickManagerRunningIcon(DockController& dock) {
    const HWND input = dock.Handle();
    Check(input && IsWindowVisible(input), "the Dock input layer remains visible");
    const LPARAM point = ManagerRunningIconPoint(input);
    SendMessageW(input, WM_MOUSEMOVE, 0, point);
    SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(input, WM_LBUTTONUP, 0, point);
    Pump(80);
}

dock::Preferences Read(const Files& files, const std::string& path) {
    dock::Preferences prefs;
    std::string bytes;
    Check(files.Read(path, bytes) && dock::Decode(bytes, prefs, platform::windows::dock_sources::PathKey),
        "read committed fixture preferences");
    return prefs;
}

void CheckLaunchpadReturnFrame(bool transparent) {
    platform::windows::DockWindow dock(GetModuleHandleW(nullptr), {});
    platform::windows::DockAppearance look;
    look.frosted = true;
    look.transparent = transparent;
    Check(dock.Show({{dock::Kind::Launchpad, {}, "Launchpad"}}, look), "create a Dock for the first return frame");
    const auto barAlpha = [&] {
        const auto image = dock.IconLayerBitmap();
        RECT window{};
        Check(GetWindowRect(dock.Handle(), &window), "read the Dock icon layer bounds");
        const auto bar = dock.ScreenBounds();
        const auto x = static_cast<unsigned>(bar.left - window.left + std::min(7L, (bar.right - bar.left) / 4));
        const auto y = static_cast<unsigned>((bar.bottom + bar.top) / 2 - window.top);
        Check(x < image.width && y < image.height, "sample the visible bar away from the icon");
        return image.pixels[static_cast<std::size_t>(y) * image.width + x] >> 24;
    };
    const auto original = barAlpha();
    dock.SetLaunchpadCover(true);
    Check(dock.MaterialState() == platform::windows::WidgetMaterialState::Detached &&
        !IsWindowVisible(dock.Handle()), "covered Dock releases its glass until closing");
    // No animation/warmup: reveal synchronously before the glass can deliver a window message.
    dock.SetLaunchpadCover(false);
    Check(IsWindowVisible(dock.Handle()) && IsWindowVisible(dock.BarHandle()), "return frame shows both Dock layers");
    const auto returned = barAlpha();
    Check(transparent ? returned == original : returned > original && returned >= 120,
        "the first return frame fills a glass Dock and preserves intentionally transparent Docks");
    dock.SetLaunchpadCover(true);
    dock.SetLaunchpadCover(true, true);
    dock.SetLaunchpadReturnOpacity(64);
    Check(IsWindowVisible(dock.Handle()) && IsWindowVisible(dock.BarHandle()) &&
          SendMessageW(dock.Handle(), WM_NCHITTEST, 0, 0) == HTTRANSPARENT,
          "a fading Dock is already visible but cannot receive a launchpad click");
    dock.SetLaunchpadCover(true, false);
    Check(!IsWindowVisible(dock.Handle()) && !IsWindowVisible(dock.BarHandle()),
          "reopening cancels a partially visible Dock");
    dock.SetLaunchpadCover(false);
    Check(IsWindowVisible(dock.Handle()) && SendMessageW(dock.Handle(), WM_NCHITTEST, 0, 0) != HTTRANSPARENT,
          "full release returns input to the Dock");
    dock.Stop();
}

void Scenario() {
    Files files;
    const auto path = (std::filesystem::temp_directory_path() /
        ("lume-remake-dock-" + std::to_string(GetCurrentProcessId())) / "dock.json").u8string();
    const std::vector<platform::windows::DisplayMonitor> monitors{
        {L"DISPLAY1", {0, 0, 1280, 900}, {0, 0, 1280, 860}, true, L"fixture-primary", L"Fixture display"}};
    unsigned changes = 0, displayReads = 0, managerOpens = 0;
    bool excludeMinimizedManager = false;
    HWND manager = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"Lume settings fixture",
        WS_OVERLAPPEDWINDOW, 40, 40, 360, 240, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    Check(manager && IsWindow(manager) && !IsWindowVisible(manager), "create a hidden in-memory settings window");
    remake::DockControllerOptions options;
    options.verification = true;
    options.watchDesktop = false;
    options.files = &files;
    // Keep the real private-desktop Dock, but deliberately omit its optional
    // animation hosts. A missing host may not prevent enablement or saving.
    options.animationScope.directory = std::filesystem::u8path(path).parent_path().wstring();
    options.monitors = [&] { ++displayReads; return monitors; };
    DockController dock;
    const auto initialize = [&] {
        return dock.Initialize(GetModuleHandleW(nullptr), path, [&] { ++changes; },
            [&] {
                ++managerOpens;
                if (IsIconic(manager)) ShowWindow(manager, SW_RESTORE);
                else if (!IsWindowVisible(manager)) ShowWindow(manager, SW_SHOWNA);
            }, {},
            [&] {
                return IsWindowVisible(manager) != FALSE &&
                    (!excludeMinimizedManager || !IsIconic(manager));
            },
            [&] { return manager; }, false, options);
    };
    const auto stopped = [&] {
        return !dock.Enabled() && !dock.Running() && !dock.Handle() && DockWindows() == 0;
    };
    Check(initialize() && dock.Enabled() && dock.Running() && IsWindow(dock.Handle()), "fresh Dock starts automatically");
    const auto fresh = Read(files, path);
    Check(fresh.enabled && fresh.screen == -1 && fresh.screenIdentity.empty() && fresh.edge == dock::Edge::Bottom &&
        fresh.positionMode == dock::PositionCenter && fresh.positionOffset == 0 && fresh.bottomOffset == 0 &&
        !fresh.transparent && !fresh.frosted && !fresh.acrylic && !fresh.reflection && fresh.iconSpacing == 10 &&
        fresh.iconScale == 100 && fresh.launchpadEnabled && fresh.launchpadScale == 100 && fresh.launchpadIconScale == 100 &&
        fresh.animation && fresh.animationDuration == 400 && fresh.animateRestore && fresh.animateLaunch && fresh.animateClose &&
        fresh.summonEnabled && fresh.summonMode == dock::SummonMode::Shortcut && fresh.summonShortcutCode == 0 &&
        fresh.pinned.empty() && fresh.added.empty() && fresh.collections.empty(), "portable first-run Dock and launchpad settings");
    dock.Shutdown();
    Check(initialize() && dock.Running() && dock.Snapshot().summonEnabled && !dock.Snapshot().summonShortcutCode &&
        !dock.SummonHotkeyRegistered(), "the enabled summon setting with no key survives restart without claiming a hotkey");
    Check(dock.SetEnabled(false), "disable Dock for independent icon-menu checks");
    dock.Shutdown();
    displayReads = 0;
    const auto inactive = files.values;
    Check(initialize() && stopped() && displayReads == 0, "an explicit off preference keeps the Dock dormant");
    Pump();
    Check(displayReads == 0 && files.values == inactive, "inactive Dock stays idle");

    const std::string pinnedFromMenu = "C:\\Lume\\MenuPinned.exe";
    const std::string launchpadFromMenu = "C:\\Lume\\MenuLaunchpad.exe";
    Check(dock.AddPath(pinnedFromMenu, false) && stopped() &&
        Read(files, path).pinned == std::vector<std::string>{pinnedFromMenu},
        "icon-menu pin persists while the Dock stays disabled without native windows");
    Check(dock.AddPath(launchpadFromMenu, true) && stopped() &&
        Read(files, path).added == std::vector<std::string>{launchpadFromMenu},
        "icon-menu launchpad addition persists without enabling the Dock");
    const auto menuBytes = files.values.at(path);
    Check(dock.AddPath(pinnedFromMenu, false) && dock.AddPath(launchpadFromMenu, true) &&
        files.values.at(path) == menuBytes && dock.Snapshot().pinned.size() == 1 && dock.Snapshot().added.size() == 1,
        "repeated icon-menu additions preserve one stored reference");
    files.failWrites = true;
    Check(!dock.AddPath("C:\\Lume\\Rejected.exe", false) && stopped() &&
        dock.Snapshot().pinned == std::vector<std::string>{pinnedFromMenu} && files.values.at(path) == menuBytes,
        "failed icon-menu pin preserves both committed bytes and disabled runtime");
    files.failWrites = false;
    dock.Shutdown();
    Check(initialize() && stopped() && dock.Snapshot().pinned == std::vector<std::string>{pinnedFromMenu} &&
        dock.Snapshot().added == std::vector<std::string>{launchpadFromMenu},
        "disabled Dock restores icon-menu pin and launchpad additions after restart");
    dock.Shutdown();
    files.values.clear();
    Check(initialize() && dock.Running(), "fresh fixture starts the Dock");

    Check(dock.SetEnabled(true) && dock.Running() && dock.Snapshot().animation && Read(files, path).animation,
        "first enable keeps Genie on even when its optional runtime is unavailable");
    Pump(200);
    Check(dock.SetEnabled(false), "turn off the first-run fixture");
    dock.Shutdown();
    files.values[path] = R"({"version":1,"enabled":false,"frosted":false,"pinned":[],"added":[]})";
    Check(initialize() && dock.Snapshot().animation && dock.SetEnabled(true) && Read(files, path).animation,
        "profiles without an animation key use the remake default at load and enable");
    auto seed = dock.Snapshot();
    seed.enabled = false;
    seed.animation = false;
    seed.transparent = true;
    seed.lumeVisible = false;
    seed.showRunning = false;
    Check(dock::Encode(seed, files.values[path]), "prepare independent transparent fixture");
    dock.Shutdown();
    Check(initialize() && !dock.Snapshot().animation, "load explicit animation opt-out");
    files.failWrites = true;
    Check(!dock.SetEnabled(true) && stopped() && !Read(files, path).enabled,
        "failed enable destroys native resources and preserves committed enable state");
    files.failWrites = false;
    Check(dock.SetEnabled(true) && dock.Enabled() && dock.Running() && IsWindow(dock.Handle()),
        "retry creates a real running Dock HWND");
    HWND first = dock.Handle();
    Check(GetWindowThreadProcessId(first, nullptr) == GetCurrentThreadId() &&
        (GetWindowLongPtrW(first, GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
        dock.SetEnabled(true) && dock.Handle() == first,
        "Dock belongs to UI thread, does not activate and enables idempotently");
    Pump(100);
    Check(IsWindowVisible(first) && Read(files, path).enabled && !Read(files, path).animation &&
        !dock.Snapshot().animation && !dock.Monitors().empty(),
        "native visible state and persisted enabled preference agree");

    auto next = dock.Snapshot();
    constexpr auto statusClass=L"LumeNativeDesktopStatusIcons";
    Check(!next.statusIcons && !Find(statusClass), "old preferences do not add status icons");
    next.statusIcons = true;
    next.iconScale = 82;
    next.iconSpacing = 14;
    next.reflection = true;
    next.reflectionRatio = 35;
    next.reflectionTransparency = 65;
    next.edge = dock::Edge::Left;
    next.positionMode = dock::PositionRight;
    next.positionOffset = 20;
    next.bottomOffset = 18;
    next.launchpadScale = 110;
    next.launchpadIconScale = 90;
    next.runningPreview = true;
    next.showStartMenu = false;
    next.controlCenter = false;
    next.showNotificationArea = false;
    next.screen = 1;
    next.screenIdentity = "fixture-primary";
    next.summonEnabled = true;
    next.summonMode = dock::SummonMode::Edge;
    Check(dock.Apply(next), "apply original Dock appearance, layout, display and summon settings");
    const auto status=Find(statusClass);
    RECT statusBounds{};
    Check(status && IsWindowVisible(status) && GetWindowRect(status,&statusBounds) &&
        statusBounds.top==monitors.front().work.top && statusBounds.right==monitors.front().work.right &&
        (GetWindowLongPtrW(status,GWL_EXSTYLE)&WS_EX_NOACTIVATE) && Read(files,path).statusIcons,
        "optional status icons live at the upper right of the selected work area");
    const auto confirmed = dock.Snapshot();
    const auto committed = files.values.at(path);
    Check(Read(files, path).iconScale == 82 && Read(files, path).edge == dock::Edge::Left &&
        Read(files, path).summonMode == dock::SummonMode::Edge, "appearance and edge summon are durably saved");
    RECT bar{};
    Check(GetWindowRect(Find(window_ids::DockBarClass), &bar) &&
        bar.bottom - bar.top > bar.right - bar.left, "left-edge setting changes real native bar orientation");
    auto rejected = confirmed;
    rejected.statusIcons = false;
    rejected.iconScale = 110;
    rejected.edge = dock::Edge::Top;
    files.failWrites = true;
    Check(!dock.Apply(rejected) && dock.Snapshot().iconScale == confirmed.iconScale &&
        dock.Snapshot().edge == confirmed.edge && files.values.at(path) == committed && dock.Running(),
        "failed settings write rolls back live appearance and preserves stored bytes");
    files.failWrites = false;
    Check(Find(statusClass) && dock.Snapshot().statusIcons, "failed save restores status icons");
    auto invalid = confirmed;
    invalid.iconScale = 1000;
    Check(!dock.Apply(invalid) && dock.Snapshot().iconScale == confirmed.iconScale,
        "out-of-range setting is rejected before changing runtime");

    dock.Shutdown();
    Check(!IsWindow(first) && !Find(statusClass) && DockWindows() == 0 && Read(files, path).enabled,
        "shutdown destroys native windows while retaining restart intent");
    Check(initialize() && dock.Running() && !dock.Snapshot().animation && dock.Snapshot().iconScale == 82 &&
        dock.Snapshot().edge == dock::Edge::Left && dock.Snapshot().summonMode == dock::SummonMode::Edge &&
        dock.Snapshot().screenIdentity == "fixture-primary", "restart restores appearance, display identity and edge summon");
    dock.SetLanguage("zh-TW");
    Check(Find(statusClass) && dock.Snapshot().statusIcons, "restored status icons follow the language change");
    Check(platform::windows::dock_ui::Language() == "zh-TW", "runtime accepts traditional language");
    dock.SetLanguage("en");
    Check(platform::windows::dock_ui::Language() == "en", "runtime accepts English language");
    Check(dock.OpenLaunchpad(MonitorFromWindow(dock.Handle(), MONITOR_DEFAULTTONEAREST)),
          "open native launchpad from the menu bar's monitor");
    RECT launchpadBounds{};
    MONITORINFO launchpadMonitor{sizeof(launchpadMonitor)};
    const auto fullPad=Find(window_ids::LaunchpadClass);
    const auto dockCovered = [&] {
        const auto barWindow = Find(window_ids::DockBarClass);
        return barWindow && IsWindow(dock.Handle()) && !IsWindowVisible(dock.Handle()) &&
            !IsWindowVisible(barWindow);
    };
    const auto glassSuspended = [&] {
        return GetPropW(Find(window_ids::DockBarClass), window_ids::DockLaunchpadCoverProp) != nullptr;
    };
    const auto dockVisible = [&] {
        const auto barWindow = Find(window_ids::DockBarClass);
        return barWindow && IsWindowVisible(dock.Handle()) && IsWindowVisible(barWindow) &&
            !GetPropW(barWindow, window_ids::DockLaunchpadCoverProp);
    };
    Check(IsWindowVisible(fullPad) && !dockCovered() && !glassSuspended() && dockVisible(),
        "default classic floating panel keeps the Dock visible");
    Check(PumpUntil([&] {
        return GetWindowRect(fullPad, &launchpadBounds) &&
            GetMonitorInfoW(MonitorFromWindow(fullPad, MONITOR_DEFAULTTONEAREST), &launchpadMonitor) &&
            launchpadBounds.right - launchpadBounds.left < launchpadMonitor.rcMonitor.right - launchpadMonitor.rcMonitor.left;
    }), "default classic floating launchpad stays compact");
    Check(dock.ToggleLaunchpad(), "close classic launchpad");
    Check(PumpUntil([&] { return !IsWindowVisible(fullPad) && dockVisible(); }),
        "classic launchpad closes cleanly");
    auto maximized = dock.Snapshot();
    maximized.launchpadMaximized = true;
    Check(dock.Apply(maximized) && dock.ToggleLaunchpad(), "open the saved maximized launchpad");
    Check(PumpUntil([&] {
        return GetWindowRect(fullPad, &launchpadBounds) &&
            GetMonitorInfoW(MonitorFromWindow(fullPad, MONITOR_DEFAULTTONEAREST), &launchpadMonitor) &&
            EqualRect(&launchpadBounds, &launchpadMonitor.rcMonitor);
    }), "fullscreen launchpad fills the monitor");
    const auto topmost = [&] {
        return (GetWindowLongPtrW(dock.Handle(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    };
    Check(dockCovered() && glassSuspended(), "saved fullscreen preference hides both Dock layers and suspends the glass");
    Check(dock.ToggleLaunchpad(), "close the maximized launchpad");
    Check(IsWindowVisible(fullPad) ? dockCovered() : dockVisible(),
        "the resident Dock stays hidden on the first frame of the close");
    Check(PumpUntil(dockVisible), "the resident Dock returns as the grid recedes");
    if (IsWindowVisible(fullPad))
        Check(SendMessageW(dock.Handle(), WM_NCHITTEST, 0, 0) == HTTRANSPARENT,
            "a partially returned Dock does not accept clicks");
    Check(dock.ToggleLaunchpad(), "reopen the maximized launchpad");
    Pump(350);
    Check(IsWindowVisible(fullPad) && dockCovered() && glassSuspended(), "a rapid reopen suspends the Dock material again");
    auto compact = dock.Snapshot();
    compact.launchpadMaximized = false;
    files.failWrites = true;
    Check(!dock.Apply(compact) && dock.Snapshot().launchpadMaximized && dockCovered(),
        "a failed restore save preserves the preference and effective Dock visibility");
    files.failWrites = false;
    Check(dock.Apply(compact) && !dock.Snapshot().launchpadMaximized && dockVisible(),
        "switching back to classic panel reveals the Dock immediately");
    Check(dock.ToggleLaunchpad(), "close the restored classic launchpad");
    Check(PumpUntil([&] { return !IsWindowVisible(fullPad) && dockVisible(); }),
        "the Dock stays available after closing the classic launchpad");
    auto summoned = compact;
    summoned.launchpadMaximized = true;
    summoned.summonMode = dock::SummonMode::Shortcut;
    summoned.summonShortcutCode = 6 * 256 + VK_F24;  // Ctrl+Shift+F24, sent directly below.
    Check(dock.Apply(summoned) && dock.SummonHotkeyRegistered(), "register the isolated summon shortcut");
    const auto helper = FindWindowExW(HWND_MESSAGE, nullptr, L"LumeDockSession", nullptr);
    Check(helper != nullptr, "find the current isolated Dock helper");
    SendMessageW(helper, WM_HOTKEY, 0x7b6, 0);
    Check(topmost() && dock.ToggleLaunchpad(), "open the full launchpad with an already summoned Dock");
    Pump(80);
    Check(dockCovered(), "a summoned Dock is hidden too");
    Check(dock.ToggleLaunchpad(), "start closing the fullscreen launchpad");
    if (IsWindowVisible(fullPad))
        Check(dockCovered(), "the summoned Dock stays hidden while the launchpad closes");
    Check(PumpUntil([&] { return !IsWindowVisible(fullPad) && topmost() && dockVisible(); }),
        "the summoned Dock returns after the backdrop finishes closing");
    SendMessageW(helper, WM_HOTKEY, 0x7b6, 0);
    Check(!topmost() && dockVisible() && dock.Apply(compact),
        "the original summon owner can restore the Dock itself");
    Check(dock.AddPath(launchpadFromMenu, true) && dock.Running() &&
        Read(files, path).added == std::vector<std::string>{launchpadFromMenu},
        "a live Dock session commits icon-menu launchpad additions");
    const auto liveMenuBytes = files.values.at(path);
    files.failWrites = true;
    Check(!dock.AddPath("C:\\Lume\\RejectedLive.exe", true) && dock.Running() &&
        dock.Snapshot().added == std::vector<std::string>{launchpadFromMenu} && files.values.at(path) == liveMenuBytes,
        "a live session rolls back a failed icon-menu launchpad save");
    files.failWrites = false;

    Check(dock.ResetAppearance() && dock.Snapshot().enabled && dock.Snapshot().animation && Read(files, path).animation &&
        dock.Snapshot().iconScale == dock::DefaultIconScale && dock.Snapshot().edge == dock::Edge::Bottom &&
        dock.Snapshot().summonMode == dock::SummonMode::Edge && dock.Snapshot().runningPreview,
        "reset restores original appearance defaults and preserves independent selections");
    Check(dock.SetEnabled(false), "disable running Dock");
    dock.Refresh();
    Check(stopped() && !Find(statusClass) && !Read(files, path).enabled, "posted-refresh cleanup retires disabled session and windows");
    dock.Shutdown();
    Check(initialize() && stopped(), "disabled state survives restart");
    Check(changes >= 5, "settings and runtime changes notify the shell");
    auto direct = dock.Snapshot();
    direct.enabled = true;
    direct.transparent = true;
    direct.iconScale = 76;
    Check(dock.Apply(direct) && dock.Running() && dock.Snapshot().iconScale == 76,
        "first direct settings transaction applies its requested appearance");

    // SettingsShell's running-section predicate intentionally uses window
    // visibility, which remains true for an iconic (minimized) top-level HWND.
    // Exercise that predicate through the real DockSession/Controller pipeline.
    auto managerRun = dock.Snapshot();
    managerRun.enabled = true;
    managerRun.animation = false;
    managerRun.iconScale = 100;
    managerRun.iconSpacing = static_cast<int>(platform::windows::DockWindow::Gap);
    managerRun.edge = dock::Edge::Bottom;
    managerRun.positionMode = dock::PositionCenter;
    managerRun.screen = 1;
    managerRun.screenIdentity = "fixture-primary";
    managerRun.launchpadEnabled = false;
    managerRun.lumeVisible = false;
    managerRun.showStartMenu = false;
    managerRun.showNotificationArea = false;
    managerRun.controlCenter = false;
    managerRun.showRunning = true;
    managerRun.runningPreview = false;
    managerRun.pinned.clear();
    ShowWindow(manager, SW_SHOWNA);
    Check(IsWindowVisible(manager) && !IsIconic(manager) && dock.Apply(managerRun),
        "opening settings adds its running-section item when the manager HWND is visible");
    Pump(100);
    const auto opensBeforeVisibleClick = managerOpens;
    ClickManagerRunningIcon(dock);
    Check(managerOpens == opensBeforeVisibleClick + 1 && IsWindowVisible(manager) && !IsIconic(manager),
        "the visible manager's running item activates its original HWND");

    ShowWindow(manager, SW_MINIMIZE);
    Check(IsWindowVisible(manager) && IsIconic(manager), "minimize the manager without hiding its HWND");
    // Negative control: this was the old predicate. It removes the item while
    // the HWND is minimized, so the same running-icon point cannot open it.
    excludeMinimizedManager = true;
    dock.Refresh();
    Pump(100);
    const auto opensBeforeLegacyClick = managerOpens;
    ClickManagerRunningIcon(dock);
    Check(managerOpens == opensBeforeLegacyClick && IsWindowVisible(manager) && IsIconic(manager),
        "the former visible-and-not-minimized predicate removes the manager from Running apps");

    excludeMinimizedManager = false;
    dock.Refresh();
    Pump(100);
    const auto opensBeforeMinimizedClick = managerOpens;
    ClickManagerRunningIcon(dock);
    Check(managerOpens == opensBeforeMinimizedClick + 1 && IsWindowVisible(manager) && !IsIconic(manager),
        "the minimized manager remains in Running apps and its icon restores the same HWND");

    ShowWindow(manager, SW_MINIMIZE);
    managerRun.runningPreview = true;
    Check(dock.Apply(managerRun), "enable running previews while the manager is minimized");
    Pump(100);
    const auto opensBeforePreviewModeClick = managerOpens;
    ClickManagerRunningIcon(dock);
    Check(managerOpens == opensBeforePreviewModeClick + 1 && IsWindowVisible(manager) && !IsIconic(manager),
        "the minimized manager remains clickable when Running previews are enabled");

    ShowWindow(manager, SW_HIDE);
    Check(!IsWindowVisible(manager), "simulate closing settings to the tray");
    dock.Refresh();
    Pump(100);
    const auto opensBeforeHiddenClick = managerOpens;
    const HWND input = dock.Handle();
    const LPARAM formerIcon = ManagerRunningIconPoint(input);
    SendMessageW(input, WM_MOUSEMOVE, 0, formerIcon);
    SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, formerIcon);
    SendMessageW(input, WM_LBUTTONUP, 0, formerIcon);
    Pump(80);
    Check(managerOpens == opensBeforeHiddenClick && !IsWindowVisible(manager),
        "a manager hidden to the tray leaves no running-section hit target");
    ShowWindow(manager, SW_SHOWNA);
    dock.Refresh();
    Pump(100);
    const auto opensBeforeReopenedClick = managerOpens;
    ClickManagerRunningIcon(dock);
    Check(managerOpens == opensBeforeReopenedClick + 1 && IsWindowVisible(manager) && !IsIconic(manager),
        "the running item returns after the tray makes the original manager visible");

    dock.Shutdown();
    options.monitors = [] { return std::vector<platform::windows::DisplayMonitor>{}; };
    Check(!initialize() && dock.Enabled() && !dock.Running() && !dock.Handle(),
        "missing display reports failed runtime and retains saved startup intent");
    Check(dock.SetEnabled(false) && stopped() && !Read(files, path).enabled,
        "failed startup can be disabled without creating native windows");
    dock.Shutdown();

    const auto malformed = path + ".invalid";
    files.values[malformed] = "{";
    Check(!dock.Initialize(GetModuleHandleW(nullptr), malformed, {}, {}, {}, {}, {}, false, options) &&
        dock.Error() == "load" && files.values.at(malformed) == "{" && DockWindows() == 0,
        "malformed independent profile reports load failure without mutation");
    dock.Shutdown();
    if (IsWindow(manager)) DestroyWindow(manager);
    CheckLaunchpadReturnFrame(false);
    CheckLaunchpadReturnFrame(true);
    platform::windows::dock_ui::SetLanguage("zh-CN");
}
} // namespace

int main(int argc,char**) {
    if(argc==1) {
        const auto desktopName=L"LumeDockProcess-"+std::to_wstring(GetCurrentProcessId());
        const auto processDesktop=CreateDesktopW(desktopName.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if(!processDesktop)return 1;
        wchar_t executable[32768]{};
        GetModuleFileNameW(nullptr,executable,32768);
        auto command=std::wstring(L"\"")+executable+L"\" --isolated";
        STARTUPINFOW startup{sizeof(startup)};startup.lpDesktop=const_cast<wchar_t*>(desktopName.c_str());
        PROCESS_INFORMATION child{};
        DWORD code=1;
        if(CreateProcessW(nullptr,command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&startup,&child)) {
            if(WaitForSingleObject(child.hProcess,28000)==WAIT_OBJECT_0)GetExitCodeProcess(child.hProcess,&code);
            else TerminateProcess(child.hProcess,1);
            CloseHandle(child.hThread);CloseHandle(child.hProcess);
        }
        CloseDesktop(processDesktop);return static_cast<int>(code);
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LumeRemakeDockTest-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) { std::cerr << "FAIL: create isolated desktop\n"; return 1; }
    std::string failure;
    std::thread ui([&] {
        if (!SetThreadDesktop(desktop) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
            failure = "initialize isolated UI thread";
            return;
        }
        platform::windows::window_layer::contextReader = [] { return platform::windows::window_layer::Context{}; };
        try { Scenario(); }
        catch (const std::exception& error) { failure = error.what(); }
        platform::windows::window_layer::contextReader = {};
        CoUninitialize();
    });
    ui.join();
    if (!CloseDesktop(desktop) && failure.empty()) failure = "release isolated desktop";
    if (!failure.empty()) { std::cerr << "FAIL: " << failure << '\n'; return 1; }
    std::cout << "remake Dock native lifecycle, persistence, settings, rollback and edge restore checks passed\n";
    return 0;
}
