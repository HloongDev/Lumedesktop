#pragma once

#include "core/stage_manager/stage_manager_model.h"
#include <windows.h>
#include <array>
#include <cstdint>
#include <vector>

namespace lume::platform::windows::stage_manager {

struct WindowActivationResult {
    bool visibleAfter = false;
    bool focused = false;
    bool blockedByElevation = false;
};

// Observes top-level window lifecycle and foreground changes via WinEventHook
// and posts a coalesced refresh message to the Stage Manager strip window.
class WindowTracker final {
public:
    static constexpr UINT ChangeMessage = WM_APP + 0x7e0;

    WindowTracker() = default;
    ~WindowTracker() { Stop(); }
    WindowTracker(const WindowTracker&) = delete;
    WindowTracker& operator=(const WindowTracker&) = delete;

    bool Start(HWND notifyWindow);
    void Stop();
    bool Running() const noexcept { return running_; }

    static std::vector<lume::stage_manager::WindowEntry> EnumerateWindows();
    static std::uint64_t CurrentForegroundHandle();
    static WindowActivationResult ActivateWindowRobust(std::uint64_t handle);
    static void PromoteForeground(std::uint64_t handle);
    // Posts WM_CLOSE gracefully so apps with unsaved files can prompt.
    // Sets blockedByElevation=true when UIPI prevents closing an elevated window.
    static bool CloseWindowGraceful(std::uint64_t handle, bool* blockedByElevation = nullptr);

private:
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
                                      LONG idObject, LONG idChild, DWORD thread, DWORD time);
    void NotifyWindowChanged();

    HWND notifyWindow_ = nullptr;
    std::array<HWINEVENTHOOK, 4> hooks_{};
    bool running_ = false;
};

}  // namespace lume::platform::windows::stage_manager
