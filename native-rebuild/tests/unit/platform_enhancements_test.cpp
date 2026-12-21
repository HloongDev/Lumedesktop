#include "platform/windows/compat_rules.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/perf_state.h"
#include "platform/windows/taskbar/watchdog_guard.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

int g_failures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void TestWatchdogCommandLineAndWorkArea() {
    using namespace lume::platform::windows::watchdog;
    {
        const auto args = ParseCommandLine(L"\"C:\\Program Files\\Lume\\LumeShell.exe\" --watchdog 4321 --orig-tb 2");
        Check(args.isWatchdogMode, "parses --watchdog mode");
        Check(args.parentPid == 4321u, "parses parent pid");
        Check(args.origTaskbarState == 2u, "parses orig taskbar state");
    }
    {
        const auto args = ParseCommandLine(L"LumeShell.exe --tray-only");
        Check(!args.isWatchdogMode && args.parentPid == 0u, "non-watchdog command line stays false");
    }

    const RECT mon{0, 0, 1920, 1080};
    {
        const RECT bottomTray{0, 1032, 1920, 1080};
        const RECT work = ComputeRestoredPrimaryWorkArea(mon, bottomTray, true, false);
        Check(work.left == 0 && work.top == 0 && work.right == 1920 && work.bottom == 1032,
              "bottom taskbar reduces work area bottom");
    }
    {
        const RECT topTray{0, 0, 1920, 48};
        const RECT work = ComputeRestoredPrimaryWorkArea(mon, topTray, true, false);
        Check(work.top == 48 && work.bottom == 1080, "top taskbar reduces work area top");
    }
    {
        const RECT leftTray{0, 0, 64, 1080};
        const RECT work = ComputeRestoredPrimaryWorkArea(mon, leftTray, true, false);
        Check(work.left == 64 && work.right == 1920, "left taskbar reduces work area left");
    }
    {
        const RECT bottomTray{0, 1032, 1920, 1080};
        const RECT work = ComputeRestoredPrimaryWorkArea(mon, bottomTray, true, true);
        Check(work.bottom == 1080, "auto-hide taskbar keeps full monitor work area");
    }
}

void TestFrameClockLogic() {
    using namespace lume::platform::windows::frame_clock_logic;
    Check(IsFastSpin(0.1, 0.8), "sub-millisecond wait and frame interval triggers fast-spin");
    Check(!IsFastSpin(0.2, 4.16), "240Hz real frame interval does not false-trigger fast-spin");
    Check(ClampDisplayRefreshHz(30) == 120, "invalid low Hz defaults to 120");
    Check(ClampDisplayRefreshHz(144) == 144, "144Hz preserved");
    Check(ClampDisplayRefreshHz(360) == 240, "high Hz clamped to 240");
    Check(!ShouldReleaseHighRefreshBoost(true, true, 10.0, 5.0), "boost held while animating");
    Check(!ShouldReleaseHighRefreshBoost(true, false, 4.5, 5.0), "boost held during 2s cooldown");
    Check(ShouldReleaseHighRefreshBoost(true, false, 5.0, 5.0), "boost released after cooldown");

    const double period = 1.0 / 120.0;
    const double d1 = ComputeNextFrameDeadline(1.0, 0.0, period);
    Check(std::abs(d1 - (1.0 + period)) < 1e-6, "initial deadline anchors to now + period");
    const double d2 = ComputeNextFrameDeadline(1.0 + period * 0.9, d1, period);
    Check(std::abs(d2 - (d1 + period)) < 1e-6, "steady deadline steps by exact period without drift");
}

void TestCompatRules() {
    using namespace lume::platform::windows;
    CompatRules::ResetForTesting();
    {
        const auto qq = CompatRules::Evaluate(L"C:\\Program Files\\Tencent\\QQ\\QQ.exe", L"TXGuiFoundation");
        Check(qq.matched && qq.bypassMinimizeAnimation && qq.preferScRestore,
              "builtin QQ rule bypasses minimize animation and prefers SC_RESTORE");
    }
    {
        const auto wps = CompatRules::Evaluate(L"", L"KSO_MainWindow");
        Check(wps.matched && wps.bypassMinimizeAnimation, "wildcard KSO* matches WPS class");
    }
    {
        const auto snip = CompatRules::Evaluate(L"Snipaste.exe", L"Qt5QWindowToolSaveBits");
        Check(snip.matched && snip.ignoreFloatingWindow, "Snipaste rule ignores floating tool window");
    }
    {
        const bool ok = CompatRules::ApplyJson(
            R"({"version":1,"rules":[{"id":"custom","exeNames":["customapp.exe"],"windowClasses":["*CustomOverlay*"],"ignoreFloatingWindow":true,"preferScRestore":true}]})",
            false);
        Check(ok, "ApplyJson accepts valid JSON");
        const auto hit = CompatRules::Evaluate(L"D:\\Apps\\CustomApp.exe", L"");
        Check(hit.matched && hit.ignoreFloatingWindow && hit.preferScRestore,
              "hot-reloaded custom rule matches exe");
        const auto hitCls = CompatRules::Evaluate(L"", L"MyCustomOverlayWnd");
        Check(hitCls.matched && hitCls.ignoreFloatingWindow,
              "hot-reloaded custom rule matches *wildcard* class");
    }
    CompatRules::ResetForTesting();
}

