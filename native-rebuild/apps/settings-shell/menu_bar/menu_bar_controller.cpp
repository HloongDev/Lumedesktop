#include "apps/settings-shell/menu_bar/menu_bar_controller.h"
#include "apps/settings-shell/settings_tray.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/menu_bar/menu_bar_runtime.h"
#include <filesystem>
#include <utility>

namespace lume::remake {
namespace {
class NativeRuntime final : public MenuBarController::Runtime {
public:
    bool Initialize(HINSTANCE instance, HWND owner, const menu_bar::Preferences& p,
        std::function<void()> settings, bool effects, std::string_view language) override {
        platform::windows::MenuBarRuntime::Options options;
        options.instance = instance;
        options.owner = owner;
        options.openSettings = std::move(settings);
        if (effects && owner) options.requestExit = [owner] {
            // Let the menu unwind before the shell shuts down its desktop services.
            PostMessageW(owner, WM_COMMAND, SettingsTray::ExitCommand, 0);
        };
        options.wallpaperHandler = wallpaperHandler_;
        options.widgetHandler = widgetHandler_;
        options.launchpadAvailable = launchpadAvailable_;
        options.openLaunchpad = openLaunchpad_;
        options.systemEffects = effects;
        return runtime_.Initialize(std::move(options), p, language);
    }
    bool Apply(const menu_bar::Preferences& p) override { return runtime_.Apply(p); }
    void SetLanguage(std::string_view value) override { runtime_.SetLanguage(value); }
    void SetWallpaperHandler(std::function<void(HWND, RECT)> handler) override {
        wallpaperHandler_ = std::move(handler);
        runtime_.SetWallpaperHandler(wallpaperHandler_);
    }
    void SetWidgetHandler(std::function<void(HWND, RECT)> handler) override {
        widgetHandler_ = std::move(handler);
        runtime_.SetWidgetHandler(widgetHandler_);
    }
    void SetLaunchpadHandler(std::function<bool()> available, std::function<bool(HMONITOR)> open) override {
        launchpadAvailable_ = std::move(available);
        openLaunchpad_ = std::move(open);
        runtime_.SetLaunchpadHandler(launchpadAvailable_, openLaunchpad_);
    }
    void Shutdown() override { runtime_.Shutdown(); }
    void RefreshVisibility() override {
        for (const auto window : runtime_.Handles()) {
            if (!IsWindowVisible(window)) { runtime_.Refresh(); break; }
        }
    }
    bool Running() const override { return runtime_.Running(); }
    std::string Error() const override { return runtime_.Error(); }
    std::vector<HWND> Handles() const override { return runtime_.Handles(); }
private:
    std::function<void(HWND, RECT)> wallpaperHandler_;
    std::function<void(HWND, RECT)> widgetHandler_;
    std::function<bool()> launchpadAvailable_;
    std::function<bool(HMONITOR)> openLaunchpad_;
    platform::windows::MenuBarRuntime runtime_;
};
}
struct MenuBarController::Impl {
    Impl(settings::IFileStore* value, std::unique_ptr<Runtime> native)
        : files(value ? *value : localFiles), store(files),
          runtime(native ? std::move(native) : std::make_unique<NativeRuntime>()) {}
    platform::windows::LocalSettingsFileStore localFiles;
    settings::IFileStore& files;
    menu_bar::PreferencesStore store;
    std::unique_ptr<Runtime> runtime;
    menu_bar::Preferences preferences;
    menu_bar::LoadState loaded = menu_bar::LoadState::Fresh;
    std::string path, language = "zh-CN", error;
    HINSTANCE instance = nullptr;
    HWND owner = nullptr;
    std::function<void()> openSettings;
    bool initialized = false, systemEffects = true;
};
MenuBarController::MenuBarController(settings::IFileStore* files, std::unique_ptr<Runtime> runtime)
    : impl_(std::make_unique<Impl>(files, std::move(runtime))) {}
MenuBarController::~MenuBarController() { Shutdown(); }

bool MenuBarController::Initialize(HINSTANCE instance, HWND owner, const std::string& path,
    std::function<void()> openSettings, bool systemEffects) {
    Shutdown();
    auto& self = *impl_;
    self.preferences = {};
    self.error.clear();
    self.instance = instance;
    self.owner = owner;
    self.openSettings = std::move(openSettings);
    self.systemEffects = systemEffects;
    self.path = path;
    try {
        if (path.empty() || path.find('\0') != std::string::npos || !std::filesystem::u8path(path).is_absolute()) {
            self.error = "preferences-load";
            return false;
        }
        const auto loaded = self.store.Load(path);
        self.loaded = loaded.state;
        self.initialized = true;
        if (loaded.state == menu_bar::LoadState::Failed) {
            self.error = "preferences-load";
            return false;
        }
        self.preferences = loaded.preferences;
        if (!self.runtime->Initialize(instance, owner, self.preferences, self.openSettings,
                systemEffects, self.language)) {
            self.error = "runtime-start";
            return false;
        }
        return true;
    } catch (...) { self.error = "preferences-load"; return false; }
}
void MenuBarController::Shutdown() {
    auto& self = *impl_;
    self.runtime->Shutdown();
    self.initialized = false;
}
void MenuBarController::SetLanguage(std::string_view language) {
    auto& self = *impl_;
    self.language = language == "en" || language == "zh-TW" ? std::string(language) : "zh-CN";
    self.runtime->SetLanguage(self.language);
}
void MenuBarController::SetWallpaperHandler(std::function<void(HWND, RECT)> handler) {
    impl_->runtime->SetWallpaperHandler(std::move(handler));
}
void MenuBarController::SetWidgetHandler(std::function<void(HWND, RECT)> handler) {
    impl_->runtime->SetWidgetHandler(std::move(handler));
}
void MenuBarController::SetLaunchpadHandler(std::function<bool()> available, std::function<bool(HMONITOR)> open) {
    impl_->runtime->SetLaunchpadHandler(std::move(available), std::move(open));
}
const menu_bar::Preferences& MenuBarController::Preferences() const { return impl_->preferences; }
bool MenuBarController::Enabled() const { return Preferences().enabled; }
bool MenuBarController::Running() const { return impl_->runtime->Running(); }
std::string MenuBarController::Error() const {
    return impl_->error.empty() ? impl_->runtime->Error() : impl_->error;
}
std::vector<HWND> MenuBarController::Handles() const { return impl_->runtime->Handles(); }

bool MenuBarController::Apply(const menu_bar::Preferences& next) {
    auto& self = *impl_;
    if (!self.initialized || self.loaded == menu_bar::LoadState::Failed) return false;
    if (!menu_bar::Valid(next.material)) { self.error = "preferences-value"; return false; }
    try {
        const auto current = self.store.Load(self.path);
        if (current.state == menu_bar::LoadState::Failed) {
            self.error = "preferences-load";
            return false;
        }
        if (current.state != self.loaded || current.preferences != self.preferences) {
            self.error = "preferences-conflict";
            return false;
        }
        if (next == self.preferences && Error().empty()) return true;
        const auto before = self.preferences;
        const auto restore = [&] {
            if (self.runtime->Apply(before)) return true;
            self.runtime->Shutdown();
            self.error = "runtime-rollback";
            return false;
        };
        if (!self.runtime->Apply(next)) {
            self.error = "runtime-apply";
            restore();
            return false;
        }
        if (!self.store.Save(self.path, next)) {
            self.error = "preferences-save";
            restore();
            return false;
        }
        self.preferences = next;
        self.loaded = menu_bar::LoadState::Loaded;
        self.error.clear();
        return true;
    } catch (...) {
        self.runtime->Shutdown();
        self.error = "runtime-rollback";
        return false;
    }
}
bool MenuBarController::SetEnabled(bool value) { auto p = Preferences(); p.enabled = value; return Apply(p); }
bool MenuBarController::SetAllDisplays(bool value) { auto p = Preferences(); p.allDisplays = value; return Apply(p); }
bool MenuBarController::SetWallpaperShortcut(bool value) { auto p = Preferences(); p.wallpaperShortcut = value; return Apply(p); }
bool MenuBarController::SetWidgetShortcut(bool value) { auto p = Preferences(); p.widgetShortcut = value; return Apply(p); }
bool MenuBarController::SetApplicationMenus(bool value) { auto p = Preferences(); p.applicationMenus = value; return Apply(p); }
bool MenuBarController::SetReserveWorkArea(bool value) { auto p = Preferences(); p.reserveWorkArea = value; return Apply(p); }
bool MenuBarController::SetHideFullscreen(bool value) { auto p = Preferences(); p.hideFullscreen = value; return Apply(p); }
bool MenuBarController::SetAutoHide(bool value) { auto p = Preferences(); p.autoHide = value; return Apply(p); }
bool MenuBarController::SetMaterial(menu_bar::Material value) { auto p = Preferences(); p.material = value; return Apply(p); }
bool MenuBarController::Reset() { return Apply({}); }
bool MenuBarController::Retry() {
    auto& self = *impl_;
    return Initialize(self.instance, self.owner, self.path, self.openSettings, self.systemEffects);
}
void MenuBarController::CheckStartup() {
    auto& self = *impl_;
    if (!self.initialized || self.loaded == menu_bar::LoadState::Failed || !Enabled()) return;
    if (Running()) {
        // Re-evaluate a transient fullscreen/shell state without forcing the bar visible.
        self.runtime->RefreshVisibility();
        return;
    }
    // ABM_NEW can fail while Explorer is starting. Re-read preferences before
    // recreating any windows; a disabled or unreadable profile must stay off.
    if (self.error == "runtime-start" || (self.error.empty() && !self.runtime->Error().empty())) Retry();
}
}
