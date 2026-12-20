#include "platform/windows/taskbar/watchdog_guard.h"
#include "platform/windows/diagnostics/runtime_log.h"

#include <shellapi.h>
#include <dwmapi.h>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <vector>

namespace lume::platform::windows::watchdog {
namespace {

HANDLE g_gracefulExitEvent = nullptr;

HWND FindExplorerPrimaryTray() {
    for (HWND w = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); w;
         w = FindWindowExW(nullptr, w, L"Shell_TrayWnd", nullptr)) {
        if (!GetPropW(w, L"LumeTrayProxyWindow")) return w;
    }
    return nullptr;
}

std::vector<std::wstring> SplitArgs(const wchar_t* cmdLine) {
    std::vector<std::wstring> out;
    if (!cmdLine) return out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdLine, &argc);
    if (!argv) return out;
    out.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
    LocalFree(argv);
    return out;
}

bool ParseU32(const std::wstring& token, std::uint32_t& out) {
    if (token.empty()) return false;
    wchar_t* end = nullptr;
    const unsigned long value = std::wcstoul(token.c_str(), &end, 10);
    if (!end || *end != L'\0') return false;
    out = static_cast<std::uint32_t>(value);
    return true;
}

void RestoreTaskbarWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (GetPropW(hwnd, L"LumeTrayProxyWindow")) return;
    SetWindowRgn(hwnd, nullptr, TRUE);
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_LAYERED) {
        COLORREF key = 0;
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 255) {
            SetLayeredWindowAttributes(hwnd, key, 255, LWA_ALPHA);
        }
    }
    BOOL cloak = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    ShowWindowAsync(hwnd, SW_SHOWNA);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_FRAMECHANGED);
}

}  // namespace

WatchdogCommandArgs ParseCommandLine(const wchar_t* cmdLine) {
    WatchdogCommandArgs args;
    const auto tokens = SplitArgs(cmdLine);
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (_wcsicmp(tokens[i].c_str(), L"--watchdog") == 0 && i + 1 < tokens.size()) {
            std::uint32_t pid = 0;
            if (ParseU32(tokens[i + 1], pid) && pid > 0) {
                args.isWatchdogMode = true;
                args.parentPid = pid;
                ++i;
            }
        } else if (_wcsicmp(tokens[i].c_str(), L"--orig-tb") == 0 && i + 1 < tokens.size()) {
            std::uint32_t state = 0;
            if (ParseU32(tokens[i + 1], state)) {
                args.origTaskbarState = state;
                ++i;
            }
        }
    }
    return args;
}

RECT ComputeRestoredPrimaryWorkArea(const RECT& monitorRc,
                                    const RECT& trayRc,
                                    bool trayValid,
                                    bool trayAutoHide) {
    RECT work = monitorRc;
    if (!trayValid || trayAutoHide || IsRectEmpty(&trayRc)) return work;
    const LONG monW = monitorRc.right - monitorRc.left;
    const LONG monH = monitorRc.bottom - monitorRc.top;
    const LONG trayW = trayRc.right - trayRc.left;
    const LONG trayH = trayRc.bottom - trayRc.top;
    if (monW <= 0 || monH <= 0 || trayW <= 0 || trayH <= 0) return work;

    if (trayW >= monW / 2 && trayH < monH / 2) {
        // Horizontal taskbar (bottom or top).
        if (trayRc.top > monitorRc.top + monH / 2) {
            work.bottom = (trayRc.top > monitorRc.top) ? trayRc.top : monitorRc.bottom;
        } else if (trayRc.bottom < monitorRc.top + monH / 2) {
            work.top = (trayRc.bottom < monitorRc.bottom) ? trayRc.bottom : monitorRc.top;
        }
    } else if (trayH >= monH / 2 && trayW < monW / 2) {
        // Vertical taskbar (left or right).
        if (trayRc.left > monitorRc.left + monW / 2) {
            work.right = (trayRc.left > monitorRc.left) ? trayRc.left : monitorRc.right;
        } else if (trayRc.right < monitorRc.left + monW / 2) {
            work.left = (trayRc.right < monitorRc.right) ? trayRc.right : monitorRc.left;
        }
    }
    return work;
}