void TestPerfStateAndGpuDetection() {
    using namespace lume::platform::windows::perf;
    SetSessionLocked(false);
    SetFullscreenOrGameActive(false);
    SetPowerSaverActive(false);
    Check(CurrentPowerTier() == PowerTier::SilentIdle, "default power tier is SilentIdle");
    Check(!ShouldSkipBackgroundTick() && !ShouldSkipHeavyTelemetry(), "idle does not skip background/telemetry");

    {
        ScopedUiAnimation a(true);
        Check(CurrentPowerTier() == PowerTier::Interactive, "animation raises tier to Interactive");
        Check(ShouldSkipBackgroundTick(), "Interactive yields background ticks");
        Check(!ShouldSkipHeavyTelemetry(), "Interactive alone does not freeze telemetry");
        {
            ScopedUiAnimation b(true);
            Check(IsUiAnimating(), "nested animation keeps active count > 0");
        }
        Check(IsUiAnimating(), "leaving inner animation still keeps outer active");
    }
    Check(!IsUiAnimating() && CurrentPowerTier() == PowerTier::SilentIdle, "releasing all animations returns SilentIdle");

    SetFullscreenOrGameActive(true);
    Check(CurrentPowerTier() == PowerTier::FrozenBackground, "fullscreen/game enters FrozenBackground");
    Check(ShouldSkipBackgroundTick() && ShouldSkipHeavyTelemetry(), "FrozenBackground pauses background and telemetry");
    SetFullscreenOrGameActive(false);

    SetPowerSaverActive(true);
    Check(ShouldSkipHeavyTelemetry(), "power saver skips heavy telemetry");
    SetPowerSaverActive(false);

    // Idle trim cadence
    Storage().lastActivityMs.store(1000, std::memory_order_relaxed);
    Storage().lastTrimMs.store(0, std::memory_order_relaxed);
    Check(!ConsumeIdleTrimDue(15000, 20000, 60000), "idle < 20s must not trim");
    Check(ConsumeIdleTrimDue(25000, 20000, 60000), "idle >= 20s triggers trim");
    Check(!ConsumeIdleTrimDue(30000, 20000, 60000), "trim cooldown prevents thrashing");

    // Integrated vs Discrete GPU classification
    constexpr std::uint64_t kMB = 1024ull * 1024ull;
    Check(IsIntegratedGpuAdapter(0x8086, 128 * kMB, L"Intel(R) Iris(R) Xe Graphics"), "Intel Iris Xe is iGPU");
    Check(IsIntegratedGpuAdapter(0x1002, 512 * kMB, L"AMD Radeon(TM) Graphics"), "AMD Radeon iGPU is iGPU");
    Check(IsIntegratedGpuAdapter(0x1414, 0, L"Microsoft Basic Render Driver"), "WARP is treated as light GPU");
    Check(!IsIntegratedGpuAdapter(0x10DE, 8192 * kMB, L"NVIDIA GeForce RTX 4060 Laptop GPU"), "RTX 4060 is discrete GPU");
    Check(!IsIntegratedGpuAdapter(0x1002, 8192 * kMB, L"AMD Radeon RX 7600M"), "RX 7600M is discrete GPU");
    Check(!IsIntegratedGpuAdapter(0x8086, 8192 * kMB, L"Intel(R) Arc(TM) A750 Graphics"), "Intel Arc 8GB is discrete GPU");
}

}  // namespace

int main() {
    TestWatchdogCommandLineAndWorkArea();
    TestFrameClockLogic();
    TestCompatRules();
    TestPerfStateAndGpuDetection();
    if (g_failures > 0) {
        std::fprintf(stderr, "TOTAL FAILURES: %d\n", g_failures);
        return 1;
    }
    std::printf("PASS platform enhancements (watchdog, frame clock, compat rules, perf state & iGPU)\n");
    return 0;
}
