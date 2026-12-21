#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <array>
#include <memory>
#include <string_view>

namespace lume::platform::windows {
// UI-thread, per-window cache. Keys select bundled assets, never file paths.
// Missing or invalid files are remembered until Clear, so notification
// rendering and repeated arrivals never retry disk I/O for the same key.
class NotificationIconCache final {
public:
    static constexpr std::size_t Capacity = 12;
    std::shared_ptr<const WidgetBitmap> Load(std::string_view key);
    void Clear();
private:
    std::array<std::shared_ptr<const WidgetBitmap>, Capacity> bitmaps_{};
    std::array<bool, Capacity> attempted_{};
};

// Extracts and caches a premultiplied 32bpp PBGRA icon bitmap for any desktop
// executable or top-level window so Dynamic Island app notifications can show
// authentic application icons without static bundled PNGs.
std::shared_ptr<const WidgetBitmap> ExtractAppNotificationIcon(std::wstring_view executablePath, HWND window = nullptr);
void ClearAppNotificationIconCache();
} // namespace lume::platform::windows
