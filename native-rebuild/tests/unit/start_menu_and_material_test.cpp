#include "platform/windows/material/popup_transition.h"
#include "platform/windows/material/surface_material_prefs.h"
#include "platform/windows/start_menu/start_menu_catalog.h"
#include "platform/windows/start_menu/win_key_hook.h"

#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace lume::platform::windows;
using namespace lume::platform::windows::start_menu;

bool Fail(const char* message) {
    std::cerr << "FAIL: " << message << "\n";
    return false;
}

bool TestSurfaceMaterialResolutionAndJson() {
    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::FollowDock, SurfaceMaterialMode::Liquid) != SurfaceMaterialMode::Liquid)
        return Fail("FollowDock should resolve to Dock Liquid");
    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::FollowDock, SurfaceMaterialMode::Frosted) != SurfaceMaterialMode::Frosted)
        return Fail("FollowDock should resolve to Dock Frosted");
    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::FollowDock, SurfaceMaterialMode::Acrylic) != SurfaceMaterialMode::Acrylic)
        return Fail("FollowDock should resolve to Dock Acrylic");
    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::FollowDock, SurfaceMaterialMode::None) != SurfaceMaterialMode::None)
        return Fail("FollowDock should resolve to Dock None");

    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::Acrylic, SurfaceMaterialMode::Liquid) != SurfaceMaterialMode::Acrylic)
        return Fail("Explicit Acrylic should override Dock Liquid");
    if (ResolveSurfaceMaterial(SurfaceMaterialChoice::Frosted, SurfaceMaterialMode::None) != SurfaceMaterialMode::Frosted)
        return Fail("Explicit Frosted should override Dock None");

    SurfaceMaterialPrefs original{};
    original.tray = SurfaceMaterialChoice::Frosted;
    original.startMenu = SurfaceMaterialChoice::Acrylic;
    const std::string json = SerializeSurfaceMaterialPrefsJson(original);

    SurfaceMaterialPrefs parsed{};
    if (!ParseSurfaceMaterialPrefsJson(json, parsed)) return Fail("ParseSurfaceMaterialPrefsJson failed");
    if (parsed.tray != SurfaceMaterialChoice::Frosted) return Fail("tray choice round-trip mismatch");
    if (parsed.startMenu != SurfaceMaterialChoice::Acrylic) return Fail("startMenu choice round-trip mismatch");

    SurfaceMaterialPrefs bad{};
    if (ParseSurfaceMaterialPrefsJson("{not valid json", bad)) return Fail("Malformed JSON should fail");
    return true;
}

bool TestWinKeyTapStateMachine() {
    WinKeyTapStateMachine sm;

    // 1. Clean single Left Win tap -> triggers & masks Explorer Start
    auto d1 = sm.OnKeyEvent(VK_LWIN, false, false);
    if (d1.triggerStartMenu || d1.maskExplorerStart) return Fail("LWIN down must not trigger");
    auto d2 = sm.OnKeyEvent(VK_LWIN, true, false);
    if (!d2.triggerStartMenu || !d2.maskExplorerStart) return Fail("Clean LWIN up must trigger and mask");

    // 2. Clean single Right Win tap -> triggers & masks
    sm.OnKeyEvent(VK_RWIN, false, false);
    auto d3 = sm.OnKeyEvent(VK_RWIN, true, false);
    if (!d3.triggerStartMenu || !d3.maskExplorerStart) return Fail("Clean RWIN up must trigger and mask");

    // 3. Win + D combo -> must NOT trigger
    sm.OnKeyEvent(VK_LWIN, false, false);
    sm.OnKeyEvent('D', false, false);
    sm.OnKeyEvent('D', true, false);
    auto d4 = sm.OnKeyEvent(VK_LWIN, true, false);
    if (d4.triggerStartMenu || d4.maskExplorerStart) return Fail("Win+D must not trigger");

    // 4. Win + Shift + S combo -> must NOT trigger
    sm.OnKeyEvent(VK_LWIN, false, false);
    sm.OnKeyEvent(VK_LSHIFT, false, false);
    sm.OnKeyEvent('S', false, false);
    sm.OnKeyEvent('S', true, false);
    sm.OnKeyEvent(VK_LSHIFT, true, false);
    auto d5 = sm.OnKeyEvent(VK_LWIN, true, false);
    if (d5.triggerStartMenu || d5.maskExplorerStart) return Fail("Win+Shift+S must not trigger");

    // 5. Win + mouse click -> must NOT trigger
    sm.OnKeyEvent(VK_LWIN, false, false);
    sm.OnMouseButtonDown();
    auto d6 = sm.OnKeyEvent(VK_LWIN, true, false);
    if (d6.triggerStartMenu || d6.maskExplorerStart) return Fail("Win+Click must not trigger");

    // 6. Injected Win key (our own fallback SendInput) -> must be ignored
    sm.OnKeyEvent(VK_LWIN, false, true);
    auto d7 = sm.OnKeyEvent(VK_LWIN, true, true);
    if (d7.triggerStartMenu || d7.maskExplorerStart) return Fail("Injected Win key must be ignored");

    return true;
}

