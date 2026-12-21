#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <memory>

namespace lume::platform::windows::start_menu {

struct WinKeyTapDecision {
    bool triggerStartMenu = false;
    bool maskExplorerStart = false;
};

// Pure state machine modeled after Open-Shell / PowerToys MenuMaskKey:
// triggers ONLY on a clean single Win-key down+up tap with no intervening keys,
// leaving all Win+* shortcuts (Win+D, Win+E, Win+L, Win+Shift+S, etc.) untouched.
class WinKeyTapStateMachine {
public:
    WinKeyTapDecision OnKeyEvent(UINT vkCode, bool isKeyUp, bool isInjected) noexcept;
    void OnMouseButtonDown() noexcept;
    void Reset() noexcept;

private:
    bool winDown_ = false;
    UINT activeWinVk_ = 0;
    bool otherInputSeen_ = false;
};

class WinKeyHook final {
public:
    WinKeyHook();
    ~WinKeyHook();
    WinKeyHook(const WinKeyHook&) = delete;
    WinKeyHook& operator=(const WinKeyHook&) = delete;

    bool Start(std::function<void()> onWinTap);
    void Stop();
    bool IsRunning() const noexcept;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace lume::platform::windows::start_menu
