#pragma once
#include "platform/windows/display_monitors.h"
#include <windows.h>
#include <functional>
#include <memory>

namespace lume::platform::windows {
// The thin bar along the top edge of the Dock's display, shown while the Dock
// replaces the Windows taskbar. It follows the Dock's material and keeps the
// clock, quick status and the Control Center entry at hand.
class TopBarWindow final {
public:
    struct Ports {
        // Opens or closes the Lume control center anchored to the button rect.
        std::function<void(const RECT& anchor)> toggleControlCenter;
    };
    TopBarWindow(HINSTANCE instance, Ports ports);
    ~TopBarWindow();
    TopBarWindow(const TopBarWindow&) = delete;
    TopBarWindow& operator=(const TopBarWindow&) = delete;
    // Same monitor and material simply keep the current bar. frosted, acrylic
    // and transparent mirror the Dock's material options.
    bool Show(const DisplayMonitor& monitor, bool frosted, bool acrylic, bool transparent);
    void Stop();
    bool Visible() const;
    HWND Handle() const;
    RECT ScreenBounds() const;
    // Testing: the on-screen rectangle of the Control Center button.
    RECT ControlCenterBounds() const;
    static void SetEnglish(bool english);
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    HINSTANCE instance_;
    Ports ports_;
};
}  // namespace lume::platform::windows