#include "apps/settings-shell/dock/dock_page.h"

#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include <algorithm>
#include <cmath>

namespace lume::remake {
namespace {
using labels::Text;
using Preferences = dock::Preferences;
constexpr Text Dock{L"Dock 栏美化", L"Dock 列美化", L"Dock"};
constexpr Text Description{
    L"在桌面显示常用应用、运行窗口和启动台。关闭设置后继续运行。",
    L"在桌面顯示常用應用程式、執行中視窗和啟動台。關閉設定後繼續執行。",
    L"Keep favorite apps, running windows and the launchpad on your desktop."};
constexpr Text Appearance{L"外观", L"外觀", L"Appearance"};
constexpr Text Material{L"材质", L"材質", L"Material"};
constexpr Text Liquid{L"液态玻璃", L"液態玻璃", L"Liquid glass"};
constexpr Text Frosted{L"磨砂玻璃", L"磨砂玻璃", L"Frosted glass"};
constexpr Text Acrylic{L"亚克力", L"壓克力", L"Acrylic"};
constexpr Text None{L"无", L"無", L"None"};
constexpr Text Corner{L"圆角", L"圓角", L"Corner radius"};
constexpr Text IconSize{L"图标大小", L"圖示大小", L"Icon size"};
constexpr Text IconSpacing{L"图标间距", L"圖示間距", L"Icon spacing"};
constexpr Text Position{L"位置与显示器", L"位置與顯示器", L"Position and displays"};
constexpr Text Edge{L"Dock 栏位置", L"Dock 列位置", L"Dock edge"};
constexpr Text Top{L"顶部", L"頂部", L"Top"};
constexpr Text EdgeBottom{L"底部", L"底部", L"Bottom"};
constexpr Text Left{L"左侧", L"左側", L"Left"};
constexpr Text Right{L"右侧", L"右側", L"Right"};
constexpr Text Alignment{L"对齐方式", L"對齊方式", L"Alignment"};
constexpr Text Center{L"居中", L"置中", L"Center"};
constexpr Text Offset{L"向中间偏移", L"向中間偏移", L"Offset toward center"};
constexpr Text Distance{L"距屏幕边缘", L"距螢幕邊緣", L"Distance from edge"};
constexpr Text Display{L"显示器", L"顯示器", L"Display"};
constexpr Text Primary{L"主显示器", L"主顯示器", L"Main display"};
constexpr Text All{L"所有显示器", L"所有顯示器", L"All displays"};
constexpr Text Offline{L"未连接（暂用主显示器）", L"未連接（暫用主顯示器）", L"Offline (using main display)"};
constexpr Text Reflection{L"图标倒影", L"圖示倒影", L"Icon reflection"};
constexpr Text ReflectionRatio{L"倒影比例", L"倒影比例", L"Reflection ratio"};
constexpr Text Transparency{L"倒影透明度", L"倒影透明度", L"Reflection transparency"};
constexpr Text Animation{L"动画", L"動畫", L"Animation"};
constexpr Text Genie{L"启用神灯动画", L"啟用神燈動畫", L"Enable Genie animation"};
constexpr Text Duration{L"动画时长", L"動畫時間", L"Animation duration"};
constexpr Text Restore{L"还原与最大化动画", L"還原與最大化動畫", L"Restore and maximize"};
constexpr Text Launch{L"应用打开动画", L"應用程式開啟動畫", L"App opening"};
constexpr Text Close{L"窗口关闭动画", L"視窗關閉動畫", L"Window closing"};
constexpr Text Launchpad{L"启动台", L"啟動台", L"Launchpad"};
constexpr Text LaunchpadEnabled{L"启用启动台", L"啟用啟動台", L"Enable launchpad"};
constexpr Text LaunchpadStyle{L"启动台样式", L"啟動台樣式", L"Launchpad style"};
constexpr Text LaunchpadClassic{L"旧版悬浮面板", L"舊版懸浮面板", L"Classic floating panel"};
constexpr Text LaunchpadFullscreen{L"新版全屏", L"新版全螢幕", L"Fullscreen"};
constexpr Text LaunchpadSize{L"启动台大小", L"啟動台大小", L"Launchpad size"};
constexpr Text LaunchpadIcons{L"启动台图标大小", L"啟動台圖示大小", L"Launchpad icon size"};
constexpr Text OpenLaunchpad{L"打开启动台", L"開啟啟動台", L"Open launchpad"};
constexpr Text Visibility{L"显示内容", L"顯示內容", L"Visible items"};
constexpr Text Start{L"开始菜单", L"開始功能表", L"Start menu"};
constexpr Text Running{L"运行区", L"執行中應用程式", L"Running apps"};
constexpr Text RunningStyle{L"运行区显示方式", L"執行區顯示方式", L"Running app display"};
constexpr Text Icons{L"图标", L"圖示", L"Icons"};
constexpr Text Previews{L"窗口预览", L"視窗預覽", L"Window previews"};
constexpr Text ControlCenter{L"控制中心", L"控制中心", L"Control center"};
constexpr Text StatusIcons{L"桌面右上角状态图标", L"桌面右上角狀態圖示", L"Status icons at top right"};
constexpr Text NotificationArea{L"系统托盘", L"系統匣", L"System tray"};
constexpr Text Summon{L"Dock 栏唤出", L"喚出 Dock 列", L"Summon Dock"};
constexpr Text SummonEnabled{L"启用唤出", L"啟用喚出", L"Enable summon"};
constexpr Text SummonMode{L"唤出方式", L"喚出方式", L"Summon using"};
constexpr Text Shortcut{L"快捷键", L"快速鍵", L"Shortcut"};
constexpr Text ScreenEdge{L"触碰屏幕边缘", L"移至螢幕邊緣", L"Touch the screen edge"};
constexpr Text Record{L"设置快捷键…", L"設定快速鍵…", L"Record shortcut…"};
constexpr Text Clear{L"清除快捷键", L"清除快速鍵", L"Clear shortcut"};
constexpr Text Press{L"按下组合键，Esc 取消", L"按下組合鍵，Esc 取消", L"Press a shortcut, Esc to cancel"};
constexpr Text UnavailableShortcut{L"此组合键不可用", L"此組合鍵無法使用", L"This shortcut is unavailable"};
constexpr Text ShortcutConflict{
    L"快捷键已被占用，请换一组。",
    L"快速鍵已被佔用，請選擇其他組合。",
    L"This shortcut is in use. Choose another."};
constexpr Text LoadError{
    L"Dock 配置读取失败，尚未覆盖原文件。",
    L"無法讀取 Dock 設定，原始檔案尚未覆寫。",
    L"Could not read Dock settings. Existing files have been preserved."};
constexpr Text RuntimeError{
    L"Dock 启动失败，请重新启用。",
    L"Dock 啟動失敗，請重新啟用。",
    L"Could not start the Dock. Try enabling it again."};
constexpr Text ScreenError{
    L"所选显示器已断开，请重新选择。",
    L"所選顯示器已中斷連線，請重新選擇。",
    L"The selected display is disconnected. Choose another."};
constexpr Text RollbackError{
    L"Dock 恢复失败，请重新启用。",
    L"Dock 還原失敗，請重新啟用。",
    L"Could not restore the Dock. Enable it again."};

std::wstring Percent(int value) { return std::to_wstring(value) + L"%"; }
std::wstring Pixels(int value) { return std::to_wstring(value) + L" DIP"; }
std::wstring Milliseconds(int value) { return std::to_wstring(value) + L" ms"; }

// Copy only fields exposed in one section. ResetLook also moves the Lume
// icon and changes other sections, so it cannot serve as a section reset.
template<class... Fields>
bool ResetFields(Preferences& next, Fields... fields) {
    const auto& defaults = DockController::Defaults();
    if (((next.*fields == defaults.*fields) && ...)) return false;
    ((next.*fields = defaults.*fields), ...);
    return true;
}
}

bool DockPage::Save(const Preferences& next) {
    const bool ok = dock_.Apply(next);
    RebuildAfterCommit();
    return ok;
}

void DockPage::StopCapture() {
    if (capturing_) dock_.SetSummonCapturing(false);
    capturing_ = false;
    invalidShortcut_ = false;
}

void DockPage::Cancel(HWND hwnd) {
    StopCapture();
    SettingsPage::Cancel(hwnd);
}

bool DockPage::Click(HWND hwnd, PageBounds bounds, float x, float y) {
    if (capturing_) {
        StopCapture();
        Refresh(language_);
    }
    return SettingsPage::Click(hwnd, bounds, x, y);
}

bool DockPage::Key(HWND hwnd, PageBounds bounds, WPARAM key, float& scroll) {
    if (!capturing_) return SettingsPage::Key(hwnd, bounds, key, scroll);
    if (key == VK_ESCAPE) {
        StopCapture();
        Refresh(language_);
        return true;
    }
    if (key == VK_CONTROL || key == VK_SHIFT || key == VK_MENU ||
        key == VK_LWIN || key == VK_RWIN || key == VK_LCONTROL ||
        key == VK_RCONTROL || key == VK_LSHIFT || key == VK_RSHIFT ||
        key == VK_LMENU || key == VK_RMENU) return true;
    const unsigned modifiers = (GetKeyState(VK_MENU) < 0 ? 1u : 0u) |
        (GetKeyState(VK_CONTROL) < 0 ? 2u : 0u) | (GetKeyState(VK_SHIFT) < 0 ? 4u : 0u) |
        (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0 ? 8u : 0u);
    const auto code = modifiers * 256 + static_cast<unsigned>(key);
    if (!code || !dock::ValidSummonShortcut(code)) {
        invalidShortcut_ = true;
        return true;
    }
    auto next = dock_.Snapshot();
    next.summonShortcutCode = code;
    const bool ok = dock_.Apply(next);
    StopCapture();
    Refresh(language_);
    SetError(!ok);
    return true;
}

labels::Text DockPage::Error() const {
    if (invalidShortcut_) return UnavailableShortcut;
    const auto& error = dock_.Error();
    if (error == "load") return LoadError;
    if (error == "runtime") return RuntimeError;
    if (error == "rollback") return RollbackError;
    if (error == "screen") return ScreenError;
    if (!error.empty()) return labels::SettingsSaveFailed;
    const auto& prefs = dock_.Snapshot();
    if (!section_ && !capturing_ && prefs.enabled && prefs.summonEnabled &&
        prefs.summonMode == dock::SummonMode::Shortcut && prefs.summonShortcutCode &&
        !dock_.SummonHotkeyRegistered()) return ShortcutConflict;
    return rows_.Error();
}

std::wstring DockPage::ShortcutName(unsigned code) const {
    if (!code) return None.For(language_);
    const auto modifiers = code / 256;
    std::wstring name;
    if (modifiers & 2) name += L"Ctrl + ";
    if (modifiers & 1) name += L"Alt + ";
    if (modifiers & 4) name += L"Shift + ";
    if (modifiers & 8) name += L"Win + ";
    const auto key = code % 256;
    auto scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    if (key == VK_INSERT || key == VK_DELETE || key == VK_HOME || key == VK_END ||
        key == VK_PRIOR || key == VK_NEXT || (key >= VK_LEFT && key <= VK_DOWN))
        scan |= 0x100;
    wchar_t keyName[80]{};
    if (GetKeyNameTextW(static_cast<LONG>(scan << 16), keyName, 80)) name += keyName;
    else name += std::to_wstring(key);
    return name;
}

void DockPage::Build() {
    const auto tr = [this](Text text) { return text.For(language_); };
    if (!section_) {
        rows_.Group(Dock, [this] {
            StopCapture();
            RebuildAfterCommit();
            return dock_.SetEnabled(DockController::Defaults().enabled);
        });
        rows_.Switch(Dock, dock_.Enabled(), [this](int on) {
            StopCapture();
            RebuildAfterCommit();
            return dock_.SetEnabled(on != 0);
        }, Description, true);
    }
    if (!dock_.Enabled() && !guidePreview_) return;

    const auto edit = [this](auto assign) {
        return [this, assign](int value) {
            auto next = dock_.Snapshot();
            assign(next, value);
            return Save(next);
        };
    };
    const auto reset = [this](auto... fields) {
        return [this, fields...] {
            auto next = dock_.Snapshot();
            return !ResetFields(next, fields...) || dock_.Apply(next);
        };
    };
    const auto flag = [&](Text label, bool Preferences::*field) {
        rows_.Switch(label, dock_.Snapshot().*field,
            edit([field](Preferences& next, int on) { next.*field = on != 0; }));
    };
    const auto slider = [&](Text label, int Preferences::*field, int low, int high,
                            SettingsRows::Readout readout, int step = 1) {
        rows_.Slider(label, labels::Empty, labels::Empty, low, high, step,
            dock_.Snapshot().*field, edit([field](Preferences& next, int value) {
                next.*field = value;
            }), readout);
    };
    const auto& p = dock_.Snapshot();
    const auto animation = [&] {
        rows_.Group(Animation, reset(&Preferences::animation, &Preferences::animationDuration,
            &Preferences::animateRestore, &Preferences::animateLaunch, &Preferences::animateClose));
        flag(Genie, &Preferences::animation);
        if (p.animation) {
            slider(Duration, &Preferences::animationDuration, 50, 2000, Milliseconds, 50);
            flag(Restore, &Preferences::animateRestore);
            flag(Launch, &Preferences::animateLaunch);
            flag(Close, &Preferences::animateClose);
        }
    };
    if (section_ == shell::DockSettingsSection::Animation) return animation();

    rows_.Group(Appearance, [this] {
        const auto previous = dock_.Snapshot();
        auto next = previous;
        const bool changed = ResetFields(next, &Preferences::transparent, &Preferences::acrylic,
            &Preferences::frosted, &Preferences::iconScale, &Preferences::iconSpacing,
            &Preferences::reflection, &Preferences::reflectionRatio, &Preferences::reflectionTransparency);
        if (changed && !dock_.Apply(next)) return false;
        // The corner override lives in the shared material profile. Leave
        // that file untouched when the Dock already uses its natural radius.
        constexpr auto scope = platform::windows::glass_scope::Dock;
        if (materials_.CornerRadius(scope, -1.f) < 0.f || materials_.SaveCornerRadius(scope, std::nullopt))
            return true;
        if (changed) dock_.Apply(previous);
        return false;
    });
    rows_.Choice(Material, {tr(Liquid), tr(Frosted), tr(Acrylic), tr(None)},
        p.transparent ? 3 : p.acrylic ? 2 : p.frosted ? 1 : 0,
        edit([](Preferences& next, int choice) {
            next.transparent = choice == 3;
            next.acrylic = choice == 2;
            next.frosted = choice == 1;
        }));
    namespace corner = platform::windows::widget_corner;
    constexpr auto scope = platform::windows::glass_scope::Dock;
    rows_.Slider(Corner, labels::Empty, labels::Empty, static_cast<int>(corner::Minimum),
        static_cast<int>(corner::Maximum), 1,
        static_cast<int>(std::lround(materials_.CornerRadius(scope,
            platform::windows::DockWindow::CornerRadius))),
        [this](int value) {
            return materials_.SaveCornerRadius(platform::windows::glass_scope::Dock,
                static_cast<float>(value));
        }, Pixels);
    slider(IconSize, &Preferences::iconScale, 50, 120, Percent);
    slider(IconSpacing, &Preferences::iconSpacing, 4, 24, Pixels);
    flag(Reflection, &Preferences::reflection);
    if (p.reflection) {
        slider(ReflectionRatio, &Preferences::reflectionRatio, 0, 100, Percent);
        slider(Transparency, &Preferences::reflectionTransparency, 0, 100, Percent);
    }
    if (section_ == shell::DockSettingsSection::Appearance) return;

    rows_.Group(Position, reset(&Preferences::edge, &Preferences::position, &Preferences::positionMode, &Preferences::positionOffset,
        &Preferences::bottomOffset, &Preferences::screen, &Preferences::screenIdentity));
    rows_.Choice(Edge, {tr(EdgeBottom), tr(Top), tr(Left), tr(Right)}, static_cast<int>(p.edge),
        edit([](Preferences& next, int choice) { next.edge = static_cast<dock::Edge>(choice); }));
    rows_.Choice(Alignment, {tr(Center), tr(dock::Vertical(p.edge) ? Top : Left),
        tr(dock::Vertical(p.edge) ? EdgeBottom : Right)}, p.positionMode,
        edit([](Preferences& next, int choice) { next.positionMode = choice; }));
    if (p.positionMode != dock::PositionCenter)
        slider(Offset, &Preferences::positionOffset, 0, 50, Percent);
    slider(Distance, &Preferences::bottomOffset, 0, 160, Pixels);
    const auto& monitors = dock_.Monitors();
    std::vector<std::wstring> names{tr(Primary), tr(All)};
    for (std::size_t i = 0; i < monitors.size(); ++i) {
        const auto& monitor = monitors[i];
        names.push_back(std::to_wstring(i + 1) + L" · " +
            (monitor.friendlyName.empty() ? monitor.device : monitor.friendlyName));
    }
    const int connected = platform::windows::DisplayMonitorSelection(monitors, p.screen,
        platform::windows::OrganizerWide(p.screenIdentity));
    int selected = p.screen <= 0 ? p.screen + 1 : connected + 1;
    if (p.screen > 0 && !connected) {
        selected = static_cast<int>(names.size());
        names.emplace_back(tr(Offline));
    }
    rows_.Choice(Display, std::move(names), selected, [this](int choice) {
        const auto& screens = dock_.Monitors();
        if (choice > static_cast<int>(screens.size()) + 1) return true;
        auto next = dock_.Snapshot();
        next.screen = choice - 1;
        next.screenIdentity = choice < 2 ? "" :
            platform::windows::OrganizerUtf8(platform::windows::DisplayMonitorIdentity(screens[choice - 2]));
        return Save(next);
    });

    animation();
    rows_.Group(Launchpad, reset(&Preferences::launchpadEnabled, &Preferences::launchpadMaximized,
        &Preferences::launchpadScale, &Preferences::launchpadIconScale,
        &Preferences::launchpadWidth, &Preferences::launchpadHeight,
        &Preferences::launchpadCustomPosition, &Preferences::launchpadX, &Preferences::launchpadY));
    flag(LaunchpadEnabled, &Preferences::launchpadEnabled);
    if (p.launchpadEnabled) {
        rows_.Choice(LaunchpadStyle, {tr(LaunchpadClassic), tr(LaunchpadFullscreen)},
            p.launchpadMaximized ? 1 : 0,
            edit([](Preferences& next, int choice) { next.launchpadMaximized = choice == 1; }));
        if (!p.launchpadMaximized)
            rows_.Slider(LaunchpadSize, labels::Empty, labels::Empty,
                dock::MinLaunchpadScale, dock::MaxLaunchpadScale, 1, p.launchpadScale,
                edit([](Preferences& next, int value) {
                    next.launchpadScale = value;
                    next.launchpadWidth = 0;
                    next.launchpadHeight = 0;
                }), Percent);
        slider(LaunchpadIcons, &Preferences::launchpadIconScale,
            dock::MinLaunchpadIconScale, dock::MaxLaunchpadIconScale, Percent);
        rows_.Action(OpenLaunchpad, [this](int) { return dock_.ToggleLaunchpad(); });
    }
    rows_.Group(Visibility, reset(&Preferences::showStartMenu, &Preferences::showRunning,
        &Preferences::runningPreview, &Preferences::controlCenter, &Preferences::showNotificationArea,
        &Preferences::statusIcons));
    flag(Start, &Preferences::showStartMenu);
    flag(Running, &Preferences::showRunning);
    if (p.showRunning) rows_.Choice(RunningStyle, {tr(Icons), tr(Previews)}, p.runningPreview ? 1 : 0,
        edit([](Preferences& next, int choice) { next.runningPreview = choice == 1; }));
    flag(ControlCenter, &Preferences::controlCenter);
    flag(NotificationArea, &Preferences::showNotificationArea);
    flag(StatusIcons, &Preferences::statusIcons);

    rows_.Group(Summon, reset(&Preferences::summonEnabled, &Preferences::summonMode,
        &Preferences::summonShortcutCode));
    flag(SummonEnabled, &Preferences::summonEnabled);
    if (p.summonEnabled) {
        rows_.Choice(SummonMode, {tr(Shortcut), tr(ScreenEdge)},
            p.summonMode == dock::SummonMode::Edge ? 1 : 0,
            edit([](Preferences& next, int choice) {
                next.summonMode = choice == 1 ? dock::SummonMode::Edge : dock::SummonMode::Shortcut;
            }));
        if (p.summonMode == dock::SummonMode::Shortcut)
            rows_.Choice(Shortcut, {capturing_ ? tr(Press) : ShortcutName(p.summonShortcutCode), tr(Record), tr(Clear)},
                0, [this](int choice) {
                    if (choice == 1) {
                        capturing_ = true;
                        invalidShortcut_ = false;
                        dock_.SetSummonCapturing(true);
                        RebuildAfterCommit();
                        return true;
                    }
                    if (choice == 2) {
                        auto next = dock_.Snapshot();
                        next.summonShortcutCode = 0;
                        return Save(next);
                    }
                    return true;
                });
    }
}

} // namespace lume::remake