bool TestStartMenuCatalogSearchAndPins() {
    std::vector<StartMenuAppItem> apps{
        {L"app:edge", L"Microsoft Edge", L"msedge.exe", true, false, false, nullptr},
        {L"app:vscode", L"Visual Studio Code", L"code.exe", false, false, false, nullptr},
        {L"app:wechat", L"WeChat", L"wechat.exe", true, false, false, nullptr},
        {L"app:calc", L"Calculator", L"calc.exe", false, false, true, nullptr},
    };

    // Empty query -> pinned apps only by default
    const auto emptyRes = FilterStartMenuApps(apps, L"");
    if (emptyRes.size() != 2) return Fail("Empty query should return only pinned apps");

    // Empty query with pinnedOnly=false -> all apps
    const auto allRes = FilterStartMenuApps(apps, L"", false);
    if (allRes.size() != 4) return Fail("All apps mode should return all items");

    // Noise filter checks
    if (!ShouldFilterStartMenuNoise(L"Activate MATLAB R2024a")) return Fail("Activate MATLAB should be filtered");
    if (!ShouldFilterStartMenuNoise(L"BleachBit 调试")) return Fail("BleachBit debug should be filtered");
    if (!ShouldFilterStartMenuNoise(L"App Recovery")) return Fail("App Recovery should be filtered");
    if (!ShouldFilterStartMenuNoise(L"Application Verifier (X64)")) return Fail("Application Verifier should be filtered");
    if (ShouldFilterStartMenuNoise(L"BleachBit")) return Fail("BleachBit main app should NOT be filtered");
    if (ShouldFilterStartMenuNoise(L"Microsoft Edge")) return Fail("Microsoft Edge should NOT be filtered");
    if (ShouldFilterStartMenuNoise(L"计算器")) return Fail("Calculator should NOT be filtered");

    // Prefix match
    const auto prefixRes = FilterStartMenuApps(apps, L"we");
    if (prefixRes.size() != 1 || prefixRes[0].id != L"app:wechat") return Fail("Prefix search failed");

    // Subsequence abbreviation match ("vsc" -> "Visual Studio Code")
    const auto abbrRes = FilterStartMenuApps(apps, L"vsc");
    if (abbrRes.size() != 1 || abbrRes[0].id != L"app:vscode") return Fail("Subsequence search failed");

    // Pin JSON round-trip
    const std::vector<std::wstring> pins{L"app:edge", L"app:wechat"};
    const std::string json = SerializePinnedAppIdsJson(pins);
    std::vector<std::wstring> parsed;
    if (!ParsePinnedAppIdsJson(json, parsed)) return Fail("ParsePinnedAppIdsJson failed");
    if (parsed.size() != 2 || parsed[0] != L"app:edge" || parsed[1] != L"app:wechat")
        return Fail("Pinned IDs round-trip mismatch");

    return true;
}

bool TestPopupTransitionTimelines() {
    PopupTransition tr;
    tr.BeginOpen(PopupMotionPreset::StartMenu, lume::dock::Edge::Bottom, 660.f, 500.f, 24.f, false);
    if (!tr.Active() || tr.Timeline().size() < 20) return Fail("StartMenu open timeline should have multiple keyframes");
    if (tr.Timeline().front().lensY <= (500.f - tr.Timeline().front().lensHeight) * 0.5f)
        return Fail("Bottom-edge open should start shifted downward before rising");
    if (tr.Timeline().back().opacity < 0.99f) return Fail("Open timeline should finish opaque");

    LumeMaterialParameters holdParams{};
    tr.ApplyHoldStartToMaterial(holdParams);
    if (holdParams.opacity != 0.f || holdParams.timeline != nullptr)
        return Fail("Hold start should keep glass invisible until first frame ready");

    const int64_t beforeRebase = tr.TimelineStart();
    Sleep(2);
    tr.RebaseStartNow();
    if (tr.TimelineStart() <= beforeRebase)
        return Fail("RebaseStartNow should advance timelineStart to current QPC");

    LumeMaterialParameters params{};
    tr.ApplyToMaterial(params);
    if (params.lensOverride != 2 || !params.timeline || params.timelineCount != tr.Timeline().size())
        return Fail("ApplyToMaterial should populate V7 GPU timeline");

    // Top-edge tray should start shifted upward before dropping down
    tr.BeginOpen(PopupMotionPreset::TrayOverflow, lume::dock::Edge::Top, 280.f, 160.f, 20.f, false);
    if (tr.Timeline().front().lensY >= (160.f - tr.Timeline().front().lensHeight) * 0.5f)
        return Fail("Top-edge open should start shifted upward");

    // Close from settled open state should create a full closing timeline ending near transparent
    tr.Reset();
    tr.BeginClose(PopupMotionPreset::ControlCenter, lume::dock::Edge::Bottom, 372.f, 380.f, 22.f, false);
    if (!tr.Active() || !tr.Closing() || tr.Timeline().size() < 10)
        return Fail("Close timeline should be active");
    if (tr.Timeline().back().opacity > 0.08f) return Fail("Close timeline should fade out");

    // Reduced motion should settle immediately with no timeline
    tr.BeginOpen(PopupMotionPreset::StartMenu, lume::dock::Edge::Bottom, 660.f, 500.f, 24.f, true);
    if (tr.Active() || !tr.Timeline().empty()) return Fail("Reduced motion should not animate");
    return true;
}

}  // namespace

int main() {
    if (!TestSurfaceMaterialResolutionAndJson()) return 1;
    if (!TestWinKeyTapStateMachine()) return 1;
    if (!TestStartMenuCatalogSearchAndPins()) return 1;
    if (!TestPopupTransitionTimelines()) return 1;
    std::cout << "PASS: start_menu_and_material_test\n";
    return 0;
}
