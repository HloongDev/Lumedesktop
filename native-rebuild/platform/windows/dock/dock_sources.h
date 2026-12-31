#pragma once
#include "core/dock/dock_model.h"
#include <windows.h>
#include <string>
#include <vector>

namespace lume::platform::windows::dock_sources {
// Case-insensitive path identity and NFKC lowercase search keys.
std::string PathKey(std::string_view);
std::string SearchKey(std::string_view);
bool IsWindowsSettings(const std::string& path);
// Files and folders on the user and public desktops, excluding hidden and
// system entries such as desktop.ini. Paths are normalized UTF-8.
std::vector<std::string> DesktopPaths();
// The program a shortcut starts. Shared hosts with arguments retain the
// original link, so activation does not lose the document, folder or script.
std::string ShortcutTarget(const std::string& path, std::string* appId = nullptr);
// Programs with a taskbar-style window, including the main frame of an
// invisible toolkit owner. Excludes this process and Explorer's shell.
std::vector<dock::RunningApp> RunningApps();
// A window can become foreground while the pointer is down, before the
// real surface replaces its Genie animation. Only a stable press can toggle.
HWND MinimizeCandidate(HWND foreground);
// A queued mouse press can predate the end of the preceding restore.
HWND MinimizeCandidate(HWND foreground, DWORD pressedAt);
struct Activation {
    HWND pressed = MinimizeCandidate(GetForegroundWindow());
    HWND foreground = GetForegroundWindow();
};
// A path pin can group an executable. A running icon owns only its identity,
// even if the identity is empty and another profile shares its executable.
enum class MatchScope { Pin, Running };
// Toggle the visible group, leaving previously minimized windows alone.
// False permits launch. A matched but slow application consumes the request,
// while a folder pin can reopen its directory if activation fails.
bool ActivateProgram(const std::string& executable, bool animateActivation = false, Activation click = {},
                     const std::string& appId = {}, MatchScope scope = MatchScope::Pin);
bool CloseProgram(const std::string& executable, const std::string& appId = {}, MatchScope scope = MatchScope::Running);
// Taskbar-style windows in first-seen order, each marked minimized or not.
std::vector<dock::ProgramWindow> ProgramWindows();
std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable, const std::string& appId = {},
                                                  MatchScope scope = MatchScope::Pin);
// Restores and focuses a window; a window already in front is minimized.
bool ActivateWindow(std::uint64_t handle, bool animateActivation = false, Activation click = {});
// Selecting a preview always restores/focuses; it never toggles minimization.
bool FocusWindow(std::uint64_t handle);
// True when `path` is the Recycle Bin, or a shortcut to it.
bool IsRecycleBin(const std::string& path);
// Accepts existing, real local targets. Managed Shell shortcuts and drive roots
// are never passed to the Recycle Bin.
bool CanRecycle(const std::string& path);
// Returns each source path that the Shell moved to the Recycle Bin.
std::vector<std::string> Recycle(HWND owner, const std::vector<std::string>& paths);
// Registers the desktop folders for shell change notifications to `window`.
ULONG WatchDesktop(HWND window, UINT message);
void StopWatching(ULONG registration);
}  // namespace lume::platform::windows::dock_sources
