#include "platform/windows/menu_bar/menu_bar_runtime.h"
#include "platform/windows/menu_bar/start_menu.h"
#include "platform/windows/menu_bar/native_application_menu.h"
#include "platform/windows/menu_bar/menu_bar_actions.h"
#include "platform/windows/menu_bar/menu_bar_appearance.h"
#include "platform/windows/menu_bar/menu_bar_wallpaper.h"
#include "platform/windows/control_center/battery_status.h"
#include "platform/windows/control_center/control_center_window.h"
#include "platform/windows/control_center/input_profiles.h"
#include "platform/windows/menu_bar/menu_bar_glyphs.h"
#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/ui_font.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/widget_ui/window_composition.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/fullscreen_overlay.h"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace {
constexpr auto BarClass = lume::window_ids::MenuBarClass;
constexpr wchar_t HubClass[] = L"Lume.Native.MenuBar.Watcher";
constexpr UINT RefreshMessage = WM_APP + 0x620;
constexpr UINT ReflowMessage = WM_APP + 0x621;
constexpr UINT AppBarMessage = WM_APP + 0x622;
constexpr UINT WallpaperReadyMessage = WM_APP + 0x623;
constexpr UINT WallpaperRequestMessage = WM_APP + 0x624;
constexpr UINT_PTR StatusTimer = 1;
constexpr UINT_PTR EventTimer = 2;
constexpr UINT_PTR MaterialStartTimer = 3;
constexpr UINT_PTR AutoHidePollTimer = 4;
constexpr UINT_PTR AutoHideAnimTimer = 5;
constexpr float Height = 30.f;
constexpr float AutoHideTriggerDepth = 2.f;
constexpr float AutoHideHoverGrace = 8.f;
constexpr UINT AutoHidePollMs = 40;
constexpr UINT AutoHideAnimFrameMs = 16;
constexpr ULONGLONG AutoHideRevealDwellMs = 80;
constexpr ULONGLONG AutoHideLeaveDelayMs = 280;
constexpr ULONGLONG AutoHideRevealAnimMs = 150;
constexpr ULONGLONG AutoHideHideAnimMs = 130;
using Icon = control_center::StatusStrip::Icon;
bool AnimationsEnabled() {
    BOOL animate = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0) || animate != FALSE;
}
bool HasVisibleOwnedPopup(HWND owner, HWND hub) {
    if (!owner) return false;
    struct Probe { HWND owner, hub; bool found = false; } probe{owner, hub};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<Probe*>(data);
        if (candidate != state.owner && candidate != state.hub && IsWindowVisible(candidate) &&
            GetWindow(candidate, GW_OWNER) == state.owner) {
            state.found = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&probe));
    return probe.found;
}
std::wstring ApplicationName(HWND window, const std::wstring& fallback) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (!process) return fallback;
    const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!handle) return fallback;
    std::wstring file(32768, L'\0');
    DWORD size = static_cast<DWORD>(file.size());
    const bool found = QueryFullProcessImageNameW(handle, 0, file.data(), &size) != FALSE;
    CloseHandle(handle);
    if (!found) return fallback;
    file.resize(size);
    auto name = std::filesystem::path(file).stem().wstring();
    if (process == GetCurrentProcessId()) return L"Lume";
    // Executable metadata on disconnected/network-backed applications must not
    // hold up a foreground transition. The filename remains a useful identity.
    if (file.size() < 3 || GetDriveTypeW(file.substr(0, 3).c_str()) != DRIVE_FIXED) return name;
    DWORD unused = 0;
    const auto bytes = GetFileVersionInfoSizeW(file.c_str(), &unused);
    if (!bytes || bytes > 1024 * 1024) return name;
    std::vector<BYTE> data(bytes);
    if (!GetFileVersionInfoW(file.c_str(), 0, bytes, data.data())) return name;
    struct Translation { WORD language, page; };
    Translation* languages = nullptr;
    UINT languageBytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&languages), &languageBytes)) return name;
    for (unsigned i = 0; i < languageBytes / sizeof(Translation) && i < 16; ++i) {
        wchar_t query[96]{};
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\FileDescription", languages[i].language, languages[i].page);
        wchar_t* text = nullptr;
        UINT count = 0;
        if (VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&text), &count) && text && count > 1 && count < 200)
            return std::wstring(text, count - 1);
    }
    return name.empty() ? fallback : name;
}
UINT MonitorDpi(HMONITOR monitor) {
    UINT x = 96, y = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y)) || !x) return 96;
    return x;
}
void OpenSettings(HWND owner, const wchar_t* uri) {
    ShellExecuteW(owner, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}
const std::wstring& MenuFont() {
    static const std::wstring family = [] {
        for (const auto face : {L"SF Pro Text", L"Inter", L"Segoe UI Variable Text"})
            if (ui_font::Available(face)) return std::wstring(face);
        return std::wstring(ui_font::Family());
    }();
    return family;
}
}

struct MenuBarRuntime::Impl {
    struct Bar {
        enum class Kind { Lume, Application, Native, Window, Status, Wallpaper, Widgets };
        struct Hit { Kind kind; float x, width; unsigned value = 0; bool enabled = true; };
        Impl* runtime = nullptr;
        HWND window = nullptr;
        HMONITOR monitor = nullptr;
        RECT screen{}, bounds{};
        UINT dpi = 96;
        bool registered = false, appBarPositioned = false, positioning = false, hidden = false, repaint = true;
        bool fullscreenSuppressed = false, autoHideRevealed = true, hasMonitorAbove = false;
        float autoHideProgress = 1.f, autoHideAnimFrom = 1.f;
        ULONGLONG autoHideAnimStart = 0, revealSince = 0, hideDeadline = 0;
        BYTE overlayOpacity = 255;
        bool separateForeground = false;
        int hover = -1, pressed = -1, backdropPolicy = -1;
        BackdropStatus backdrop;
        std::vector<std::uint32_t> wallpaperColors;
        menu_bar_appearance::Appearance appearance;
        bool appearanceDirty = true;
        std::vector<Hit> hits;
        WidgetCanvas canvas{MenuFont()};
        LayeredSurface surface;
        WidgetBitmap frame, inputMask;
        WidgetMaterialRuntime material;
        std::uint32_t contentGeneration = 0;
        bool materialFallback = false;
        int Px(float value) const { return static_cast<int>(std::lround(value * dpi / 96.f)); }
        int HitAt(LPARAM l) const {
            const float x = GET_X_LPARAM(l) * 96.f / dpi, y = GET_Y_LPARAM(l) * 96.f / dpi;
            if (y < 0 || y >= Height) return -1;
            for (std::size_t i = 0; i < hits.size(); ++i)
                if (x >= hits[i].x && x < hits[i].x + hits[i].width && hits[i].enabled) return static_cast<int>(i);
            return -1;
        }
        RECT Anchor(const Hit& hit) const {
            return {bounds.left + Px(hit.x), bounds.top, bounds.left + Px(hit.x + hit.width), bounds.bottom};
        }
    };
    Options options;
    menu_bar::Preferences preferences;
    std::string language = "zh-CN", error;
    HWND hub = nullptr, target = nullptr, wallpaperHost = nullptr, widgetHost = nullptr;
    HWND activeMenuBar = nullptr, centerHost = nullptr, trayHost = nullptr;
    DWORD targetProcess = 0;
    std::wstring appName, input, date, clockTime;
    std::vector<menu_bar_native::Caption> captions;
    std::vector<std::unique_ptr<Bar>> bars;
    HWINEVENTHOOK foregroundHook = nullptr, objectHook = nullptr;
    bool queued = false, rebuilding = false, menuOpen = false;
    bool statusTimerActive = false, autoHidePollActive = false, autoHideAnimActive = false;
    bool reflowQueued = false, deferredReflow = false, forceRefresh = false;
    std::uint64_t paintCount = 0;
    control_center::BatteryStatus battery;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    std::unique_ptr<ControlCenterWindow> center;
    std::shared_ptr<std::atomic<bool>> cancelTray;
    WindowsThemeColors theme;
    struct WallpaperWork {
        std::atomic<bool> cancel{false}, done{false};
        std::vector<menu_bar_wallpaper::Sample> screens;
    };
    std::shared_ptr<WallpaperWork> wallpaperWork;
    std::thread wallpaperThread;
    bool wallpaperQueued = false;
    inline static thread_local std::vector<Impl*> watchers;

