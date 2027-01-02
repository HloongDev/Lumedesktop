#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows::control_center {
struct TrayChevronCandidate {
    int left, right;
    std::wstring automationId;
    bool hasImage, enabled, namedChevron;
};

inline bool IsTrayChevronName(std::wstring_view name) {
    for (const auto* caption : {
        L"显示隐藏的图标", L"显示隐藏图标", L"隐藏隐藏的图标", L"隐藏隐藏图标",
        L"显示隐藏的图标菜单", L"隐藏图标菜单", L"隐藏的图标菜单", L"收起隐藏的图标", L"隐藏图标",
        L"顯示隱藏的圖示", L"顯示隱藏圖示", L"隱藏隱藏的圖示", L"隱藏隱藏圖示",
        L"顯示隱藏的圖示功能表", L"隱藏圖示功能表", L"隱藏的圖示功能表", L"收合隱藏的圖示", L"隱藏圖示",
        L"Show hidden icons", L"Hide hidden icons", L"Show hidden icons menu",
        L"Hide hidden icons menu", L"Hidden icon menu", L"Hidden icons menu", L"Hide icons"}) {
        if (name == caption) return true;
    }
    return false;
}

inline DWORD TrayWindowProcess(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid;
}

inline HWND Win10Chevron(HWND tray) {
    const DWORD owner = TrayWindowProcess(tray);
    if (!owner) return nullptr;
    HWND named = nullptr, only = nullptr;
    unsigned searched = 0, matches = 0;
    for (HWND notify = nullptr; (notify = FindWindowExW(tray, notify, L"TrayNotifyWnd", nullptr));) {
        if (++searched > 24) return nullptr;
        if (TrayWindowProcess(notify) != owner) continue;
        for (HWND button = nullptr; (button = FindWindowExW(notify, button, L"Button", nullptr));) {
            if (++searched > 24) return nullptr;
            // IsWindowVisible also checks ancestors, including a fully hidden taskbar.
            const auto style = GetWindowLongPtrW(button, GWL_STYLE);
            if (TrayWindowProcess(button) != owner || !(style & WS_VISIBLE)) continue;
            const auto kind = style & BS_TYPEMASK;
            if (kind != BS_PUSHBUTTON && kind != BS_DEFPUSHBUTTON && kind != BS_OWNERDRAW) continue;
            wchar_t caption[96]{};
            if (GetWindowTextW(button, caption, 96) && IsTrayChevronName(caption)) {
                if (named) return nullptr;
                named = button;
            }
            only = button;
            ++matches;
        }
    }
    const HWND target = named ? named : matches == 1 ? only : nullptr;
    // Explorer 22621 can keep a visible-style, unnamed, zero-width Button
    // under TrayNotifyWnd alongside the real XAML chevron. BM_CLICK would
    // consume our only attempt. Keep the classic path for genuine toolbars.
    if (target && !named) {
        RECT bounds{};
        if (GetWindowRect(target, &bounds) && IsRectEmpty(&bounds)) {
            const auto bridge = FindWindowExW(tray, nullptr,
                L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
            if (TrayWindowProcess(bridge) == owner) return nullptr;
        }
    }
    return target && IsWindowEnabled(target) && TrayWindowProcess(target) == owner &&
        IsChild(tray, target) && TrayWindowProcess(tray) == owner ? target : nullptr;
}

inline bool IsSpecificTrayChevronId(std::wstring_view id) {
    return id == L"SystemTrayChevron" || id == L"OverflowChevron" ||
           id == L"HiddenIconsButton" || id == L"ChevronButton";
}
inline bool IsGenericTrayButtonId(std::wstring_view id) {
    return id == L"SystemTrayIcon" || id.empty();
}

// SystemTrayIcon is shared with the input indicator and the IME switcher.
// In an unknown language use the app icon row as a boundary, never simply
// invoke its leftmost button. A disabled or conflicting match is not a hint
// to click a different control.
inline int ChooseTrayChevron(const std::vector<TrayChevronCandidate>& buttons, bool rtl = false) {
    int explicitId = -1, caption = -1, app = -1;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        const auto& b = buttons[i];
        if (b.left >= b.right) continue;
        if (b.automationId == L"NotifyItemIcon" || (b.automationId.empty() && b.hasImage)) {
            if (app < 0 || (rtl ? b.right > buttons[app].right : b.left < buttons[app].left))
                app = static_cast<int>(i);
            continue;
        }
        const bool specific = IsSpecificTrayChevronId(b.automationId);
        if (!specific && !IsGenericTrayButtonId(b.automationId)) continue;
        if (specific) {
            if (explicitId >= 0 || !b.enabled || b.hasImage) return -1;
            explicitId = static_cast<int>(i);
        }
        if (b.namedChevron && !b.hasImage) {
            if (caption >= 0 || !b.enabled) return -1;
            caption = static_cast<int>(i);
        }
    }
    if (explicitId >= 0) return caption < 0 || explicitId == caption ? explicitId : -1;
    if (caption >= 0 || app < 0) return caption;
    int only = -1;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        const auto& b = buttons[i];
        if (!IsGenericTrayButtonId(b.automationId) || b.hasImage || b.left >= b.right) continue;
        if (rtl ? b.left < buttons[app].right : b.right > buttons[app].left) continue;
        if (only >= 0 || !b.enabled) return -1;
        only = static_cast<int>(i);
    }
    return only;
}
} // namespace lume::platform::windows::control_center
