#pragma once
#include <windows.h>

namespace lume::platform::windows::start_menu {
// Keep the original Preferences and Task Manager IDs. Removed shortcuts must
// never turn into power commands, including in the native fallback menu.
enum Command : UINT {
    Preferences = 1, TaskManager = 3, Restart = 6, ShutDown, Quit, Launchpad,
    FileExplorer = 14, CloseMenuBar = 15 // 10–13 belong to the application menu.
};

struct SystemActions {
    virtual ~SystemActions() = default;
    virtual int Prompt(HWND owner, const wchar_t* text, UINT flags) = 0;
    virtual bool Execute(HWND owner, Command command) = 0;
};
SystemActions& WindowsActions();
}
