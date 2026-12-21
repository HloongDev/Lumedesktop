#pragma once
#include "core/dock/dock_model.h"
#include "platform/windows/control_center/control_center_window.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/material/surface_material_prefs.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <vector>

namespace lume::platform::windows {
// Native 4-material (Liquid / Frosted / Acrylic / None) system tray icon
// overflow popup, styled to match Launchpad / ControlCenterWindow and backed
// by real Windows tray items with live material switching.
class TrayOverflowWindow final {
public:
    struct Options {
        dock::Edge edge = dock::Edge::Bottom;
        RECT toggleAnchorRect{};
        ControlCenterWindow::Material dockMaterial = ControlCenterWindow::Material::Liquid;
        SurfaceMaterialChoice materialChoice = SurfaceMaterialChoice::FollowDock;
        std::function<void(SurfaceMaterialChoice)> onMaterialChanged;
        std::function<void()> onOpenNativeFallback;
        std::function<std::vector<control_center::TrayOverflowItem>()> onRefreshItems;
    };

    TrayOverflowWindow();
    ~TrayOverflowWindow();
    TrayOverflowWindow(const TrayOverflowWindow&) = delete;
    TrayOverflowWindow& operator=(const TrayOverflowWindow&) = delete;

    bool Show(HINSTANCE instance, HWND owner, POINT anchor,
              ControlCenterWindow::Material material,
              std::vector<control_center::TrayOverflowItem> items,
              bool english = false);
    bool Show(HINSTANCE instance, HWND owner, POINT anchor,
              ControlCenterWindow::Material material,
              std::vector<control_center::TrayOverflowItem> items,
              bool english, Options options);
    void UpdateDockMaterial(ControlCenterWindow::Material dockMaterial);
    void Dismiss();
    void Close();
    bool IsOpen() const noexcept;
    bool ShouldSuppressToggle() const noexcept;
    HWND Handle() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows
