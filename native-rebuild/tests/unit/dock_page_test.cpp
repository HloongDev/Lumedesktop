#include "apps/settings-shell/dock/dock_controller.h"
#include "apps/settings-shell/dock/dock_page.h"
#include "apps/settings-shell/material/material_settings.h"
#include "apps/settings-shell/ui/navigation.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <objbase.h>
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace lume;

void Check(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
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
        values[path] = bytes;
        return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto found = values.find(from);
        if (found == values.end()) return false;
        values[to] = std::move(found->second);
        values.erase(found);
        return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
    std::map<std::string, std::string> values;
};

void Run() {
    Files files;
    const auto tempRoot = std::filesystem::temp_directory_path() /
        ("lume-dock-page-test-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(tempRoot);
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(root, ec); }
    } cleanup{tempRoot};

    const std::vector<platform::windows::DisplayMonitor> monitors{
        {L"DISPLAY1", {0, 0, 1280, 900}, {0, 0, 1280, 860}, true, L"fixture-primary", L"Fixture display"}};
    remake::DockControllerOptions options;
    options.verification = true;
    options.watchDesktop = false;
    options.files = &files;
    options.animationScope.directory = tempRoot.wstring();
    options.monitors = [&] { return monitors; };

    remake::DockController dock;
    const auto dockPath = (tempRoot / "dock.json").u8string();
    Check(dock.Initialize(GetModuleHandleW(nullptr), dockPath, {}, {}, {}, {}, {}, false, options),
        "initialize isolated dock controller");
    dock.Refresh();

    remake::MaterialSettings materials;
    Check(materials.Initialize((tempRoot / "materials.json").u8string()), "initialize material settings");

    remake::DockPage page(dock, materials);
    const remake::PageBounds bounds{252, 720, 1600, 0};

    // Default style is classic floating panel: group 4 has 5 rows (enable, style, size, icon size, open).
    Check(!dock.Snapshot().launchpadMaximized, "default launchpad style is classic floating panel");
    page.Refresh("zh-CN");
    const auto classicRow0 = page.GuideTarget(bounds, {4, 0, 1});
    const auto classicRow4 = page.GuideTarget(bounds, {4, 4, 1});
    Check(classicRow0.bottom > classicRow0.top && classicRow4.bottom > classicRow4.top,
        "classic floating panel exposes style choice and panel size slider (5 rows in launchpad group)");

    // Switch to fullscreen style: panel size slider hides, leaving 4 rows.
    auto fullscreen = dock.Snapshot();
    fullscreen.launchpadMaximized = true;
    fullscreen.launchpadScale = 125;
    fullscreen.launchpadIconScale = 85;
    fullscreen.launchpadWidth = 1080;
    fullscreen.launchpadHeight = 640;
    fullscreen.launchpadCustomPosition = true;
    fullscreen.launchpadX = 120;
    fullscreen.launchpadY = 75;
    Check(dock.Apply(fullscreen), "apply fullscreen launchpad preferences");
    page.Refresh("zh-CN");
    const auto fullRow3 = page.GuideTarget(bounds, {4, 3, 1});
    const auto fullRow4 = page.GuideTarget(bounds, {4, 4, 1});
    Check(fullRow3.bottom > fullRow3.top && fullRow4.bottom <= fullRow4.top,
        "fullscreen style hides the floating panel size slider");

    // Clicking the Launchpad group reset restores classic floating panel, default scales, custom bounds, and 5 rows.
    for (const char* language : {"zh-CN", "zh-TW", "en"}) {
        Check(dock.Apply(fullscreen), "restore custom fullscreen launchpad before reset");
        page.Refresh(language);
        const auto headRow = page.GuideTarget(bounds, {4, 0, 1});
        Check(headRow.bottom > headRow.top &&
            page.Click(nullptr, bounds, bounds.right - 18, headRow.top - 16),
            "launchpad group reset heading is clickable");
        Check(!dock.Snapshot().launchpadMaximized &&
            dock.Snapshot().launchpadScale == dock::DefaultLaunchpadScale &&
            dock.Snapshot().launchpadIconScale == dock::DefaultLaunchpadIconScale &&
            dock.Snapshot().launchpadWidth == 0 && dock.Snapshot().launchpadHeight == 0 &&
            !dock.Snapshot().launchpadCustomPosition &&
            dock.Snapshot().launchpadX == 0 && dock.Snapshot().launchpadY == 0,
            "launchpad group reset restores classic floating panel, default scales and custom bounds");
        const auto restoredRow4 = page.GuideTarget(bounds, {4, 4, 1});
        Check(restoredRow4.bottom > restoredRow4.top,
            "restored classic launchpad shows panel size slider again");
    }

    // Navigation search finds Dock page for classic launchpad & style terms across languages.
    remake::Navigation navigation;
    for (const auto* term : {L"旧版启动台", L"悬浮面板", L"启动台样式", L"启动台大小",
                             L"舊版啟動台", L"懸浮面板", L"classic launchpad", L"floating panel", L"launchpad style"}) {
        navigation.Filter(term);
        Check(std::any_of(navigation.Visible().begin(), navigation.Visible().end(), [](const auto* item) {
            return item->page == remake::Page::Dock;
        }), "localized launchpad style search terms find the Dock page");
    }

    dock.Shutdown();
}
} // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LumeDockPageTest-" + std::to_wstring(GetCurrentProcessId()) +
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
        try { Run(); }
        catch (const std::exception& error) { failure = error.what(); }
        platform::windows::window_layer::contextReader = {};
        CoUninitialize();
    });
    ui.join();
    if (!CloseDesktop(desktop) && failure.empty()) failure = "release isolated desktop";
    if (!failure.empty()) { std::cerr << "FAIL: " << failure << '\n'; return 1; }
    std::cout << "PASS: DockPage classic/fullscreen launchpad switcher, panel size slider, group reset and search terms\n";
    return 0;
}
