// Dock 开始菜单：Win 键默认路径，以及 Win 键没打开时用 Ctrl+Esc 兜底。
// 偏好全部走内存文件存储，不打开任何真实菜单。
#include "apps/shell/dock_session.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/dock_sources.h"
#include <windowsx.h>
#include <objbase.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

namespace {
using lume::shell::DockSession;
using lume::platform::windows::DockWindow;
void Check(bool ok, const char* why) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", why); std::exit(1); }
}
struct Files final : lume::settings::IFileStore {
    std::map<std::string, std::string> values;
    bool Read(const std::string& path, std::string& out) const override {
        const auto found = values.find(path);
        if (found == values.end()) return false;
        out = found->second; return true;
    }
    bool Exists(const std::string& path) const override { return values.count(path) != 0; }
    bool Write(const std::string& path, const std::string& value) override {
        values[path] = value; return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto found = values.find(from);
        if (found == values.end()) return false;
        values[to] = found->second; values.erase(found); return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
};
void Pump(DWORD ms) {
    const auto end = GetTickCount64() + ms;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        Sleep(2);
    } while (GetTickCount64() < end);
}
LPARAM At(DockSession& session, float x, float y) {
    RECT bar{}, icons{};
    HWND barWindow = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        wchar_t name[64]{}; GetClassNameW(hwnd, name, 64);
        if (_wcsicmp(name, L"LumeNativeDesktopDockBar") == 0) { *reinterpret_cast<HWND*>(data) = hwnd; return FALSE; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&barWindow));
    Check(barWindow && GetWindowRect(barWindow, &bar) && GetWindowRect(session.Handle(), &icons), "find Dock layers");
    const double scale = GetDpiForWindow(session.Handle()) / 96.0;
    return MAKELPARAM(bar.left - icons.left + static_cast<int>(std::lround(x * scale)),
                     bar.top - icons.top + static_cast<int>(std::lround(y * scale)));
}
void Click(DockSession& session, LPARAM point) {
    SendMessageW(session.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(session.Handle(), WM_LBUTTONUP, 0, point);
}
}

int main() {
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM");
    Files files;
    lume::dock::Preferences prefs;
    prefs.enabled = prefs.transparent = true;
    prefs.showStartMenu = true;
    prefs.showRunning = false;
    Check(lume::dock::Encode(prefs, files.values["dock.json"]), "encode in-memory preferences");
    lume::shell::DockSessionOptions options{"dock.json", true};
    std::vector<int> startEvents;
    bool startVisible = false;
    bool winOpensStart = true;
    options.startMenuVisible = [&] { return startVisible; };
    options.sendStartInput = [&](UINT count, INPUT* input, int) {
        for (UINT i = 0; i < count; ++i) {
            const int key = input[i].ki.wVk;
            startEvents.push_back(input[i].ki.dwFlags & KEYEVENTF_KEYUP ? -key : key);
        }
        if (count == 2 && input[1].ki.wVk == VK_LWIN && (input[1].ki.dwFlags & KEYEVENTF_KEYUP) && winOpensStart)
            startVisible = true;
        return count;
    };
    DockSession session(GetModuleHandleW(nullptr), std::move(options), {}, {}, [] {}, [] { return false; }, &files);
    Check(session.Restore() && session.Running(), "restore real Dock session");
    Pump(300);
    const auto items = lume::dock::DockItems(prefs.pinned, prefs.pinned, {},
        lume::platform::windows::dock_sources::PathKey);
    const auto startSlot = DockWindow::Slot({{lume::dock::Kind::Launchpad}, {lume::dock::Kind::StartMenu}}, 1);
    const auto startPoint = At(session, startSlot.x + startSlot.width / 2, 42);
    // 默认：Win 键打开了开始菜单，不再补发 Ctrl+Esc。
    Click(session, startPoint);
    Pump(400);
    Check(startEvents == std::vector<int>{VK_LWIN, -VK_LWIN}, "Win key stays the default and no fallback is sent when Start opens");
    // Win 键被吞：等待窗口内开始菜单没出现，补发 Ctrl+Esc。
    startEvents.clear();
    startVisible = false;
    winOpensStart = false;
    Click(session, startPoint);
    Check(startEvents == std::vector<int>{VK_LWIN, -VK_LWIN}, "the fallback waits instead of blocking the click");
    Pump(400);
    Check(startEvents == std::vector<int>{VK_LWIN, -VK_LWIN, VK_CONTROL, VK_ESCAPE, -VK_ESCAPE, -VK_CONTROL},
          "Ctrl+Esc is sent only after the Win key failed to open Start");
    return 0;
}
