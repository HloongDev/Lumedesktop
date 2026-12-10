#pragma once
#include "platform/windows/control_center/control_center_window.h"
#include "platform/windows/control_center/system_controls.h"
#include <windows.h>
#include <memory>
#include <vector>

namespace lume::platform::windows {
// Native 3-material (None / Liquid / Frosted) system tray icon overflow popup,
// styled to match ControlCenterWindow and backed by real Windows tray items.
class TrayOverflowWindow final {
public:
    TrayOverflowWindow();
    ~TrayOverflowWindow();
    TrayOverflowWindow(const TrayOverflowWindow&) = delete;
    TrayOverflowWindow& operator=(const TrayOverflowWindow&) = delete;

    bool Show(HINSTANCE instance, HWND owner, POINT anchor,
              ControlCenterWindow::Material material,
              std::vector<control_center::TrayOverflowItem> items,
              bool english = false);
    void Close();
    bool IsOpen() const noexcept;
    HWND Handle() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows
