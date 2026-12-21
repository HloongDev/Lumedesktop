#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace lume::platform::windows::watchdog {

struct WatchdogCommandArgs {
    bool isWatchdogMode = false;
    std::uint32_t parentPid = 0;
    std::uint32_t origTaskbarState = 0;
};

// Parses "--watchdog <pid> [--orig-tb <state>]" from the process command line.
WatchdogCommandArgs ParseCommandLine(const wchar_t* cmdLine);

// Pure geometry helper: computes the restored primary monitor work area given
// the monitor bounds and Explorer's taskbar bounds.
RECT ComputeRestoredPrimaryWorkArea(const RECT& monitorRc,
                                    const RECT& trayRc,
                                    bool trayValid,
                                    bool trayAutoHide);

// Named manual-reset event signaling a graceful parent shutdown.
std::wstring GracefulExitEventName(DWORD pid);

// Spawns a lightweight, windowless child ("LumeShell.exe --watchdog <pid>")
// that restores the native taskbar and work area if the parent crashes or is killed.
void StartForCurrentProcess();

// Signals the watchdog that the parent is exiting cleanly so it exits silently.
void NotifyGracefulExit();

// Unconditionally restores Explorer taskbars (visibility, region, opacity,
// auto-hide state) and primary monitor SPI_SETWORKAREA.
void EmergencyRecoverDesktop(UINT origTaskbarState = 0);

// Entry point for the "--watchdog" child process.
int RunWatchdogMain(const WatchdogCommandArgs& args);

}  // namespace lume::platform::windows::watchdog