    const wchar_t* Tr(const wchar_t* cn, const wchar_t* tw, const wchar_t* en) const {
        return language == "en" ? en : language == "zh-TW" ? tw : cn;
    }
    std::pair<std::wstring, std::wstring> Clock() const {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        wchar_t day[96]{}, time[40]{};
        const wchar_t* locale = language == "en" ? L"en-US" : language == "zh-TW" ? L"zh-TW" : L"zh-CN";
        GetDateFormatEx(locale, 0, &now, language == "en" ? L"ddd MMM d" : L"M月d日 ddd", day, 96, nullptr);
        GetTimeFormatEx(locale, 0, &now, L"HH:mm", time, 40);
        return {day, time};
    }
    bool Owned(HWND window) const {
        if (!window || window == hub) return true;
        if (std::any_of(bars.begin(), bars.end(), [&](const auto& bar) { return bar->window == window; })) return true;
        if (wallpaperHost && GetWindow(window, GW_OWNER) == wallpaperHost) return true;
        if (widgetHost && GetWindow(window, GW_OWNER) == widgetHost) return true;
        return center && center->Handle() == window;
    }
    void DismissWallpaper() {
        if (!std::exchange(wallpaperHost, nullptr) || !options.wallpaperHandler) return;
        try { options.wallpaperHandler(nullptr, {}); }
        catch (...) { error = "menu-bar-runtime"; }
    }
    void DismissWidgets() {
        if (!std::exchange(widgetHost, nullptr) || !options.widgetHandler) return;
        try { options.widgetHandler(nullptr, {}); }
        catch (...) { error = "menu-bar-runtime"; }
    }
    void DismissPanels() { DismissWallpaper(); DismissWidgets(); }
    static void CALLBACK Event(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
        if (event != EVENT_SYSTEM_FOREGROUND && (object != OBJID_WINDOW || child != CHILDID_SELF)) return;
        for (auto* self : watchers) {
            if (!self->hub || (event != EVENT_SYSTEM_FOREGROUND && window != self->target) || self->Owned(window)) continue;
            self->Queue(false);
        }
    }
    void Queue(bool reflow, bool force = false) {
        if (!hub) return;
        forceRefresh = forceRefresh || force;
        if (reflow) {
            if (menuOpen) { deferredReflow = true; return; }
            if (!reflowQueued) reflowQueued = PostMessageW(hub, ReflowMessage, 0, 0) != FALSE;
        } else if (!queued) queued = SetTimer(hub, EventTimer, 24, nullptr) != 0;
    }
    bool EffectiveReserveWorkArea() const {
        return preferences.reserveWorkArea && !preferences.autoHide;
    }
    POINT BarLocation(const Bar& bar) const {
        if (!preferences.autoHide || bar.hasMonitorAbove) return {bar.bounds.left, bar.bounds.top};
        const float p = std::clamp(bar.autoHideProgress, 0.f, 1.f);
        const float eased = p * p * (3.f - 2.f * p);
        const int height = bar.bounds.bottom - bar.bounds.top;
        const int offset = static_cast<int>(std::lround((1.f - eased) * static_cast<float>(height)));
        return {bar.bounds.left, bar.bounds.top - offset};
    }
    BYTE BarOpacity(const Bar& bar) const {
        if (!preferences.autoHide) return bar.overlayOpacity;
        const float p = std::clamp(bar.autoHideProgress, 0.f, 1.f);
        const float eased = p * p * (3.f - 2.f * p);
        const int alpha = static_cast<int>(std::lround(static_cast<float>(bar.overlayOpacity) * eased));
        return static_cast<BYTE>(std::clamp(alpha, 0, 255));
    }
    void StartAutoHideAnim() {
        if (hub && !autoHideAnimActive)
            autoHideAnimActive = SetTimer(hub, AutoHideAnimTimer, AutoHideAnimFrameMs, nullptr) != 0;
    }
    void StopAutoHideAnim() {
        if (hub && autoHideAnimActive) KillTimer(hub, AutoHideAnimTimer);
        autoHideAnimActive = false;
    }
    void UpdateStatusTimer() {
        if (!hub) return;
        const bool anyVisible = std::any_of(bars.begin(), bars.end(), [](const auto& bar) { return !bar->hidden; });
        if (anyVisible && !statusTimerActive) statusTimerActive = SetTimer(hub, StatusTimer, 1000, nullptr) != 0;
        else if (!anyVisible && statusTimerActive) { KillTimer(hub, StatusTimer); statusTimerActive = false; }
    }
    void HideBar(Bar& bar) {
        bar.hidden = true;
        bar.hover = bar.pressed = -1;
        bar.separateForeground = false;
        if (bar.window) ShowWindow(bar.window, SW_HIDE);
        if (wallpaperHost == bar.window || widgetHost == bar.window) DismissPanels();
        if (center && centerHost == bar.window) { center->Close(); centerHost = nullptr; }
        if (trayHost == bar.window) trayHost = nullptr;
        DetachMaterial(bar);
    }
    bool Position(Bar& bar) {
        if (!bar.window || bar.positioning) return false;
        bar.positioning = true;
        const auto finish = [&] { bar.positioning = false; };
        RECT bounds = bar.screen;
        const LONG height = bar.Px(Height);
        bounds.bottom = bounds.top + height;
        if (options.systemEffects && EffectiveReserveWorkArea()) {
            APPBARDATA app{sizeof(app)};
            app.hWnd = bar.window;
            app.uCallbackMessage = AppBarMessage;
            if (!bar.registered) {
                bar.registered = SHAppBarMessage(ABM_NEW, &app) != 0;
                bar.appBarPositioned = false;
                if (!bar.registered) { finish(); return false; }
            }
            if (bar.registered) {
                app.uEdge = ABE_TOP;
                app.rc = bar.screen;
                SHAppBarMessage(ABM_QUERYPOS, &app);
                app.rc.bottom = app.rc.top + height;
                if (!bar.appBarPositioned || !EqualRect(&bar.bounds, &app.rc)) {
                    SHAppBarMessage(ABM_SETPOS, &app);
                    bar.appBarPositioned = true;
                }
                bounds = app.rc;
                if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) { finish(); return false; }
            }
        } else if (bar.registered) {
            APPBARDATA app{sizeof(app)}; app.hWnd = bar.window;
            SHAppBarMessage(ABM_REMOVE, &app); bar.registered = bar.appBarPositioned = false;
        }
        if (!EqualRect(&bar.bounds, &bounds)) {
            if (wallpaperHost == bar.window || widgetHost == bar.window) DismissPanels();
            bar.repaint = true;
        }
        bar.bounds = bounds;
        const auto location = BarLocation(bar);
        const RECT placed{location.x, location.y, location.x + (bounds.right - bounds.left), location.y + height};
        RECT current{};
        if (!GetWindowRect(bar.window, &current) || !EqualRect(&current, &placed))
            SetWindowPos(bar.window, HWND_TOPMOST, placed.left, placed.top,
                bounds.right - bounds.left, height, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        finish();
        return true;
    }
    void StopWallpaper() {
        if (wallpaperWork) wallpaperWork->cancel.store(true);
        if (wallpaperThread.joinable()) wallpaperThread.join();
        wallpaperWork.reset();
    }
    void StartWallpaper() {
        StopWallpaper();
        HIGHCONTRASTW contrast{sizeof(contrast)};
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
            (contrast.dwFlags & HCF_HIGHCONTRASTON);
        if (!options.systemEffects || options.wallpaperColors || !EffectiveReserveWorkArea() || !hub || bars.empty() || !theme.transparency ||
            highContrast || GetSystemMetrics(SM_REMOTESESSION)) return;
        auto work = std::make_shared<WallpaperWork>();
        for (const auto& bar : bars) work->screens.push_back({bar->screen, bar->dpi, {}});
        wallpaperWork = work;
        const auto notify = hub;
        try {
            wallpaperThread = std::thread([work, notify] {
                const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (SUCCEEDED(apartment)) {
                    try { menu_bar_wallpaper::Read(work->screens, work->cancel); } catch (...) {}
                    CoUninitialize();
                }
                work->done.store(true);
                if (!work->cancel.load()) PostMessageW(notify, WallpaperReadyMessage, 0, 0);
            });
        } catch (...) { wallpaperWork.reset(); }
    }
    void QueueWallpaper() {
        if (hub && !wallpaperQueued) wallpaperQueued = PostMessageW(hub, WallpaperRequestMessage, 0, 0) != FALSE;
    }
    void FinishWallpaper() {
        if (!wallpaperWork || !wallpaperWork->done.load()) return;
        if (wallpaperThread.joinable()) wallpaperThread.join();
        auto work = std::exchange(wallpaperWork, {});
        for (auto& bar : bars) for (auto& sample : work->screens)
            if (EqualRect(&bar->screen, &sample.monitor)) {
                bar->wallpaperColors = std::move(sample.colors); bar->repaint = bar->appearanceDirty = true; break;
            }
        ReadStatus(true);
    }
    bool ConfigureBackdrop(Bar& bar, bool highContrast, const menu_bar_appearance::Appearance& appearance,
        bool transparent) {
        BOOL composition = FALSE;
        const bool sharedGlass = preferences.material == menu_bar::Material::Frosted ||
            preferences.material == menu_bar::Material::Liquid;
        const bool allowed = !transparent && !sharedGlass && !highContrast && theme.transparency && !GetSystemMetrics(SM_REMOTESESSION) &&
            SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition;
        const int policy = transparent ? -2 : sharedGlass ? -3 : allowed
            ? static_cast<int>(appearance.background | 0x01000000u) : 0;
        if (bar.backdropPolicy == policy) return true;
        bar.backdropPolicy = policy;
        const bool hadNativeBackdrop = bar.backdrop.requestAccepted;
        bar.backdrop = {}; bar.backdrop.window = bar.window;
        if (!allowed) {
            SetLastError(ERROR_SUCCESS);
            const bool cleared = window_composition::WriteAccent(bar.window, {0, 0, 0, 0});
            if (!cleared) bar.backdrop.win32Error = GetLastError();
            window_composition::Accent actual{};
            bar.backdrop.readbackMatched = cleared && window_composition::ReadAccent(bar.window, actual) && actual.state == 0;
            bar.backdrop.readableFallback = !transparent;
            // A machine without this optional API never acquired native blur.
            // Failure to remove a previously accepted blur rejects the change.
            return (!transparent && !sharedGlass) || cleared || !hadNativeBackdrop;
        }
        const auto apply = [&](const window_composition::Accent& accent) {
            SetLastError(ERROR_SUCCESS);
            const bool accepted = window_composition::WriteAccent(bar.window, accent);
            if (!accepted) { bar.backdrop.win32Error = GetLastError(); return false; }
            bar.backdrop.accentState = accent.state;
            bar.backdrop.requestAccepted = true;
            bar.backdrop.readableFallback = false;
            bar.backdrop.win32Error = ERROR_SUCCESS;
            window_composition::Accent actual{};
            bar.backdrop.readbackMatched = window_composition::ReadAccent(bar.window, actual) && actual.state == accent.state;
            return true;
        };
        if (!apply({4, 2, menu_bar_appearance::AccentColor(appearance.background), 0}))
            apply({3, 2, 0, 0});
        return true;
    }
    void DetachMaterial(Bar& bar) {
        if (bar.window) KillTimer(bar.window, MaterialStartTimer);
        bar.backdrop.widgetMaterial = bar.backdrop.materialReady = false;
        bar.backdrop.materialFrames = bar.backdrop.materialSources = bar.backdrop.materialSurfacePixels = 0;
        bar.material.Detach();
    }
    bool UpdateMaterial(Bar& bar, float width, bool newContent = true) {
        LumeMaterialParameters parameters{};
        parameters.size = sizeof(parameters);
        parameters.owner = bar.window;
        parameters.frosted = preferences.material == menu_bar::Material::Frosted;
        parameters.opticalProfile = 1;
        parameters.studioScope = glass_scope::Dock;
        parameters.opacityEnabled = 1;
        parameters.opacity = BarOpacity(bar) / 255.f;
        parameters.lightForeground = 1;
        parameters.contentEnabled = !bar.separateForeground;
        parameters.contentWidth = width;
        parameters.contentHeight = Height;
        parameters.contentPixels = bar.frame.pixels.data();
        parameters.contentPixelWidth = bar.frame.width;
        parameters.contentPixelHeight = bar.frame.height;
        if (newContent && ++bar.contentGeneration == 0) ++bar.contentGeneration;
        parameters.contentGeneration = bar.contentGeneration;
        // The shared shader reserves radius=0 for its default 22 DIP
        // rounding. A tiny positive radius makes this 30 DIP strip rectangular.
        const LumeMaterialPanel lens{0, 0, width, Height, .001f};
        parameters.lenses = &lens;
        parameters.lensCount = 1;
        parameters.cornerRadius = .001f;
        parameters.reducedMotion = 1;
        parameters.contactX = -.62f;
        parameters.contactY = -.85f;
        const bool attaching = bar.material.State() == WidgetMaterialState::Detached;
        const bool ok = attaching ? bar.material.Attach(parameters) : bar.material.Update(parameters);
        const auto status = bar.material.Status();
        bar.backdrop.widgetMaterial = ok;
        bar.backdrop.materialReady = status.frameReady && status.frames;
        bar.backdrop.materialFrames = status.frames;
        bar.backdrop.materialSources = status.sources;
        bar.backdrop.materialSurfacePixels = status.surfacePixels;
        bar.backdrop.materialFailed = !ok || status.failed != 0;
        bar.backdrop.materialError = status.lastError;
        if (!ok) return false;
        bar.backdrop.readableFallback = false;
        if (attaching && !SetTimer(bar.window, MaterialStartTimer, 1500, nullptr)) return false;
        return !status.failed;
    }
    void CheckMaterial(Bar& bar, bool expired = false) {
        if (!bar.backdrop.widgetMaterial || bar.hidden) return;
        const auto status = bar.material.Status();
        bar.backdrop.materialReady = status.frameReady && status.frames;
        bar.backdrop.materialFrames = status.frames;
        bar.backdrop.materialSources = status.sources;
        bar.backdrop.materialSurfacePixels = status.surfacePixels;
        bar.backdrop.materialFailed = status.failed != 0;
        bar.backdrop.materialError = status.lastError;
        if (status.failed || (expired && !bar.backdrop.materialReady)) {
            bar.backdrop.materialFailed = true;
            bar.materialFallback = true;
            DetachMaterial(bar);
            Paint(bar);
        } else if (bar.backdrop.materialReady) {
            KillTimer(bar.window, MaterialStartTimer);
            if (bar.separateForeground && bar.overlayOpacity == 255 &&
                (!preferences.autoHide || (bar.autoHideRevealed && bar.autoHideProgress >= 1.f))) {
                bar.separateForeground = false;
                Paint(bar);
            }
        }
    }
    bool Paint(Bar& bar) {
        const float width = static_cast<float>(bar.bounds.right - bar.bounds.left) * 96.f / bar.dpi;
        if (width < 80 || !bar.canvas.Begin(width, Height, bar.dpi)) return false;
        auto& canvas = bar.canvas;
        HIGHCONTRASTW contrast{sizeof(contrast)};
        const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
            (contrast.dwFlags & HCF_HIGHCONTRASTON);
        const bool wantsTransparent = preferences.material == menu_bar::Material::Transparent;
        const bool transparent = wantsTransparent && !highContrast && theme.transparency;
        const bool wantsGlass = preferences.material == menu_bar::Material::Frosted ||
            preferences.material == menu_bar::Material::Liquid;
        const bool glass = wantsGlass && (options.systemEffects || options.materialEffects) &&
            !bar.materialFallback && !highContrast && theme.transparency && !GetSystemMetrics(SM_REMOTESESSION);
        if (!glass) DetachMaterial(bar);
        const auto color = [](int index) { const auto c = GetSysColor(index); return static_cast<std::uint32_t>((GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c)); };
        if (bar.appearanceDirty) {
            bar.appearance = menu_bar_appearance::Resolve(theme, bar.wallpaperColors, EffectiveReserveWorkArea(),
                wantsTransparent && !transparent ? menu_bar::Material::Automatic : preferences.material);
            bar.appearanceDirty = false;
        }
        const auto& appearance = bar.appearance;
        const auto ink = highContrast ? color(COLOR_WINDOWTEXT) : glass ? 0xffffffu : appearance.foreground;
        const auto paper = highContrast ? color(COLOR_WINDOW) : appearance.background;
        if (!ConfigureBackdrop(bar, highContrast, appearance, transparent)) return false;
        if (wantsGlass && !glass) bar.backdrop.readableFallback = true;
        const float opacity = glass ? .004f : transparent ? menu_bar_appearance::TransparentHitOpacity :
            highContrast || !bar.backdrop.requestAccepted ? 1.f : appearance.opacity;
        bar.backdrop.dark = appearance.dark; bar.backdrop.wallpaperSampled = appearance.sampled;
        bar.backdrop.tintColor = paper; bar.backdrop.foregroundColor = ink; bar.backdrop.tintOpacity = opacity;
        bar.backdrop.material = preferences.material;
        bar.backdrop.transparent = transparent;
        bar.backdrop.accessibilityFallback = highContrast || (wantsTransparent && !transparent) ||
            (wantsGlass && (!theme.transparency || GetSystemMetrics(SM_REMOTESESSION)));
        // Alpha zero pixels of a layered HWND pass mouse input through. The
        // one-step alpha surface preserves menus without a visible backdrop.
        canvas.Rounded({0, 0, width, Height}, 0, glass ? 0u : paper, opacity);
        if (!transparent && !glass)
            canvas.Line(0, Height - .5f, width, Height - .5f, ink, appearance.dark ? .08f : .09f, 1.f);
        bar.hits.clear();
        auto hit = [&](Bar::Kind kind, float x, float w, unsigned value = 0, bool enabled = true) {
            const int index = static_cast<int>(bar.hits.size());
            bar.hits.push_back({kind, x, w, value, enabled});
            if (enabled && (index == bar.hover || index == bar.pressed))
                canvas.Rounded({x + 1, 2.5f, w - 2, Height - 5}, 6.5f, ink, index == bar.pressed ? .19f : .105f);
        };
        const auto snap = [&](float pos) { return bar.Px(pos) * 96.f / bar.dpi; };
        const float mid = snap(Height * .5f);
        constexpr float menuSize = 13.f, appSize = 13.75f, timeSize = 13.5f;
        constexpr auto menuWeight = WidgetTextWeight::Medium, appWeight = WidgetTextWeight::Bold,
                       timeWeight = WidgetTextWeight::Semibold;
        auto text = [&](const std::wstring& value, float x, float w, float size, WidgetTextWeight weight) {
            if (w <= 0) return;
            canvas.Text(value, {snap(x), mid - Height / 2, w, Height}, size, ink, 1, weight);
        };
        const float dateWidth = std::ceil(canvas.MeasureText(date, menuSize, menuWeight));
        const float timeWidth = std::ceil(canvas.MeasureText(L"00:00", timeSize, timeWeight));
        const float clockWidth = dateWidth + timeWidth + 36;
        std::vector<Icon> icons{Icon::Tray, Icon::Wifi, Icon::Bluetooth, Icon::Sound};
        if (battery.percent >= 0) icons.push_back(Icon::Battery);
        icons.insert(icons.end(), {Icon::Input, Icon::Search, Icon::Center});
        const bool clockVisible = width >= 560;
        // Keep the browser and control center reachable on portrait displays.
        const bool wallpaperVisible = preferences.wallpaperShortcut && options.wallpaperHandler && width >= 128.f;
        const bool widgetsVisible = preferences.widgetShortcut && options.widgetHandler && width >= 190.f;
        float rightWidth = (clockVisible ? clockWidth : 0.f) + (wallpaperVisible ? menu_bar_glyphs::WallpaperWidth : 0.f) +
            (widgetsVisible ? menu_bar_glyphs::WallpaperWidth : 0.f);
        for (const auto icon : icons) rightWidth += menu_bar_glyphs::Width(icon);
        while (rightWidth > width * .60f && icons.size() > 1) {
            rightWidth -= menu_bar_glyphs::Width(icons.front());
            icons.erase(icons.begin());
        }
        float right = width - 12 - rightWidth;
        const float leftLimit = std::max(42.f, std::min(right - 18.f, width >= 1000 ? width * .5f - 145.f : right - 18.f));
        hit(Bar::Kind::Lume, 5, 37);
        menu_bar_glyphs::WindowsMark(canvas, snap(23.5f), mid, ink, bar.dpi);
        float x = 42;
        const float appWidth = std::min({280.f, std::ceil(canvas.MeasureText(appName, appSize, appWeight)) + 28.f,
                                         std::max(0.f, leftLimit - x)});
        if (appWidth > 20) {
            hit(Bar::Kind::Application, x, appWidth);
            text(appName, x + 13, appWidth - 18, appSize, appWeight);
            x += appWidth;
        }
        if (preferences.applicationMenus && target) {
            if (captions.empty()) {
                const std::wstring label = Tr(L"窗口", L"視窗", L"Window");
                const float size = std::ceil(canvas.MeasureText(label, menuSize, menuWeight)) + 28;
                if (x + size <= leftLimit) { hit(Bar::Kind::Window, x, size); text(label, x + 14, size - 19, menuSize, menuWeight); }
            } else for (const auto& caption : captions) {
                const float size = std::ceil(canvas.MeasureText(caption.text, menuSize, menuWeight)) + 28;
                if (x + size > leftLimit) break;
                hit(Bar::Kind::Native, x, size, caption.position, caption.enabled);
                text(caption.text, x + 14, size - 19, menuSize, menuWeight);
                x += size;
            }
        }
        if (wallpaperVisible) {
            const auto size = menu_bar_glyphs::WallpaperWidth;
            hit(Bar::Kind::Wallpaper, right, size);
            menu_bar_glyphs::Wallpaper(canvas, snap(right + size / 2), mid, ink);
            right += size;
        }
        if (widgetsVisible) {
            const auto size = menu_bar_glyphs::WallpaperWidth;
            hit(Bar::Kind::Widgets, right, size);
            menu_bar_glyphs::Widgets(canvas, snap(right + size / 2), mid, ink);
            right += size;
        }
        for (const auto icon : icons) {
            const auto size = menu_bar_glyphs::Width(icon);
            hit(Bar::Kind::Status, right, size, static_cast<unsigned>(icon));
            const float centerX = snap(right + size / 2);
            if (icon == Icon::Battery) {
                const auto green = highContrast ? ink : (glass || appearance.dark) ? 0x43e886u : 0x087c42u;
                menu_bar_glyphs::Battery(canvas, centerX, mid, ink, green, battery);
            } else {
                menu_bar_glyphs::Status(canvas, icon, centerX, mid, ink, input);
            }
            right += size;
        }
        if (clockVisible) {
            hit(Bar::Kind::Status, right, clockWidth, static_cast<unsigned>(Icon::Clock));
            text(date, right + 10, dateWidth + 3, menuSize, menuWeight);
            text(clockTime, right + 20 + dateWidth, timeWidth + 5, timeSize, timeWeight);
        }
        if (!canvas.Finish(bar.frame)) return false;
        const POINT location = BarLocation(bar);
        const BYTE effectiveOpacity = BarOpacity(bar);
        bool presented = false;
        if (glass) {
            if (bar.separateForeground) {
                // On return the glass may still be warming up. Keep the text
                // on the layered HWND for this visible session, so it follows
                // the Dock even before a capture and is never drawn twice.
                presented = bar.surface.Present(bar.window, bar.frame, &location, effectiveOpacity);
            } else {
                bar.inputMask.width = bar.frame.width;
                bar.inputMask.height = bar.frame.height;
                bar.inputMask.pixels.assign(bar.frame.pixels.size(), 0x01000000u);
                presented = bar.surface.Present(bar.window, bar.inputMask, &location);
            }
            if (presented && !UpdateMaterial(bar, width)) {
                bar.materialFallback = true;
                DetachMaterial(bar);
                return Paint(bar);
            }
        } else presented = bar.surface.Present(bar.window, bar.frame, &location, effectiveOpacity);
        if (presented) ++paintCount;
        return presented;
    }
    void PresentAutoHideFrame(Bar& bar) {
        if (bar.hidden || !bar.window) return;
        const auto location = BarLocation(bar);
        const auto effectiveOpacity = BarOpacity(bar);
        const auto width = static_cast<float>(bar.bounds.right - bar.bounds.left) * 96.f / bar.dpi;
        if (!bar.surface.PresentFrame(bar.window, &location, effectiveOpacity) ||
            (bar.backdrop.widgetMaterial && !UpdateMaterial(bar, width, false))) {
            if (!Paint(bar)) error = "menu-bar-render";
        }
    }
    void SetAutoHideTarget(Bar& bar, bool reveal, ULONGLONG now) {
        if (bar.autoHideRevealed == reveal) return;
        bar.autoHideRevealed = reveal;
        const bool animated = AnimationsEnabled();
        if (reveal) {
            bar.hideDeadline = 0;
            if (!animated) {
                bar.autoHideProgress = 1.f;
                bar.autoHideAnimFrom = 1.f;
                bar.autoHideAnimStart = 0;
            } else {
                if (bar.autoHideProgress <= 0.f) bar.autoHideProgress = .05f;
                bar.autoHideAnimFrom = bar.autoHideProgress;
                bar.autoHideAnimStart = now;
                StartAutoHideAnim();
            }
            bar.repaint = true;
            ReadStatus(false);
        } else {
            bar.hover = bar.pressed = -1;
            if (!animated) {
                bar.autoHideProgress = 0.f;
                bar.autoHideAnimFrom = 0.f;
                bar.autoHideAnimStart = 0;
                HideBar(bar);
                UpdateStatusTimer();
            } else {
                bar.autoHideAnimFrom = bar.autoHideProgress;
                bar.autoHideAnimStart = now;
                if (!bar.hidden && bar.backdrop.widgetMaterial && !bar.separateForeground) {
                    bar.separateForeground = true;
                    if (!Paint(bar)) error = "menu-bar-render";
                }
                StartAutoHideAnim();
            }
        }
    }
    void CheckAutoHide() {
        if (!hub || !preferences.autoHide || bars.empty()) return;
        POINT cursor{};
        const bool hasCursor = options.cursorPosition ? options.cursorPosition(cursor) : (GetCursorPos(&cursor) != FALSE);
        bool mouseButtonDown = false;
        if (options.systemEffects) {
            mouseButtonDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0 ||
                (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0;
        }
        const ULONGLONG now = GetTickCount64();
        for (auto& item : bars) {
            auto& bar = *item;
            if (bar.fullscreenSuppressed) {
                bar.autoHideRevealed = false;
                bar.autoHideProgress = 0.f;
                bar.autoHideAnimStart = 0;
                bar.revealSince = 0;
                bar.hideDeadline = 0;
                continue;
            }
            if (trayHost == bar.window && !control_center::VisibleTrayOverflow()) trayHost = nullptr;
            if (centerHost == bar.window && (!center || !center->IsOpen())) centerHost = nullptr;
            const bool keepOpen = (menuOpen && activeMenuBar == bar.window) ||
                (center && center->IsOpen() && centerHost == bar.window) ||
                (trayHost == bar.window && control_center::VisibleTrayOverflow() != nullptr) ||
                ((!bar.hidden || wallpaperHost == bar.window || widgetHost == bar.window) &&
                    HasVisibleOwnedPopup(bar.window, hub));
            const int triggerDepth = std::max(2, bar.Px(AutoHideTriggerDepth));
            const int hoverBottom = bar.screen.top + bar.Px(Height + AutoHideHoverGrace);
            const bool inX = hasCursor && cursor.x >= bar.screen.left && cursor.x < bar.screen.right;
            const bool inTrigger = inX && cursor.y >= bar.screen.top && cursor.y < bar.screen.top + triggerDepth;
            const bool inHover = inX && cursor.y >= bar.screen.top && cursor.y < hoverBottom;
            if (bar.autoHideRevealed) {
                if (keepOpen || inHover) {
                    bar.hideDeadline = 0;
                } else {
                    if (!bar.hideDeadline) bar.hideDeadline = now + AutoHideLeaveDelayMs;
                    else if (now >= bar.hideDeadline) {
                        bar.hideDeadline = 0;
                        SetAutoHideTarget(bar, false, now);
                    }
                }
            } else {
                if (keepOpen) {
                    bar.revealSince = 0;
                    bar.hideDeadline = 0;
                    SetAutoHideTarget(bar, true, now);
                } else if (inTrigger && !mouseButtonDown) {
                    if (!bar.revealSince) bar.revealSince = now;
                    if (now - bar.revealSince >= AutoHideRevealDwellMs) {
                        bar.revealSince = 0;
                        bar.hideDeadline = 0;
                        SetAutoHideTarget(bar, true, now);
                    }
                } else if (bar.autoHideProgress > 0.f && inHover && !mouseButtonDown) {
                    bar.revealSince = 0;
                    bar.hideDeadline = 0;
                    SetAutoHideTarget(bar, true, now);
                } else {
                    bar.revealSince = 0;
                }
            }
        }
    }
    void StepAutoHide() {
        if (!hub || !preferences.autoHide) { StopAutoHideAnim(); return; }
        const ULONGLONG now = GetTickCount64();
        bool anyAnimating = false;
        for (auto& item : bars) {
            auto& bar = *item;
            if (bar.fullscreenSuppressed) continue;
            const float targetProgress = bar.autoHideRevealed ? 1.f : 0.f;
            if (bar.autoHideProgress == targetProgress) continue;
            const float span = std::abs(targetProgress - bar.autoHideAnimFrom);
            const ULONGLONG baseMs = bar.autoHideRevealed ? AutoHideRevealAnimMs : AutoHideHideAnimMs;
            const ULONGLONG duration = std::max<ULONGLONG>(1,
                static_cast<ULONGLONG>(std::llround(static_cast<double>(baseMs) * static_cast<double>(span))));
            const float t = now >= bar.autoHideAnimStart
                ? std::clamp(static_cast<float>(now - bar.autoHideAnimStart) / static_cast<float>(duration), 0.f, 1.f)
                : 0.f;
            bar.autoHideProgress = bar.autoHideAnimFrom + (targetProgress - bar.autoHideAnimFrom) * t;
            if (t < 1.f) anyAnimating = true;
            else bar.autoHideProgress = targetProgress;
            if (bar.autoHideProgress <= 0.f && !bar.autoHideRevealed) {
                HideBar(bar);
                UpdateStatusTimer();
            } else if (bar.autoHideProgress >= 1.f && bar.autoHideRevealed) {
                const bool waitForGlass = bar.backdrop.widgetMaterial && !bar.backdrop.materialReady;
                bar.separateForeground = bar.overlayOpacity < 255 || waitForGlass;
                bar.repaint = true;
                if (!bar.hidden) {
                    if (!Paint(bar)) error = "menu-bar-render";
                    else bar.repaint = false;
                }
            } else {
                PresentAutoHideFrame(bar);
            }
        }
        if (!anyAnimating) StopAutoHideAnim();
    }
    void AdvanceReturn(Bar& bar) {
        const auto opacity = OverlayBarOpacity(bar.monitor);
        if (opacity == bar.overlayOpacity) return;
        if (!bar.overlayOpacity || !opacity) {
            // Check external fullscreen protection before revealing a window.
            ReadStatus(false);
            return;
        }
        bar.overlayOpacity = opacity;
        if (bar.hidden) return;
        PresentAutoHideFrame(bar);
    }
    void ReadStatus(bool force) {
        if (menuOpen || !hub) return;
        force = std::exchange(forceRefresh, false) || force;
        if (force) { theme = WindowsTheme(); for (auto& bar : bars) bar->appearanceDirty = true; }
        if (force && options.wallpaperColors) for (auto& bar : bars) {
            bar->wallpaperColors = options.wallpaperColors(bar->screen);
            if (bar->wallpaperColors.size() > 192) bar->wallpaperColors.resize(192);
        }
        auto foreground = options.foregroundWindow ? options.foregroundWindow() : GetForegroundWindow();
        if (foreground) foreground = GetAncestor(foreground, GA_ROOT);
        if (Owned(foreground) || window_ids::IsClass(foreground, window_ids::LaunchpadClass)) foreground = target;
        if (foreground && window_layer::ShellDesktop(foreground)) foreground = nullptr;
        DWORD process = 0;
        if (foreground) GetWindowThreadProcessId(foreground, &process);
        const bool changedTarget = foreground != target;
        const bool changedProcess = process != targetProcess;
        if (changedTarget) target = foreground;
        if (changedProcess || appName.empty()) {
            targetProcess = process;
            appName = target ? ApplicationName(target, Tr(L"应用", L"應用程式", L"Application")) :
                Tr(L"桌面", L"桌面", L"Desktop");
        }
        bool changed = force || changedTarget || changedProcess;
        if (changed) captions = target && preferences.applicationMenus ? menu_bar_native::Captions(target) :
            std::vector<menu_bar_native::Caption>{};
        const auto [nextDate, nextTime] = Clock();
        const auto nextInput = control_center::input_profiles::Badge(target);
        const auto nextBattery = control_center::ReadBattery();
        changed = changed || date != nextDate || clockTime != nextTime || input != nextInput || battery != nextBattery;
        date = nextDate; clockTime = nextTime; input = nextInput; battery = nextBattery;
        window_layer::Context context;
        if (options.systemEffects) context = window_layer::ReadContext();
        else if (target && !IsIconic(target)) {
            RECT frame{};
            if (GetWindowRect(target, &frame) && !(GetWindowLongPtrW(target, GWL_STYLE) & WS_CAPTION))
                for (const auto& item : bars)
                    if (frame.left <= item->screen.left && frame.top <= item->screen.top &&
                        frame.right >= item->screen.right && frame.bottom >= item->screen.bottom)
                        context.fullscreen.push_back(item->screen);
        }
        for (auto& item : bars) {
            auto& bar = *item;
            const auto alpha = OverlayBarOpacity(bar.monitor);
            if (alpha != bar.overlayOpacity) {
                bar.overlayOpacity = alpha;
                bar.repaint = true;
            }
            const bool fullscreen = !alpha || context.allDisplays ||
                ((preferences.hideFullscreen || context.exclusive) && std::any_of(context.fullscreen.begin(), context.fullscreen.end(),
                    [&](const RECT& area) { return window_layer::Intersects(area, bar.screen); }));
            bar.fullscreenSuppressed = fullscreen;
            if (fullscreen && preferences.autoHide) {
                bar.autoHideRevealed = false;
                bar.autoHideProgress = 0.f;
                bar.autoHideAnimStart = 0;
                bar.revealSince = 0;
                bar.hideDeadline = 0;
            }
            const bool shouldHide = fullscreen ||
                (preferences.autoHide && !bar.autoHideRevealed && bar.autoHideProgress <= 0.f);
            const bool revealing = bar.hidden && !shouldHide;
            if (shouldHide != bar.hidden) {
                if (shouldHide) {
                    HideBar(bar);
                }
                else {
                    bar.hidden = false;
                    bar.materialFallback = false;
                    bar.separateForeground = BarOpacity(bar) < 255;
                    bar.repaint = true;
                }
            }
            if (!bar.hidden) {
                if (changed || bar.repaint) {
                    if (!Paint(bar)) error = "menu-bar-render";
                    else bar.repaint = false;
                }
                // Set the first translucent frame before showing the HWND;
                // its retained pre-launchpad pixels are fully opaque.
                if (revealing && !bar.repaint) ShowWindow(bar.window, SW_SHOWNOACTIVATE);
            }
        }
        // One cheap input/power check per second, with no redraw when unchanged.
        // Fullscreen and auto-hide suppression suspend that check while hidden.
        UpdateStatusTimer();
    }
    bool CreateBars() {
        std::vector<HMONITOR> monitors;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            reinterpret_cast<std::vector<HMONITOR>*>(data)->push_back(monitor); return TRUE;
        }, reinterpret_cast<LPARAM>(&monitors));
        if (monitors.empty()) { error = "menu-bar-display"; return false; }
        std::vector<RECT> allScreens;
        for (const auto monitor : monitors) {
            MONITORINFO info{sizeof(info)};
            if (GetMonitorInfoW(monitor, &info)) allScreens.push_back(info.rcMonitor);
        }
        for (const auto monitor : monitors) {
            MONITORINFO info{sizeof(info)};
            if (!GetMonitorInfoW(monitor, &info) || (!preferences.allDisplays && !(info.dwFlags & MONITORINFOF_PRIMARY))) continue;
            auto item = std::make_unique<Bar>();
            auto* bar = item.get();
            bar->runtime = this; bar->monitor = monitor; bar->screen = info.rcMonitor;
            bar->bounds = info.rcMonitor; bar->dpi = MonitorDpi(monitor);
            bar->hasMonitorAbove = std::any_of(allScreens.begin(), allScreens.end(), [&](const RECT& other) {
                return other.bottom <= info.rcMonitor.top && other.bottom >= info.rcMonitor.top - 4 &&
                    other.left < info.rcMonitor.right && other.right > info.rcMonitor.left;
            });
            bar->autoHideRevealed = !preferences.autoHide;
            bar->autoHideProgress = preferences.autoHide ? 0.f : 1.f;
            bar->autoHideAnimFrom = bar->autoHideProgress;
            bar->hidden = preferences.autoHide;
            bars.push_back(std::move(item));
            bar->window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                BarClass, L"Lume", WS_POPUP, info.rcMonitor.left, info.rcMonitor.top, 1, 1,
                nullptr, nullptr, options.instance, bar);
            if (!bar->window) { error = "menu-bar-window"; return false; }
            const UINT actualDpi = GetDpiForWindow(bar->window);
            if (actualDpi) bar->dpi = actualDpi;
            if (!Position(*bar)) { error = "menu-bar-position"; return false; }
        }
        if (bars.empty()) { error = "menu-bar-display"; return false; }
        if (options.systemEffects) {
            std::vector<RECT> regions;
            for (const auto& bar : bars) regions.push_back(bar->screen);
            control_center::StatusStrip::SetTopBarRegions(this, regions);
        }
        ReadStatus(true);
        for (auto& bar : bars) if (!bar->hidden) ShowWindow(bar->window, SW_SHOWNOACTIVATE);
        if (preferences.autoHide && hub) {
            autoHidePollActive = SetTimer(hub, AutoHidePollTimer, AutoHidePollMs, nullptr) != 0;
            CheckAutoHide();
        }
        if (error.empty()) StartWallpaper();
        return error.empty();
    }
    void DestroyBars() {
        DismissPanels();
        StopWallpaper();
        if (hub) {
            if (autoHidePollActive) KillTimer(hub, AutoHidePollTimer);
            StopAutoHideAnim();
        }
        autoHidePollActive = false;
        centerHost = trayHost = nullptr;
        for (auto& bar : bars) {
            DetachMaterial(*bar);
            if (bar->registered) { APPBARDATA app{sizeof(app)}; app.hWnd = bar->window; SHAppBarMessage(ABM_REMOVE, &app); bar->registered = false; }
            if (bar->window) DestroyWindow(bar->window);
        }
        bars.clear();
    }
    bool Reflow() {
        if (rebuilding || !hub) return true;
        if (menuOpen) { deferredReflow = true; return true; }
        rebuilding = true;
        center.reset();
        DestroyBars();
        error.clear();
        const bool ok = CreateBars();
        rebuilding = false;
        if (!ok) { const auto failure = error; Stop(); error = failure; }
        return ok;
    }
    bool Start() {
        if (!preferences.enabled) return true;
        if (!options.instance) options.instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = options.instance; wc.lpfnWndProc = HubProc; wc.lpszClassName = HubClass;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { error = "menu-bar-register"; return false; }
        wc.lpfnWndProc = BarProc; wc.lpszClassName = BarClass; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { error = "menu-bar-register"; return false; }
        hub = CreateWindowExW(0, HubClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, options.instance, this);
        if (!hub) { error = "menu-bar-window"; return false; }
        watchers.push_back(this);
        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            Event, 0, 0, WINEVENT_OUTOFCONTEXT);
        objectHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE, nullptr,
            Event, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (options.systemEffects && (!foregroundHook || !objectHook)) {
            error = "menu-bar-events"; Stop(); return false;
        }
        ControlCenterWindow::SetLanguage(language);
        if (!CreateBars()) { Stop(); return false; }
        return true;
    }
    void Stop() {
        if (menuOpen) EndMenu();
        center.reset();
        if (cancelTray) cancelTray->store(true);
        cancelTray.reset();
        if (foregroundHook) UnhookWinEvent(foregroundHook);
        if (objectHook) UnhookWinEvent(objectHook);
        foregroundHook = objectHook = nullptr;
        watchers.erase(std::remove(watchers.begin(), watchers.end(), this), watchers.end());
        if (hub) {
            KillTimer(hub, StatusTimer);
            KillTimer(hub, EventTimer);
            KillTimer(hub, AutoHidePollTimer);
            KillTimer(hub, AutoHideAnimTimer);
        }
        DestroyBars();
        control_center::StatusStrip::SetTopBarRegions(this, {});
        if (hub) DestroyWindow(hub);
        hub = nullptr; queued = statusTimerActive = autoHidePollActive = autoHideAnimActive = false;
        reflowQueued = deferredReflow = menuOpen = forceRefresh = wallpaperQueued = false;
        target = activeMenuBar = centerHost = trayHost = nullptr; targetProcess = 0;
        captions.clear(); appName.clear(); input.clear(); date.clear(); clockTime.clear();
    }
    start_menu::SystemActions* SystemActions() const {
        return options.systemEffects ? &start_menu::WindowsActions() : options.isolatedActions;
    }
    bool LaunchpadAvailable() const {
        return options.openLaunchpad && (!options.launchpadAvailable || options.launchpadAvailable());
    }
    void StartCommand(HWND owner, UINT id) {
        if (!id || !IsWindow(owner)) return;
        if (id == start_menu::Preferences) {
            if (options.openSettings) options.openSettings();
            return;
        }
        if (id == start_menu::Quit) {
            if (options.requestExit) options.requestExit();
            return;
        }
        auto* actions = SystemActions();
        if (!actions) return;
        const wchar_t* confirm = nullptr;
        const wchar_t* failure = nullptr;
        switch (id) {
        case start_menu::TaskManager:
            failure = Tr(L"无法打开任务管理器。", L"無法開啟工作管理員。", L"Could not open Task Manager.");
            break;
        case start_menu::Restart:
            confirm = Tr(L"确定要重新启动电脑吗？请先保存工作。", L"確定要重新啟動電腦嗎？請先儲存工作。",
                L"Restart your computer now? Save your work first.");
            failure = Tr(L"无法重新启动电脑。", L"無法重新啟動電腦。", L"Could not restart the computer.");
            break;
        case start_menu::ShutDown:
            confirm = Tr(L"确定要关机吗？请先保存工作。", L"確定要關機嗎？請先儲存工作。",
                L"Shut down your computer now? Save your work first.");
            failure = Tr(L"无法关机。", L"無法關機。", L"Could not shut down the computer.");
            break;
        default: return;
        }
        if (confirm && actions->Prompt(owner, confirm, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) return;
        if (IsWindow(owner) && !actions->Execute(owner, static_cast<start_menu::Command>(id)) && IsWindow(owner))
            actions->Prompt(owner, failure, MB_OK | MB_ICONERROR);
    }
    UINT Choose(Bar& bar, const Bar::Hit& hit, bool application) {
        using Entry = LumeWidgetMenu::Entry;
        using Role = LumeWidgetMenu::Role;
        std::vector<Entry> entries;
        if (!application) {
            entries = {
                {Tr(L"偏好设置", L"偏好設定", L"Preferences"), start_menu::Preferences},
                {L"", 0, Role::Separator},
                {Tr(L"启动台", L"啟動台", L"Launchpad"), start_menu::Launchpad, Role::Action, false, LaunchpadAvailable()},
                {Tr(L"任务管理器", L"工作管理員", L"Task Manager"), start_menu::TaskManager},
                {L"", 0, Role::Separator},
                {Tr(L"重新启动", L"重新啟動", L"Restart"), start_menu::Restart},
                {Tr(L"关机", L"關機", L"Shut Down"), start_menu::ShutDown},
                {L"", 0, Role::Separator},
                {Tr(L"退出 Lumedesktop", L"結束 Lumedesktop", L"Quit Lumedesktop"), start_menu::Quit},
            };
        } else {
            const bool valid = target && IsWindow(target);
            entries.push_back({Tr(L"显示窗口", L"顯示視窗", L"Show Window"), 10, Role::Action, false, valid});
            entries.push_back({Tr(L"最小化", L"最小化", L"Minimize"), 11, Role::Action, false, valid});
            const auto style = valid ? GetWindowLongPtrW(target, GWL_STYLE) : 0;
            entries.push_back({IsZoomed(target) ? Tr(L"还原", L"還原", L"Restore") :
                Tr(L"最大化", L"最大化", L"Maximize"), 12, Role::Action, false, valid && (style & WS_MAXIMIZEBOX)});
            entries.push_back({L"", 0, Role::Separator});
            const auto system = valid ? GetSystemMenu(target, FALSE) : nullptr;
            const bool canClose = valid && (!system || !(GetMenuState(system, SC_CLOSE, MF_BYCOMMAND) & MF_DISABLED));
            entries.push_back({Tr(L"关闭窗口", L"關閉視窗", L"Close Window"), 13, Role::Action, false, canClose});
        }
        const auto anchor = bar.Anchor(hit);
        const POINT point{anchor.left, anchor.bottom + bar.Px(3)};
        const auto owner = bar.window;
        SetForegroundWindow(owner);
        using MenuKind = control_center::StatusStrip::MenuKind;
        const auto presented = control_center::StatusStrip::PresentMenu(owner, point, entries,
            application ? MenuKind::Standard : MenuKind::Start);
        UINT choice = presented.value_or(0);
        if (!presented && IsWindow(owner)) {
            const auto popup = CreatePopupMenu();
            if (popup) {
                for (const auto& item : entries)
                    AppendMenuW(popup, item.role == Role::Separator ? MF_SEPARATOR :
                        MF_STRING | (item.enabled ? 0 : MF_GRAYED), item.command, item.label.c_str());
                choice = TrackPopupMenuEx(popup, TPM_RETURNCMD | TPM_TOPALIGN | TPM_LEFTALIGN | TPM_RIGHTBUTTON,
                    point.x, point.y, owner, nullptr);
                DestroyMenu(popup);
            }
        }
        if (!IsWindow(owner)) return 0;
        if (target && IsWindow(target) && GetForegroundWindow() == owner) SetForegroundWindow(target);
        PostMessageW(owner, WM_NULL, 0, 0);
        for (const auto& item : entries)
            if (item.command == choice && item.enabled && item.role != Role::Separator) return choice;
        return 0;
    }
    void Status(Bar& bar, Icon icon, RECT anchor) {
        if (!options.systemEffects) return;
        if (icon == Icon::Tray) {
            if (const auto visible = control_center::VisibleTrayOverflow()) {
                control_center::CloseTrayOverflow(visible);
                trayHost = nullptr;
                return;
            }
            if (cancelTray && !cancelTray->load()) return;
            trayHost = bar.window;
            const auto cancelled = std::make_shared<std::atomic<bool>>(false);
            cancelTray = cancelled;
            std::thread([cancelled, point = POINT{anchor.left, anchor.bottom + 3}] {
                const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                control_center::OpenTrayOverflow(point, control_center::TrayPlacement::Below,
                    [cancelled] { return cancelled->load(); });
                cancelled->store(true);
                if (SUCCEEDED(apartment)) CoUninitialize();
            }).detach();
            return;
        }
        if (icon == Icon::Input) { control_center::StatusStrip::InputMenu(bar.window, anchor,target); return; }
        if (icon == Icon::Clock) { control_center::StatusStrip::ClockMenu(bar.window, anchor); return; }
        if (icon == Icon::Search) {
            for (const int key : {VK_LWIN, VK_RWIN, VK_CONTROL, VK_MENU, VK_SHIFT})
                if (GetAsyncKeyState(key) & 0x8000) { OpenSettings(bar.window, L"ms-settings:search"); return; }
            INPUT keys[4]{};
            for (auto& key : keys) key.type = INPUT_KEYBOARD;
            keys[0].ki.wVk = VK_LWIN; keys[1].ki.wVk = 'S'; keys[2].ki.wVk = 'S'; keys[3].ki.wVk = VK_LWIN;
            keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(4, keys, sizeof(INPUT));
            return;
        }
        const auto page = menu_bar_actions::ControlPage(icon);
        if (!page) return;
        if (!center) center = std::make_unique<ControlCenterWindow>();
        center->Toggle(options.instance, bar.window, anchor, ControlCenterWindow::Material::Frosted,
            dock::Edge::Top, *page, true);
        centerHost = center->IsOpen() ? bar.window : nullptr;
    }
    void Activate(Bar& bar, const Bar::Hit& hit) {
        if (menuOpen || bar.hidden || !hit.enabled) return;
        if (hit.kind == Bar::Kind::Widgets) {
            if (!preferences.widgetShortcut || !options.widgetHandler) return;
            if (center && center->IsOpen()) center->Close();
            if (widgetHost != bar.window) DismissWidgets();
            widgetHost = bar.window;
            // Transfer activation directly between owned panels. Destroying the
            // active popup first can return focus to the previous application.
            options.widgetHandler(bar.window, bar.Anchor(hit));
            DismissWallpaper();
            return;
        }
        if (hit.kind == Bar::Kind::Wallpaper) {
            if (!preferences.wallpaperShortcut || !options.wallpaperHandler) return;
            if (center && center->IsOpen()) center->Close();
            if (wallpaperHost != bar.window) DismissWallpaper();
            wallpaperHost = bar.window;
            options.wallpaperHandler(bar.window, bar.Anchor(hit));
            DismissWidgets();
            return;
        }
        DismissPanels();
        menuOpen = true;
        activeMenuBar = bar.window;
        HWND launchpadOwner = nullptr;
        if (hit.kind == Bar::Kind::Native) {
            const auto anchor = bar.Anchor(hit);
            menu_bar_native::Track(bar.window, target, hit.value,
                POINT{anchor.left, anchor.bottom + bar.Px(3)}, options.systemEffects);
        } else if (hit.kind == Bar::Kind::Lume || hit.kind == Bar::Kind::Application || hit.kind == Bar::Kind::Window) {
            const auto previous = target;
            DWORD process = 0; if (previous) GetWindowThreadProcessId(previous, &process);
            const auto owner = bar.window;
            const bool start = hit.kind == Bar::Kind::Lume;
            const UINT id = Choose(bar, hit, !start);
            if (start && id == start_menu::Launchpad) launchpadOwner = owner;
            else if (start) StartCommand(owner, id);
            else if (options.systemEffects && id >= 10 && id <= 13 && previous && IsWindow(previous)) {
                DWORD current = 0; GetWindowThreadProcessId(previous, &current);
                if (current == process) {
                    const UINT command = id == 10 ? SC_RESTORE : id == 11 ? SC_MINIMIZE :
                        id == 12 ? (IsZoomed(previous) ? SC_RESTORE : SC_MAXIMIZE) : SC_CLOSE;
                    if (id == 10 || id == 12) SetForegroundWindow(previous);
                    PostMessageW(previous, WM_SYSCOMMAND, command, 0);
                }
            }
        } else Status(bar, static_cast<Icon>(hit.value), bar.Anchor(hit));
        menuOpen = false;
        activeMenuBar = nullptr;
        if (std::exchange(deferredReflow, false)) Queue(true);
        Queue(false);
        // Opening the launchpad synchronously notifies this bar of fullscreen
        // coverage. ReadStatus must be allowed to hide it before the first frame.
        if (launchpadOwner && IsWindow(launchpadOwner) && LaunchpadAvailable()) {
            const auto monitor = MonitorFromWindow(launchpadOwner, MONITOR_DEFAULTTONEAREST);
            if (!options.openLaunchpad(monitor) && IsWindow(launchpadOwner)) {
                if (auto* actions = SystemActions())
                    actions->Prompt(launchpadOwner, Tr(L"无法打开启动台。", L"無法開啟啟動台。", L"Could not open Launchpad."),
                                    MB_OK | MB_ICONERROR);
            }
        }
    }
    static LRESULT CALLBACK HubProc(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) return DefWindowProcW(window, message, w, l);
        try {
            if (message == WM_TIMER) {
                if (w == EventTimer) { KillTimer(window, EventTimer); self->queued = false; self->ReadStatus(false); return 0; }
                if (w == AutoHidePollTimer) { self->CheckAutoHide(); return 0; }
                if (w == AutoHideAnimTimer) { self->StepAutoHide(); return 0; }
                self->ReadStatus(false); return 0;
            }
            if (message == RefreshMessage) { self->ReadStatus(true); return 0; }
            if (message == WallpaperReadyMessage) { self->FinishWallpaper(); return 0; }
            if (message == WallpaperRequestMessage) { self->wallpaperQueued = false; self->StartWallpaper(); return 0; }
            if (message == ReflowMessage) { self->reflowQueued = false; self->Reflow(); return 0; }
        } catch (...) { self->error = "menu-bar-runtime"; }
        return DefWindowProcW(window, message, w, l);
    }
    static LRESULT CALLBACK BarProc(HWND window, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE) {
            auto* bar = static_cast<Bar*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            bar->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(bar));
        }
        auto* bar = reinterpret_cast<Bar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!bar || !bar->runtime) return DefWindowProcW(window, message, w, l);
        auto* self = bar->runtime;
        try {
            bool handled = false;
            const auto result = menu_bar_native::Message(message, w, l, handled);
            if (handled) return result;
            if (message == self->taskbarCreated && self->taskbarCreated) {
                bar->registered = bar->appBarPositioned = false; self->Queue(true); return 0;
            }
            if (message == LumeMaterialStatusChangedMessage) { self->CheckMaterial(*bar); return 0; }
            switch (message) {
            case WM_TIMER:
                if (w == MaterialStartTimer) { self->CheckMaterial(*bar, true); return 0; }
                break;
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_ERASEBKGND: return 1;
            case WM_CLOSE: return 0;
            case WM_PAINT: { PAINTSTRUCT paint{}; BeginPaint(window, &paint); EndPaint(window, &paint); return 0; }
            case WM_PRINTCLIENT:
                if (w && !bar->frame.pixels.empty()) {
                    BITMAPINFO info{};
                    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    info.bmiHeader.biWidth = static_cast<LONG>(bar->frame.width);
                    info.bmiHeader.biHeight = -static_cast<LONG>(bar->frame.height);
                    info.bmiHeader.biPlanes = 1;
                    info.bmiHeader.biBitCount = 32;
                    info.bmiHeader.biCompression = BI_RGB;
                    SetDIBitsToDevice(reinterpret_cast<HDC>(w), 0, 0, bar->frame.width, bar->frame.height,
                        0, 0, 0, bar->frame.height, bar->frame.pixels.data(), &info, DIB_RGB_COLORS);
                }
                return 0;
            case lume::window_ids::MenuBarOverlayChanged:
                if (l) {
                    if (reinterpret_cast<HMONITOR>(l) == bar->monitor) self->AdvanceReturn(*bar);
                    return 0;
                }
                self->ReadStatus(false); return 0;
            case WM_NCHITTEST:
                if (bar->overlayOpacity < 255 || (self->preferences.autoHide && !bar->autoHideRevealed)) return HTTRANSPARENT;
                break;
            case WM_DISPLAYCHANGE: case WM_DPICHANGED:
                if (!self->rebuilding) self->Queue(true); return 0;
            case WM_SETTINGCHANGE:
                if (w == SPI_SETDESKWALLPAPER) self->QueueWallpaper();
                if (w == SPI_SETWORKAREA) {
                    if (!bar->positioning && !self->rebuilding) { self->Position(*bar); self->Queue(false); }
                }
                else self->Queue(false, true);
                return 0;
            case WM_THEMECHANGED: self->Queue(false, true); return 0;
            case WM_DWMCOMPOSITIONCHANGED: bar->backdropPolicy = -1; self->Queue(false, true); return 0;
            case WM_TIMECHANGE: case WM_POWERBROADCAST: self->Queue(false); return TRUE;
            case AppBarMessage:
                if (w == ABN_POSCHANGED && !bar->positioning && !self->rebuilding) self->Position(*bar);
                self->Queue(false); return 0;
            case WM_MOUSEMOVE: {
                const int hit = bar->HitAt(l);
                if (bar->hover != hit) {
                    bar->hover = hit;
                    TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, window, 0}; TrackMouseEvent(&tracking);
                    self->Paint(*bar);
                }
                return 0;
            }
            case WM_MOUSELEAVE: case WM_CANCELMODE: case WM_CAPTURECHANGED:
                if (bar->hover != -1 || bar->pressed != -1) {
                    bar->hover = bar->pressed = -1;
                    if (!bar->hidden) self->Paint(*bar);
                }
                return 0;
            case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
                bar->pressed = bar->HitAt(l);
                if (bar->pressed < 0) self->DismissPanels();
                else if (message == WM_LBUTTONDOWN) {
                    const auto selected = bar->hits[bar->pressed];
                    // Switching must survive cancellation or a layout refresh
                    // while the old popup relinquishes focus. Consume this press once.
                    if ((selected.kind == Bar::Kind::Widgets && self->wallpaperHost) ||
                        (selected.kind == Bar::Kind::Wallpaper && self->widgetHost)) {
                        bar->pressed = -1;
                        self->Activate(*bar, selected);
                    }
                }
                self->Paint(*bar); return 0;
            case WM_LBUTTONUP: case WM_RBUTTONUP: {
                const int down = std::exchange(bar->pressed, -1), hit = bar->HitAt(l);
                self->Paint(*bar);
                if (hit >= 0 && hit == down && static_cast<std::size_t>(hit) < bar->hits.size()) {
                    const auto selected = bar->hits[hit]; self->Activate(*bar, selected);
                }
                return 0;
            }
            case WM_WINDOWPOSCHANGED:
                if (const auto* position = reinterpret_cast<WINDOWPOS*>(l)) {
                    if ((self->wallpaperHost == window || self->widgetHost == window) && (position->flags & SWP_HIDEWINDOW))
                        self->DismissPanels();
                    // Explorer can put an AppBar ahead of an already tucked
                    // island. Defer correction until the Z-order change ends.
                    if ((!(position->flags & SWP_NOZORDER) || (position->flags & SWP_SHOWWINDOW)) &&
                        IsWindowVisible(window)) {
                        RECT bounds{};
                        if (GetWindowRect(window, &bounds))
                            EnumThreadWindows(GetCurrentThreadId(), [](HWND candidate, LPARAM data) -> BOOL {
                                RECT rect{}, overlap{};
                                if (lume::window_ids::IsClass(candidate, lume::window_ids::IslandClass) &&
                                    IsWindowVisible(candidate) && GetWindowRect(candidate, &rect) &&
                                    IntersectRect(&overlap, &rect, reinterpret_cast<const RECT*>(data)))
                                    PostMessageW(candidate, lume::window_ids::MenuBarStackChanged, 0, 0);
                                return TRUE;
                            }, reinterpret_cast<LPARAM>(&bounds));
                    }
                    if (!(position->flags & SWP_NOMOVE) && bar->registered && !bar->positioning) {
                        APPBARDATA app{sizeof(app)}; app.hWnd = window; SHAppBarMessage(ABM_WINDOWPOSCHANGED, &app);
                    }
                }
                break;
            case WM_DESTROY:
                if (self->wallpaperHost == window || self->widgetHost == window) self->DismissPanels();
                break;
            case WM_NCDESTROY: bar->window = nullptr; SetWindowLongPtrW(window, GWLP_USERDATA, 0); break;
            }
        } catch (...) { self->menuOpen = false; self->error = "menu-bar-runtime"; }
        return DefWindowProcW(window, message, w, l);
    }
};

