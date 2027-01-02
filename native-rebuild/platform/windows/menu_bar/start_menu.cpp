#include "platform/windows/menu_bar/start_menu.h"
#include <reason.h>
#include <shellapi.h>
#include <string>

namespace lume::platform::windows::start_menu {
namespace {
bool OpenSystemTool(HWND owner, Command command) {
    const bool explorer = command == FileExplorer;
    wchar_t directory[MAX_PATH]{};
    const auto length = explorer ? GetSystemWindowsDirectoryW(directory, MAX_PATH)
                                 : GetSystemDirectoryW(directory, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    const auto path = std::wstring(directory) + (explorer ? L"\\explorer.exe" : L"\\Taskmgr.exe");
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask = SEE_MASK_FLAG_NO_UI;
    launch.hwnd = owner;
    launch.lpFile = path.c_str();
    launch.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&launch) || GetLastError() == ERROR_CANCELLED;
}

bool RequestPower(Command command) {
    if (command != Restart && command != ShutDown) return false;
    TOKEN_PRIVILEGES requested{}, previous{};
    requested.PrivilegeCount = 1;
    requested.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &requested.Privileges[0].Luid)) return false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    DWORD size = 0;
    const bool enabled = AdjustTokenPrivileges(token, FALSE, &requested, sizeof(previous), &previous, &size)
        && GetLastError() == ERROR_SUCCESS;
    bool accepted = false;
    if (enabled) {
        // Let Windows handle apps with unsaved work. Never force them closed.
        constexpr DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
        accepted = ExitWindowsEx(command == Restart ? EWX_REBOOT : EWX_POWEROFF, reason) != FALSE;
        if (previous.PrivilegeCount) AdjustTokenPrivileges(token, FALSE, &previous, 0, nullptr, nullptr);
    }
    CloseHandle(token);
    return accepted;
}

class NativeActions final : public SystemActions {
public:
    int Prompt(HWND owner, const wchar_t* text, UINT flags) override {
        return MessageBoxW(owner, text, L"Lume", flags | MB_SETFOREGROUND);
    }
    bool Execute(HWND owner, Command command) override {
        if (command == FileExplorer || command == TaskManager) return OpenSystemTool(owner, command);
        return RequestPower(command);
    }
};
}

SystemActions& WindowsActions() {
    static NativeActions actions;
    return actions;
}
}
