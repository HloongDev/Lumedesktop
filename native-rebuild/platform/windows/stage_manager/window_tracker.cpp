#include "platform/windows/stage_manager/window_tracker.h"
#include "platform/windows/dock/dock_sources.h"

#include <atomic>

namespace lume::platform::windows::stage_manager {
namespace {
std::atomic<WindowTracker*> ActiveTracker{nullptr};

bool IsProcessElevated(HANDLE process) noexcept {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token) || !token) return false;
    TOKEN_ELEVATION elevation{};
    DWORD retLen = 0;
    const bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &retLen) != FALSE;
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

bool IsWindowElevatedHigher(HWND hwnd) noexcept {
    static const bool selfElevated = IsProcessElevated(GetCurrentProcess());
    if (selfElevated) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return true;
    const bool elevated = IsProcessElevated(process);
    CloseHandle(process);
    return elevated;
}
}

bool WindowTracker::Start(HWND notifyWindow) {
    if (running_ && notifyWindow_ == notifyWindow) return true;
    Stop();
    if (!notifyWindow) return false;

    notifyWindow_ = notifyWindow;
    ActiveTracker.store(this, std::memory_order_release);

    constexpr DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    hooks_[0] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                nullptr, WinEventProc, 0, 0, flags);
    hooks_[1] = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND,
                                nullptr, WinEventProc, 0, 0, flags);
    hooks_[2] = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE,
                                nullptr, WinEventProc, 0, 0, flags);
    hooks_[3] = SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE,
                                nullptr, WinEventProc, 0, 0, flags);

    running_ = hooks_[0] != nullptr;
    if (!running_) {
        Stop();
        return false;
    }
    return true;
}

void WindowTracker::Stop() {
    WindowTracker* expected = this;
    ActiveTracker.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    for (auto& hook : hooks_) {
        if (hook) {
            UnhookWinEvent(hook);
            hook = nullptr;
        }
    }
    notifyWindow_ = nullptr;
    running_ = false;
}

void CALLBACK WindowTracker::WinEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                          LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    if (event != EVENT_SYSTEM_FOREGROUND &&
        event != EVENT_SYSTEM_MINIMIZESTART &&
        event != EVENT_SYSTEM_MINIMIZEEND &&
        event != EVENT_OBJECT_CREATE &&
        event != EVENT_OBJECT_DESTROY &&
        event != EVENT_OBJECT_SHOW &&
        event != EVENT_OBJECT_HIDE &&
        event != EVENT_OBJECT_NAMECHANGE) {
        return;
    }
    if (auto* tracker = ActiveTracker.load(std::memory_order_acquire)) {
        tracker->NotifyWindowChanged();
    }
}

void WindowTracker::NotifyWindowChanged() {
    if (notifyWindow_ && IsWindow(notifyWindow_)) {
        PostMessageW(notifyWindow_, ChangeMessage, 0, 0);
    }
}

std::vector<lume::stage_manager::WindowEntry> WindowTracker::EnumerateWindows() {
    const auto raw = dock_sources::ProgramWindows();
    std::vector<lume::stage_manager::WindowEntry> result;
    result.reserve(raw.size());
    for (const auto& item : raw) {
        if (!item.handle) continue;
        lume::stage_manager::WindowEntry entry;
        entry.handle = item.handle;
        entry.executable = item.executable;
        entry.title = item.title;
        entry.minimized = item.minimized;
        result.push_back(std::move(entry));
    }
    return result;
}

std::uint64_t WindowTracker::CurrentForegroundHandle() {
    const HWND fg = GetForegroundWindow();
    if (!fg || !IsWindow(fg)) return 0;
    const HWND root = GetAncestor(fg, GA_ROOT);
    const HWND candidate = root ? root : fg;
    DWORD pid = 0;
    GetWindowThreadProcessId(candidate, &pid);
    if (!pid || pid == GetCurrentProcessId()) return 0;
    return reinterpret_cast<std::uint64_t>(candidate);
}

void WindowTracker::PromoteForeground(std::uint64_t handle) {
    const HWND window = reinterpret_cast<HWND>(handle);
    if (!window || !IsWindow(window)) return;
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;

    DWORD targetPid = 0;
    GetWindowThreadProcessId(target, &targetPid);
    if (targetPid) AllowSetForegroundWindow(targetPid);

    SwitchToThisWindow(target, TRUE);
    SetForegroundWindow(target);
    if (GetForegroundWindow() != target && GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != window) {
        const DWORD selfThread = GetCurrentThreadId();
        const DWORD fgThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        const bool attached = fgThread && fgThread != selfThread && AttachThreadInput(selfThread, fgThread, TRUE) != FALSE;
        BringWindowToTop(target);
        SetForegroundWindow(target);
        if (attached) AttachThreadInput(selfThread, fgThread, FALSE);
    }
}

WindowActivationResult WindowTracker::ActivateWindowRobust(std::uint64_t handle) {
    WindowActivationResult result{};
    const HWND window = reinterpret_cast<HWND>(handle);
    if (!window || !IsWindow(window)) return result;

    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;

    auto restoreIfIconic = [](HWND hwnd) {
        if (!IsIconic(hwnd)) return;
        SendMessageTimeoutW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG, 150, nullptr);
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        if (IsIconic(hwnd)) ShowWindowAsync(hwnd, SW_RESTORE);
    };
    restoreIfIconic(window);
    if (target != window) restoreIfIconic(target);

    PromoteForeground(handle);

    const bool stillIconic = IsIconic(window) != FALSE || IsIconic(target) != FALSE;
    result.visibleAfter = !stillIconic && IsWindowVisible(target) != FALSE;
    result.focused = (GetForegroundWindow() == target || GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) == window);
    result.blockedByElevation = (!result.visibleAfter || !result.focused) && IsWindowElevatedHigher(window);
    return result;
}

bool WindowTracker::CloseWindowGraceful(std::uint64_t handle, bool* blockedByElevation) {
    if (blockedByElevation) *blockedByElevation = false;
    const HWND window = reinterpret_cast<HWND>(handle);
    if (!window || !IsWindow(window)) return false;
    if (PostMessageW(window, WM_CLOSE, 0, 0) != FALSE) {
        return true;
    }
    if (blockedByElevation && (GetLastError() == ERROR_ACCESS_DENIED || IsWindowElevatedHigher(window))) {
        *blockedByElevation = true;
    }
    return false;
}

}  // namespace lume::platform::windows::stage_manager
