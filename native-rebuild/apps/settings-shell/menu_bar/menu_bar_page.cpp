#include "apps/settings-shell/menu_bar/menu_bar_page.h"

namespace lume::remake {
labels::Text MenuBarPage::Error() const {
    const auto error = controller_.Error();
    if (error == "preferences-load") return {
        L"无法读取菜单栏设置，原文件已保留。请重试。", L"無法讀取選單列設定，原檔案已保留。請重試。",
        L"Could not read settings. File kept. Please retry."};
    if (error == "preferences-conflict") return {
        L"菜单栏设置已变更，请重新载入并重试。", L"選單列設定已變更，請重新載入並重試。",
        L"Settings changed elsewhere. Reload and retry."};
    if (error == "preferences-save") return {
        L"菜单栏设置保存失败，已恢复原状态。请重试。", L"選單列設定儲存失敗，已還原原本狀態。請重試。",
        L"Save failed. Previous state restored. Please retry."};
    if (error == "runtime-rollback") return {
        L"菜单栏状态未能恢复，已停止显示。请重试。", L"選單列狀態無法還原，已停止顯示。請重試。",
        L"Restore failed. Menu bar stopped. Please retry."};
    if (!error.empty()) return {
        L"菜单栏未能正常运行，请重试。", L"選單列無法正常執行，請重試。",
        L"Menu bar could not start. Please retry."};
    return SettingsPage::Error();
}
void MenuBarPage::Build() {
    const auto p = controller_.Preferences();
    const auto commit = [this](auto setter, int value) {
        const bool ok = (controller_.*setter)(value != 0);
        RebuildAfterCommit();
        return ok;
    };
    rows_.Group({L"顶部菜单栏", L"頂部選單列", L"Menu bar"}, [this] {
        const bool ok = controller_.SetEnabled(menu_bar::Preferences{}.enabled);
        RebuildAfterCommit();
        return ok;
    });
    rows_.Switch({L"显示顶部菜单栏", L"顯示頂部選單列", L"Show menu bar"}, p.enabled,
        [commit](int value) { return commit(&MenuBarController::SetEnabled, value); });
    rows_.Group({L"材质", L"材質", L"Material"}, [this] {
        const bool ok = controller_.SetMaterial(menu_bar::Preferences{}.material);
        RebuildAfterCommit();
        return ok;
    });
    const labels::Text automatic{L"普通", L"普通", L"Normal"};
    const labels::Text transparent{L"透明", L"透明", L"Transparent"};
    const labels::Text frosted{L"磨砂", L"磨砂", L"Frosted"};
    const labels::Text liquid{L"液态玻璃", L"液態玻璃", L"Liquid glass"};
    rows_.Choice({L"菜单栏材质", L"選單列材質", L"Menu bar material"},
        {automatic.For(language_), transparent.For(language_), frosted.For(language_), liquid.For(language_)},
        static_cast<int>(p.material), [this](int value) {
            const bool ok = controller_.SetMaterial(value == 1 ? menu_bar::Material::Transparent :
                value == 2 ? menu_bar::Material::Frosted :
                value == 3 ? menu_bar::Material::Liquid : menu_bar::Material::Automatic);
            RebuildAfterCommit();
            return ok;
        });
    rows_.Group({L"快捷入口", L"快速入口", L"Quick access"}, [this] {
        auto p = controller_.Preferences();
        p.wallpaperShortcut = menu_bar::Preferences{}.wallpaperShortcut;
        p.widgetShortcut = menu_bar::Preferences{}.widgetShortcut;
        const bool ok = controller_.Apply(p);
        RebuildAfterCommit();
        return ok;
    });
    rows_.Switch(labels::Wallpaper, p.wallpaperShortcut,
        [commit](int value) { return commit(&MenuBarController::SetWallpaperShortcut, value); });
    rows_.Switch({L"组件", L"元件", L"Widgets"}, p.widgetShortcut,
        [commit](int value) { return commit(&MenuBarController::SetWidgetShortcut, value); });
    rows_.Group({L"应用菜单", L"應用程式選單", L"Application menus"}, [this] {
        const bool ok = controller_.SetApplicationMenus(menu_bar::Preferences{}.applicationMenus);
        RebuildAfterCommit();
        return ok;
    });
    rows_.Switch({L"显示当前应用的菜单", L"顯示目前應用程式的選單", L"Show active application menus"}, p.applicationMenus,
        [commit](int value) { return commit(&MenuBarController::SetApplicationMenus, value); });
    rows_.Group({L"显示器", L"顯示器", L"Displays"}, [this] {
        const bool ok = controller_.SetAllDisplays(menu_bar::Preferences{}.allDisplays);
        RebuildAfterCommit();
        return ok;
    });
    const labels::Text primary{L"主显示器", L"主要顯示器", L"Main display"};
    const labels::Text all{L"所有显示器", L"所有顯示器", L"All displays"};
    rows_.Choice({L"显示范围", L"顯示範圍", L"Show on"}, {primary.For(language_), all.For(language_)},
        p.allDisplays ? 1 : 0, [this](int value) {
            const bool ok = controller_.SetAllDisplays(value != 0);
            RebuildAfterCommit();
            return ok;
        });
    rows_.Group({L"显示行为", L"顯示行為", L"Display behavior"}, [this] {
        auto next = controller_.Preferences();
        next.autoHide = menu_bar::Preferences{}.autoHide;
        next.reserveWorkArea = menu_bar::Preferences{}.reserveWorkArea;
        next.hideFullscreen = menu_bar::Preferences{}.hideFullscreen;
        const bool ok = controller_.Apply(next);
        RebuildAfterCommit();
        return ok;
    });
    rows_.Switch({L"自动隐藏顶部菜单栏", L"自動隱藏頂部選單列", L"Automatically hide menu bar"}, p.autoHide,
        [commit](int value) { return commit(&MenuBarController::SetAutoHide, value); });
    rows_.Switch({L"全屏时自动隐藏", L"全螢幕時自動隱藏", L"Hide during fullscreen"}, p.hideFullscreen,
        [commit](int value) { return commit(&MenuBarController::SetHideFullscreen, value); });
    if (!p.autoHide) {
        rows_.Switch({L"为菜单栏保留顶部空间", L"為選單列保留頂部空間", L"Reserve space at the top"}, p.reserveWorkArea,
            [commit](int value) { return commit(&MenuBarController::SetReserveWorkArea, value); });
    }
    if (!controller_.Error().empty()) {
        rows_.Group({L"恢复", L"恢復", L"Recovery"});
        rows_.Action({L"重新载入并重试", L"重新載入並重試", L"Reload and retry"}, [this](int) {
            const bool ok = controller_.Retry();
            RebuildAfterCommit();
            return ok;
        });
    }
}
}
