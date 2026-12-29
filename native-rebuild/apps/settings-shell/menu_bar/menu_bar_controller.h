#pragma once
#include "core/menu_bar/menu_bar.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lume::remake {
class MenuBarController final {
public:
    // The port permits isolated transaction tests without creating system windows.
    class Runtime {
    public:
        virtual ~Runtime() = default;
        virtual bool Initialize(HINSTANCE, HWND, const menu_bar::Preferences&, std::function<void()>,
            bool systemEffects, std::string_view language) = 0;
        virtual bool Apply(const menu_bar::Preferences&) = 0;
        virtual void SetLanguage(std::string_view) = 0;
        virtual void SetWallpaperHandler(std::function<void(HWND, RECT)>) {}
        virtual void SetWidgetHandler(std::function<void(HWND, RECT)>) {}
        virtual void SetLaunchpadHandler(std::function<bool()>, std::function<bool(HMONITOR)>) {}
        virtual void RefreshVisibility() {}
        virtual void Shutdown() = 0;
        virtual bool Running() const = 0;
        virtual std::string Error() const = 0;
        virtual std::vector<HWND> Handles() const { return {}; }
    };
    explicit MenuBarController(settings::IFileStore* files = nullptr, std::unique_ptr<Runtime> runtime = {});
    ~MenuBarController();
    MenuBarController(const MenuBarController&) = delete;
    MenuBarController& operator=(const MenuBarController&) = delete;
    bool Initialize(HINSTANCE, HWND, const std::string& preferencesPath,
        std::function<void()> openSettings, bool systemEffects = true);
    void Shutdown();
    void SetLanguage(std::string_view);
    // A click supplies the owning bar and its button in screen pixels.
    // A null bar dismisses the popup when its anchor is no longer valid.
    void SetWallpaperHandler(std::function<void(HWND, RECT)> handler);
    void SetWidgetHandler(std::function<void(HWND, RECT)> handler);
    void SetLaunchpadHandler(std::function<bool()> available, std::function<bool(HMONITOR)> open);
    const menu_bar::Preferences& Preferences() const;
    bool Enabled() const;
    bool Running() const;
    std::string Error() const;
    std::vector<HWND> Handles() const;
    bool Apply(const menu_bar::Preferences&);
    bool SetEnabled(bool);
    bool SetAllDisplays(bool);
    bool SetWallpaperShortcut(bool);
    bool SetWidgetShortcut(bool);
    bool SetApplicationMenus(bool);
    bool SetReserveWorkArea(bool);
    bool SetHideFullscreen(bool);
    bool SetAutoHide(bool);
    bool SetMaterial(menu_bar::Material);
    bool Reset();
    bool Retry();
    void CheckStartup();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