MenuBarRuntime::MenuBarRuntime() : impl_(std::make_unique<Impl>()) {}
MenuBarRuntime::~MenuBarRuntime() { Shutdown(); }
bool MenuBarRuntime::Initialize(Options options, const menu_bar::Preferences& preferences, std::string_view language) {
    impl_->Stop();
    impl_->options = std::move(options);
    impl_->language = language == "en" ? "en" : language == "zh-TW" ? "zh-TW" : "zh-CN";
    impl_->preferences = preferences;
    impl_->error.clear();
    if (!menu_bar::Valid(preferences.material)) { impl_->error = "menu-bar-material"; return false; }
    try { return impl_->Start(); }
    catch (...) { impl_->Stop(); impl_->error = "menu-bar-runtime"; return false; }
}
bool MenuBarRuntime::Apply(const menu_bar::Preferences& preferences) {
    if (!menu_bar::Valid(preferences.material)) return false;
    if (impl_->preferences == preferences && (!preferences.enabled || Running())) return true;
    const auto previous = impl_->preferences;
    auto geometry = preferences;
    geometry.material = previous.material;
    geometry.wallpaperShortcut = previous.wallpaperShortcut;
    geometry.widgetShortcut = previous.widgetShortcut;
    if (geometry == previous && impl_->error.empty() && (!preferences.enabled || Running())) {
        const auto invalidate = [&] {
            for (auto& bar : impl_->bars) {
                if (preferences.wallpaperShortcut != previous.wallpaperShortcut || preferences.widgetShortcut != previous.widgetShortcut) {
                    bar->hover = bar->pressed = -1;
                    bar->repaint = true;
                }
                if (preferences.material == previous.material) continue;
                bar->appearanceDirty = bar->repaint = true;
                bar->backdropPolicy = -1;
                bar->materialFallback = false;
            }
        };
        if (!preferences.wallpaperShortcut && previous.wallpaperShortcut) impl_->DismissWallpaper();
        if (!preferences.widgetShortcut && previous.widgetShortcut) impl_->DismissWidgets();
        impl_->preferences = preferences;
        invalidate();
        try { impl_->ReadStatus(true); }
        catch (...) { impl_->error = "menu-bar-runtime"; }
        if (impl_->error.empty()) return true;
        const auto failure = impl_->error;
        impl_->preferences = previous;
        invalidate();
        impl_->error.clear();
        try { impl_->ReadStatus(true); }
        catch (...) { impl_->error = "menu-bar-runtime"; }
        impl_->error = failure;
        return false;
    }
    impl_->Stop();
    impl_->preferences = preferences;
    impl_->error.clear();
    bool ok = false;
    try { ok = impl_->Start(); } catch (...) { impl_->error = "menu-bar-runtime"; }
    if (ok) return true;
    const auto error = impl_->error;
    impl_->Stop(); impl_->preferences = previous; impl_->error.clear();
    try { impl_->Start(); } catch (...) { impl_->Stop(); }
    impl_->error = error.empty() ? "menu-bar-runtime" : error;
    return false;
}
void MenuBarRuntime::SetLanguage(std::string_view language) {
    impl_->language = language == "en" ? "en" : language == "zh-TW" ? "zh-TW" : "zh-CN";
    ControlCenterWindow::SetLanguage(impl_->language);
    if (impl_->center) impl_->center->RefreshLanguage();
    if (impl_->hub) { impl_->appName.clear(); impl_->ReadStatus(true); }
}
void MenuBarRuntime::SetWallpaperHandler(std::function<void(HWND, RECT)> handler) {
    impl_->DismissWallpaper();
    impl_->options.wallpaperHandler = std::move(handler);
    if (impl_->hub) impl_->ReadStatus(true);
}
void MenuBarRuntime::SetWidgetHandler(std::function<void(HWND, RECT)> handler) {
    impl_->DismissWidgets();
    impl_->options.widgetHandler = std::move(handler);
    if (impl_->hub) impl_->ReadStatus(true);
}
void MenuBarRuntime::SetLaunchpadHandler(std::function<bool()> available, std::function<bool(HMONITOR)> open) {
    impl_->options.launchpadAvailable = std::move(available);
    impl_->options.openLaunchpad = std::move(open);
}
void MenuBarRuntime::Shutdown() { if (impl_) { impl_->Stop(); impl_->preferences.enabled = false; } }
bool MenuBarRuntime::Running() const { return impl_->preferences.enabled && !impl_->bars.empty(); }
std::string MenuBarRuntime::Error() const { return impl_->error; }
std::vector<HWND> MenuBarRuntime::Handles() const {
    std::vector<HWND> result;
    for (const auto& bar : impl_->bars) if (bar->window) result.push_back(bar->window);
    return result;
}
void MenuBarRuntime::Refresh() {
    if (!impl_->hub) return;
    if (impl_->preferences.autoHide) impl_->CheckAutoHide();
    impl_->ReadStatus(true);
}
MenuBarRuntime::Diagnostics MenuBarRuntime::Inspect() const {
    Diagnostics result;
    for (const auto& bar : impl_->bars) {
        if (bar->window) ++result.bars;
        if (bar->registered) ++result.registeredAppBars;
        if (bar->backdrop.requestAccepted) ++result.nativeBackdropAccepted;
        if (bar->backdrop.readbackMatched) ++result.nativeBackdropReadback;
        if (bar->backdrop.readableFallback) ++result.tintFallbacks;
        if (bar->backdrop.widgetMaterial) ++result.materialLeases;
        if (bar->backdrop.materialReady) ++result.materialsReady;
        if (bar->backdrop.materialFailed) ++result.materialFailures;
    }
    result.foregroundHooks = impl_->foregroundHook ? 1 : 0;
    result.objectHooks = impl_->objectHook ? 1 : 0;
    result.statusTimer = impl_->statusTimerActive ? 1 : 0;
    result.eventTimer = impl_->queued ? 1 : 0;
    result.autoHideTimer = impl_->autoHidePollActive ? 1 : 0;
    result.paintCount = impl_->paintCount;
    result.wallpaperSampler = impl_->wallpaperWork && !impl_->wallpaperWork->done.load() ? 1 : 0;
    for (const auto& bar : impl_->bars) result.wallpaperSamples += bar->wallpaperColors.size();
    return result;
}
std::vector<MenuBarRuntime::BackdropStatus> MenuBarRuntime::Backdrops() const {
    std::vector<BackdropStatus> result;
    for (const auto& bar : impl_->bars) if (bar->window) {
        auto backdrop = bar->backdrop;
        if (backdrop.widgetMaterial) {
            const auto status = bar->material.Status();
            backdrop.materialReady = status.frameReady && status.frames;
            backdrop.materialFrames = status.frames;
            backdrop.materialSources = status.sources;
            backdrop.materialSurfacePixels = status.surfacePixels;
            backdrop.materialFailed = status.failed != 0;
            backdrop.materialError = status.lastError;
        }
        result.push_back(backdrop);
    }
    return result;
}
std::vector<MenuBarRuntime::StatusItem> MenuBarRuntime::StatusItems(HWND window) const {
    std::vector<StatusItem> result;
    for (const auto& bar : impl_->bars) if (bar->window == window)
        for (const auto& hit : bar->hits) if (hit.kind == Impl::Bar::Kind::Status)
            result.push_back({hit.value, bar->Anchor(hit)});
    return result;
}
RECT MenuBarRuntime::WallpaperAnchor(HWND window) const {
    if (!impl_->preferences.wallpaperShortcut) return {};
    for (const auto& bar : impl_->bars) if (bar->window == window && !bar->hidden)
        for (const auto& hit : bar->hits) if (hit.kind == Impl::Bar::Kind::Wallpaper)
            return bar->Anchor(hit);
    return {};
}
RECT MenuBarRuntime::WidgetAnchor(HWND window) const {
    if (!impl_->preferences.widgetShortcut) return {};
    for (const auto& bar : impl_->bars) if (bar->window == window && !bar->hidden)
        for (const auto& hit : bar->hits) if (hit.kind == Impl::Bar::Kind::Widgets) return bar->Anchor(hit);
    return {};
}
bool MenuBarRuntime::CaptureFrame(HWND window, WidgetBitmap& frame) const {
    for (const auto& bar : impl_->bars) {
        if (bar->window != window || bar->frame.pixels.empty()) continue;
        frame = bar->frame;
        return true;
    }
    frame = {};
    return false;
}
}
