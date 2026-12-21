#pragma once

#include "core/dock/dock_model.h"
#include "platform/windows/control_center/control_center_window.h"
#include "platform/windows/material/surface_material_prefs.h"
#include "platform/windows/start_menu/start_menu_catalog.h"
#include <windows.h>
#include <functional>
#include <memory>

namespace lume::platform::windows::start_menu {

// Minimalist 4-material (Liquid / Frosted / Acrylic / None) glass Start Menu:
// instant search bar + pinned/all apps 5x3 grid + Settings / Explorer / Power footer,
// with right-click live material switching and native Start Menu fallback.
class StartMenuWindow final {
public:
    struct Options {
        dock::Edge edge = dock::Edge::Bottom;
        RECT toggleAnchorRect{};
        ControlCenterWindow::Material dockMaterial = ControlCenterWindow::Material::Liquid;
        SurfaceMaterialChoice materialChoice = SurfaceMaterialChoice::FollowDock;
        bool english = false;
        std::function<void(SurfaceMaterialChoice)> onMaterialChanged;
        std::function<void()> onOpenNativeStart;
    };

    StartMenuWindow();
    ~StartMenuWindow();
    StartMenuWindow(const StartMenuWindow&) = delete;
    StartMenuWindow& operator=(const StartMenuWindow&) = delete;

    // Prewarms the Start Menu app catalog asynchronously on a worker thread.
    void PrewarmCatalog(bool english = false);

    bool Toggle(HINSTANCE instance, HWND owner, RECT anchor, Options options);
    void UpdateDockMaterial(ControlCenterWindow::Material dockMaterial);
    void Close();
    bool IsOpen() const noexcept;
    HWND Handle() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::start_menu