std::wstring GracefulExitEventName(DWORD pid) {
    return L"Local\\LumeShellGracefulExit_" + std::to_wstring(pid);
}

void StartForCurrentProcess() {
    if (g_gracefulExitEvent) return;
    const DWORD selfPid = GetCurrentProcessId();
    const std::wstring eventName = GracefulExitEventName(selfPid);
    g_gracefulExitEvent = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
    if (!g_gracefulExitEvent) return;

    UINT origState = 0;
    if (const HWND tray = FindExplorerPrimaryTray()) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = tray;
        origState = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
    }

    std::wstring exe(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!len || len >= exe.size()) return;
    exe.resize(len);

    std::wstring cmd = L"\"" + exe + L"\" --watchdog " + std::to_wstring(selfPid) +
                       L" --orig-tb " + std::to_wstring(origState);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | DETACHED_PROCESS,
                       nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        diag::Log("watchdog", "started anti-brick watchdog for pid " + std::to_string(selfPid));
    }
}

void NotifyGracefulExit() {
    if (g_gracefulExitEvent) {
        SetEvent(g_gracefulExitEvent);
        CloseHandle(g_gracefulExitEvent);
        g_gracefulExitEvent = nullptr;
    }
}

void EmergencyRecoverDesktop(UINT origTaskbarState) {
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        wchar_t cls[64]{};
        if (GetClassNameW(hwnd, cls, 64) &&
            (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0)) {
            RestoreTaskbarWindow(hwnd);
        }
        return TRUE;
    }, 0);

    const HWND primaryTray = FindExplorerPrimaryTray();
    bool autoHide = (origTaskbarState & ABS_AUTOHIDE) != 0;
    if (primaryTray) {
        APPBARDATA abd{};
        abd.cbSize = sizeof(abd);
        abd.hWnd = primaryTray;
        const UINT current = static_cast<UINT>(SHAppBarMessage(ABM_GETSTATE, &abd));
        if (!autoHide && (current & ABS_AUTOHIDE)) {
            abd.lParam = static_cast<LPARAM>(current & ~static_cast<UINT>(ABS_AUTOHIDE));
            SHAppBarMessage(ABM_SETSTATE, &abd);
        }
        RestoreTaskbarWindow(primaryTray);
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const HMONITOR primaryMon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (primaryMon && GetMonitorInfoW(primaryMon, &mi)) {
        RECT trayRc{};
        const bool trayValid = primaryTray && GetWindowRect(primaryTray, &trayRc) != FALSE;
        RECT work = ComputeRestoredPrimaryWorkArea(mi.rcMonitor, trayRc, trayValid, autoHide);
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &work, SPIF_SENDCHANGE);
    }
}

int RunWatchdogMain(const WatchdogCommandArgs& args) {
    if (!args.isWatchdogMode || args.parentPid == 0) return 0;

    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, args.parentPid);
    if (!parent) {
        // Parent already gone before we attached; check graceful event before recovering.
        HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE, GracefulExitEventName(args.parentPid).c_str());
        const bool graceful = ev && WaitForSingleObject(ev, 0) == WAIT_OBJECT_0;
        if (ev) CloseHandle(ev);
        if (!graceful) EmergencyRecoverDesktop(args.origTaskbarState);
        return 0;
    }

    HANDLE gracefulEvent = OpenEventW(SYNCHRONIZE, FALSE, GracefulExitEventName(args.parentPid).c_str());
    if (gracefulEvent) {
        HANDLE handles[2] = {parent, gracefulEvent};
        const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (wait == WAIT_OBJECT_0) {
            // Parent terminated; double-check graceful event in case of close race.
            if (WaitForSingleObject(gracefulEvent, 50) != WAIT_OBJECT_0) {
                EmergencyRecoverDesktop(args.origTaskbarState);
            }
        }
        CloseHandle(gracefulEvent);
    } else {
        WaitForSingleObject(parent, INFINITE);
        EmergencyRecoverDesktop(args.origTaskbarState);
    }
    CloseHandle(parent);
    return 0;
}

}  // namespace lume::platform::windows::watchdog
