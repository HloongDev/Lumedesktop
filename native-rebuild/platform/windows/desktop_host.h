#pragma once
// Class-name based lookup for Explorer's desktop windows.
//
// FindWindowW / FindWindowExW compare window classes by their registered atom.
// Explorer may register the Progman / WorkerW / SHELLDLL_DefView classes in the
// per-process local atom range (seen on Windows 11 26H2, build 26300), while
// FindWindow resolves the name through the global atom table. The two can
// never match, so those helpers return 0 for windows that exist and are
// plainly visible. Enumerating and comparing GetClassNameW() results is not
// subject to that mismatch and works on every Windows release.
#include <windows.h>
#include <cwchar>

namespace lume::platform::windows {

inline bool SameClass(HWND window, const wchar_t* wanted) {
    wchar_t name[64]{};
    return window && GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, wanted) == 0;
}

inline bool IsDesktopHostClass(HWND window) {
    return SameClass(window, L"Progman") || SameClass(window, L"WorkerW");
}

inline bool IsShellProcessWindow(HWND window) {
    DWORD pid = 0, shell = 0;
    GetWindowThreadProcessId(window, &pid);
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    return pid != 0 && pid == shell;
}

// Top-level desktop host (Progman or WorkerW) owned by the shell. Prefers
// GetShellWindow(), which still resolves on 26H2, then enumerates by class.
inline HWND FindDesktopHostWindow() {
    const HWND shell = GetShellWindow();
    if (shell && IsDesktopHostClass(shell)) return shell;
    HWND found = nullptr;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        if (IsDesktopHostClass(window) && IsShellProcessWindow(window)) {
            *reinterpret_cast<HWND*>(data) = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

struct ClassSearch {
    const wchar_t* name;
    HWND result;
};

inline BOOL MatchClassWindow(HWND window, LPARAM data) {
    auto* search = reinterpret_cast<ClassSearch*>(data);
    if (!SameClass(window, search->name)) return TRUE;
    search->result = window;
    return FALSE;
}

// Child of `parent` whose class name equals `className`.
inline HWND FindChildByClass(HWND parent, const wchar_t* className) {
    if (!parent) return nullptr;
    ClassSearch search{className, nullptr};
    EnumChildWindows(parent, MatchClassWindow, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

// Top-level window whose class name equals `className`.
inline HWND FindTopLevelByClass(const wchar_t* className) {
    ClassSearch search{className, nullptr};
    EnumWindows(MatchClassWindow, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

struct ClassSearchAfter {
    const wchar_t* name;
    HWND after;
    bool seen;
    HWND result;
};

inline BOOL MatchClassWindowAfter(HWND window, LPARAM data) {
    auto* search = reinterpret_cast<ClassSearchAfter*>(data);
    if (!search->seen) {
        if (window == search->after) search->seen = true;
        return TRUE;
    }
    if (!SameClass(window, search->name)) return TRUE;
    search->result = window;
    return FALSE;
}

// Top-level window of `className` that follows `after` in Z-order, the
// class-name equivalent of FindWindowExW(nullptr, after, className, nullptr).
inline HWND FindTopLevelByClassAfter(HWND after, const wchar_t* className) {
    if (!after) return FindTopLevelByClass(className);
    ClassSearchAfter search{className, after, false, nullptr};
    EnumWindows(MatchClassWindowAfter, reinterpret_cast<LPARAM>(&search));
    return search.result;
}

// The desktop's icon view (SHELLDLL_DefView) below `host`.
inline HWND FindDesktopIconViewWindow(HWND host) {
    return FindChildByClass(host, L"SHELLDLL_DefView");
}

inline bool HasDesktopIconView(HWND host) {
    return FindDesktopIconViewWindow(host) != nullptr;
}

}  // namespace lume::platform::windows
