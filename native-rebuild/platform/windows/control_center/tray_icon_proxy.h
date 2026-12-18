#pragma once
#include "platform/windows/control_center/system_controls.h"
#include <windows.h>
#include <vector>

namespace lume::platform::windows::control_center {
// Starts the hidden Shell_TrayWnd WM_COPYDATA proxy (idempotent) so tray apps
// report their real HICON, tooltip, callback message, and version directly to
// Lume while every message is forwarded verbatim to Explorer's Shell_TrayWnd.
void EnsureTrayProxyStarted();

// Returns the current live, visible tray icons captured by the proxy.
// Prunes destroyed windows automatically; zero Explorer UI interaction.
std::vector<TrayOverflowItem> SnapshotTrayProxyItems();

// Dispatches a native left-click or right-click directly to the tray app's
// owner HWND without ever opening Explorer's native overflow popup.
bool DispatchTrayItemClick(const TrayOverflowItem& item, bool rightClick, POINT screenPos);
}  // namespace lume::platform::windows::control_center
