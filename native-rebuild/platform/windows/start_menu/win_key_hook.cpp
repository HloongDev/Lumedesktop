#include "platform/windows/start_menu/win_key_hook.h"

#include <thread>
#include <utility>

namespace lume::platform::windows::start_menu {
namespace {
constexpr WORD kMaskVirtualKey = 0xE8;  // Unassigned VK used to suppress Explorer Start cleanly.

bool IsWinKey(UINT vk) noexcept {
    return vk == VK_LWIN || vk == VK_RWIN;
}

void SendMenuMaskAndReleaseWin(UINT winVk) {
    INPUT inputs[3]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = kMaskVirtualKey;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = kMaskVirtualKey;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = static_cast<WORD>(winVk);
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(3, inputs, sizeof(INPUT));
}
}  // namespace

WinKeyTapDecision WinKeyTapStateMachine::OnKeyEvent(UINT vkCode, bool isKeyUp, bool isInjected) noexcept {
    WinKeyTapDecision decision{};
    if (isInjected || vkCode == kMaskVirtualKey) return decision;

    if (IsWinKey(vkCode)) {
        if (!isKeyUp) {
            if (!winDown_) {
                winDown_ = true;
                activeWinVk_ = vkCode;
                otherInputSeen_ = false;
            }
        } else {
            if (winDown_ && vkCode == activeWinVk_) {
                if (!otherInputSeen_) {
                    decision.triggerStartMenu = true;
                    decision.maskExplorerStart = true;
                }
                Reset();
            }
        }
        return decision;
    }

    if (winDown_) {
        otherInputSeen_ = true;
    }
    return decision;
}

void WinKeyTapStateMachine::OnMouseButtonDown() noexcept {
    if (winDown_) otherInputSeen_ = true;
}

void WinKeyTapStateMachine::Reset() noexcept {
    winDown_ = false;
    activeWinVk_ = 0;
    otherInputSeen_ = false;
}

struct WinKeyHook::State {
    std::atomic<DWORD> threadId{0};
    std::atomic<bool> stopped{false};
    std::atomic<bool> running{false};
    WinKeyTapStateMachine machine;
    std::function<void()> onWinTap;
    inline static thread_local State* hookState = nullptr;

    static LRESULT CALLBACK LowLevelKeyboardProc(int code, WPARAM wp, LPARAM lp) {
        if (code >= 0 && lp && hookState && !hookState->stopped.load()) {
            const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
            const bool isKeyUp = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
            const bool isKeyDown = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
            if (isKeyDown || isKeyUp) {
                const bool isInjected = (kb->flags & LLKHF_INJECTED) != 0;
                const auto decision = hookState->machine.OnKeyEvent(kb->vkCode, isKeyUp, isInjected);
                if (decision.maskExplorerStart) {
                    // Inject 0xE8 down+up followed by Win up and swallow the raw Win up
                    // so Windows always sees a masked key before Win is released.
                    SendMenuMaskAndReleaseWin(kb->vkCode);
                    if (decision.triggerStartMenu && hookState->onWinTap) {
                        hookState->onWinTap();
                    }
                    return 1;
                }
                if (decision.triggerStartMenu && hookState->onWinTap) {
                    hookState->onWinTap();
                }
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
};

WinKeyHook::WinKeyHook() = default;
WinKeyHook::~WinKeyHook() { Stop(); }

bool WinKeyHook::Start(std::function<void()> onWinTap) {
    Stop();
    if (!onWinTap) return false;
    auto st = std::make_shared<State>();
    st->onWinTap = std::move(onWinTap);
    state_ = st;
    try {
        std::thread([st] {
            MSG msg{};
            PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            st->threadId = GetCurrentThreadId();
            if (st->stopped.load()) return;
            State::hookState = st.get();
            const HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, State::LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
            if (hook) {
                st->running = true;
                while (!st->stopped.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                UnhookWindowsHookEx(hook);
            }
            st->running = false;
            State::hookState = nullptr;
        }).detach();
        return true;
    } catch (...) {
        state_.reset();
        return false;
    }
}

void WinKeyHook::Stop() {
    if (auto st = std::exchange(state_, {})) {
        st->stopped = true;
        if (const DWORD tid = st->threadId.load()) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
    }
}

bool WinKeyHook::IsRunning() const noexcept {
    return state_ && state_->running.load();
}

}  // namespace lume::platform::windows::start_menu
