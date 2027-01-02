#pragma once
#include "core/menu_bar/menu_bar.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {
namespace start_menu { struct SystemActions; }
namespace control_center { enum class NetworkLink; }
struct WidgetBitmap;
class MenuBarRuntime final {
public:
    struct Options {
        HINSTANCE instance = nullptr;
        HWND owner = nullptr;
        std::function<void()> openSettings;
        bool systemEffects = true;
        std::function<HWND()> foregroundWindow;
        // Isolated preview input. Production samples the assigned wallpaper once.
        std::function<std::vector<std::uint32_t>(RECT)> wallpaperColors;
        // Explicit opt-in for isolated real-material probes. Production already
        // enables the shared material through systemEffects.
        bool materialEffects = false;
        // The shell owns the wallpaper browser. Null HWND requests dismissal.
        std::function<void(HWND, RECT)> wallpaperHandler;
        std::function<void(HWND, RECT)> widgetHandler;
        std::function<void()> requestExit;
        // With systemEffects off the menu may only use this isolated backend.
        start_menu::SystemActions* isolatedActions = nullptr;
        std::function<bool()> launchpadAvailable;
        std::function<bool(HMONITOR)> openLaunchpad;
        std::function<control_center::NetworkLink()> networkLink;
        // Use the shell's anchored panel when present, otherwise Windows' overflow.
        std::function<void(HWND, RECT)> trayHandler;
        // Posted to the owner so disabling the bar cannot destroy the active menu's window.
        UINT closeMenuBarCommand = 0;
    };
    struct Diagnostics {
        std::size_t bars = 0, registeredAppBars = 0;
        std::size_t foregroundHooks = 0, objectHooks = 0;
        std::size_t statusTimer = 0, eventTimer = 0;
        std::uint64_t paintCount = 0;
        std::size_t nativeBackdropAccepted = 0, nativeBackdropReadback = 0, tintFallbacks = 0;
        std::size_t wallpaperSampler = 0, wallpaperSamples = 0;
        std::size_t materialLeases = 0, materialsReady = 0, materialFailures = 0;
    };
    struct BackdropStatus {
        HWND window = nullptr;
        DWORD accentState = 0, win32Error = 0;
        bool requestAccepted = false, readbackMatched = false, readableFallback = true;
        bool dark = true, wallpaperSampled = false;
        std::uint32_t tintColor = 0, foregroundColor = 0;
        float tintOpacity = 1.f;
        menu_bar::Material material = menu_bar::Material::Automatic;
        bool transparent = false, accessibilityFallback = false;
        bool widgetMaterial = false, materialReady = false, materialFailed = false;
        std::uint32_t materialFrames = 0;
        std::uint32_t materialSources = 0, materialSurfacePixels = 0;
        std::int32_t materialError = 0;
    };
    struct StatusItem { unsigned icon = 0; RECT bounds{}; };
    MenuBarRuntime();
    ~MenuBarRuntime();
    MenuBarRuntime(const MenuBarRuntime&) = delete;
    MenuBarRuntime& operator=(const MenuBarRuntime&) = delete;
    bool Initialize(Options, const menu_bar::Preferences&, std::string_view language = "zh-CN");
    bool Apply(const menu_bar::Preferences&);
    void SetLanguage(std::string_view);
    void SetWallpaperHandler(std::function<void(HWND, RECT)>);
    void SetWidgetHandler(std::function<void(HWND, RECT)>);
    void SetTrayHandler(std::function<void(HWND, RECT)>);
    void SetLaunchpadHandler(std::function<bool()> available, std::function<bool(HMONITOR)> open);
    void Shutdown();
    bool Running() const;
    std::string Error() const;
    std::vector<HWND> Handles() const;
    // Deterministic inspection seams for an isolated desktop. These do not
    // alter system state and never dispatch application commands.
    void Refresh();
    Diagnostics Inspect() const;
    std::vector<BackdropStatus> Backdrops() const;
    std::vector<StatusItem> StatusItems(HWND) const;
    RECT WallpaperAnchor(HWND) const;
    RECT WidgetAnchor(HWND) const;
    bool CaptureFrame(HWND, WidgetBitmap&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
