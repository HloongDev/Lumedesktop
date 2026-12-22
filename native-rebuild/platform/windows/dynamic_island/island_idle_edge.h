#pragma once
#include <windows.h>
#include <optional>

namespace lume::platform::windows::island_edge {
// Only the zero-edge setting needs pointer samples. Do not claim raw input
// (the desktop icons worker owns it), install a hook, or cover the top row.
inline std::optional<POINT> Pointer() {
    POINT point{};
    if (!GetCursorPos(&point) || ((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
        GetAsyncKeyState(VK_MBUTTON)) & 0x8000)) return {};
    return point;
}
// The private desktop tests cannot move the user's pointer.
inline thread_local auto readPointer = &Pointer;

struct Dwell {
    std::optional<ULONGLONG> entered;
    bool held = false;
    bool Update(const RECT& edge, std::optional<POINT> pointer, ULONGLONG now) {
        if (!pointer || !PtInRect(&edge, *pointer)) {
            entered.reset();
            held = false;
        } else {
            if (!entered) entered = now;
            held = now - *entered >= 200;
        }
        return held;
    }
};
}
