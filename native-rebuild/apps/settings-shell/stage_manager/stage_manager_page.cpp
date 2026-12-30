#include "apps/settings-shell/stage_manager/stage_manager_page.h"
#include <algorithm>
#include <cstring>

namespace lume::remake {
namespace {
using labels::Text;
namespace sm = lume::stage_manager;

std::wstring WideAsciiOrUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return std::wstring(s.begin(), s.end());
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

Text PreviewStatusNote(const char* status) {
    if (!status) return labels::Empty;
    if (std::strcmp(status, "active") == 0)
        return {L"实时预览已启用（WGC 零拷贝）。", L"即時預覽已啟用（WGC 零拷貝）。", L"Live preview active (WGC zero-copy)."};
    if (std::strcmp(status, "unsupported") == 0)
        return {L"当前系统不支持无边框实时捕获，已使用静态快照。", L"目前系統不支援無邊框即時擷取，已使用靜態快照。", L"Borderless WGC capture unavailable; using snapshots."};
    return {L"开启后将自动关闭“切换时最小化后台窗口”，以便后台持续动画。", L"開啟後將自動關閉「切換時最小化背景視窗」，以便背景持續動畫。", L"Automatically turns off background minimization so apps keep animating."};
}
}  // namespace

labels::Text StageManagerPage::OwnText(std::wstring value) {
    owned_.push_back(std::move(value));
    const wchar_t* ptr = owned_.back().c_str();
    return {ptr, ptr, ptr};
}

labels::Text StageManagerPage::Error() const {
    if (!controller_.LoadFailed() && controller_.LastError().empty()) return labels::Empty;
    const auto& err = controller_.LastError();
    if (err == "save")
        return {L"台前调度设置保存失败，请重试", L"幕前調度設定儲存失敗，請重試", L"Could not save Stage Manager settings."};
    if (err == "runtime")
        return {L"台前调度启动失败，请检查图形环境后重试", L"幕前調度啟動失敗，請檢查圖形環境後重試", L"Could not start Stage Manager. Check graphics support."};
    return labels::SettingsUnavailable;
}

void StageManagerPage::Build() {
    owned_.clear();
    const auto p = controller_.Preferences();
    const auto tr = [this](Text t) { return std::wstring(t.For(language_)); };
    const auto edit = [this](auto fn) {
        return [this, fn](int value) {
            auto next = controller_.Preferences();
            fn(next, value);
            const bool ok = controller_.Save(next);
            RebuildAfterCommit();
            return ok;
        };
    };

    rows_.Group({L"台前调度", L"幕前調度", L"Stage Manager"}, [this] {
        const bool ok = controller_.Reset();
        RebuildAfterCommit();
        return ok;
    });
    rows_.Switch({L"启用台前调度", L"啟用幕前調度", L"Enable Stage Manager"}, p.enabled,
        [this](int on) {
            const bool ok = controller_.SetEnabled(on != 0);
            RebuildAfterCommit();
            return ok;
        },
        {L"在桌面边缘以 3D 透视卡片分组显示后台应用，空白处点击可穿透桌面图标。",
         L"在桌面邊緣以 3D 透視卡片分組顯示背景應用程式，空白處點擊可穿透桌面圖示。",
         L"Show background apps as 3D perspective stacks on the screen edge with desktop click-through."},
        true);

    if (!p.enabled) return;

    rows_.Group({L"布局与外观", L"版面與外觀", L"Layout & appearance"});
    rows_.Choice({L"停靠边缘", L"停靠邊緣", L"Strip position"},
        {tr({L"左侧", L"左側", L"Left"}), tr({L"右侧", L"右側", L"Right"})},
        p.side == sm::Side::Right ? 1 : 0,
        edit([](sm::Preferences& next, int i) { next.side = i ? sm::Side::Right : sm::Side::Left; }));
    rows_.Slider({L"侧边栏宽度", L"側邊欄寬度", L"Strip width"},
        {L"窄", L"窄", L"Narrow"}, {L"宽", L"寬", L"Wide"},
        sm::MinStripWidth, sm::MaxStripWidth, 4, p.stripWidth,
        edit([](sm::Preferences& next, int v) { next.stripWidth = v; }),
        [](int v) { return std::to_wstring(v) + L" px"; });
    rows_.Slider({L"最多显示卡片数", L"最多顯示卡片數", L"Max visible cards"},
        {L"3", L"3", L"3"}, {L"8", L"8", L"8"},
        sm::MinMaxCards, sm::MaxMaxCards, 1, p.maxCards,
        edit([](sm::Preferences& next, int v) { next.maxCards = v; }),
        [](int v) { return std::to_wstring(v); });
    rows_.Choice({L"卡片分组方式", L"卡片分組方式", L"Grouping"},
        {tr({L"按应用分组", L"依應用程式分組", L"By app"}), tr({L"按窗口独立显示", L"依視窗獨立顯示", L"By window"})},
        p.grouping == sm::Grouping::ByWindow ? 1 : 0,
        edit([](sm::Preferences& next, int i) { next.grouping = i ? sm::Grouping::ByWindow : sm::Grouping::ByApp; }));

    const int monitorCount = std::max(1, controller_.MonitorCount());
    if (monitorCount > 1) {
        std::vector<std::wstring> screens;
        screens.reserve(static_cast<std::size_t>(monitorCount + 1));
        screens.push_back(tr({L"主显示器", L"主顯示器", L"Primary display"}));
        for (int i = 1; i <= monitorCount; ++i) {
            screens.push_back(tr({L"显示器 ", L"顯示器 ", L"Display "}) + std::to_wstring(i));
        }
        const int currentScreen = std::clamp(p.screen, 0, monitorCount);
        rows_.Choice({L"显示屏幕", L"顯示螢幕", L"Display"}, std::move(screens), currentScreen,
            edit([](sm::Preferences& next, int i) {
                next.screen = i;
                next.screenIdentity.clear();
            }));
    }

    rows_.Group({L"行为与实时预览", L"行為與即時預覽", L"Behavior & live preview"});
    rows_.Switch({L"切换时最小化后台窗口", L"切換時最小化背景視窗", L"Minimize inactive windows"},
        p.minimizeInactive,
        edit([](sm::Preferences& next, int on) { next.minimizeInactive = on != 0; }));
    rows_.Switch({L"窗口遮挡时自动隐藏", L"視窗遮擋時自動隱藏", L"Auto-hide when overlapped"},
        p.autoHideOnOverlap,
        edit([](sm::Preferences& next, int on) { next.autoHideOnOverlap = on != 0; }),
        {L"鼠标贴近屏幕边缘可平滑滑出。", L"滑鼠貼近螢幕邊緣可平滑滑出。", L"Move the cursor to the edge to slide the strip back in."});
    rows_.Switch({L"后台窗口实时动态预览", L"背景視窗即時動態預覽", L"Live animated previews"},
        p.livePreview,
        edit([](sm::Preferences& next, int on) { next.livePreview = on != 0; }),
        PreviewStatusNote(controller_.LivePreviewStatus()), true);

    if (!p.excludedExecutables.empty()) {
        rows_.Group({L"已忽略应用", L"已忽略應用程式", L"Ignored apps"});
        for (const auto& exe : p.excludedExecutables) {
            const auto display = WideAsciiOrUtf8(sm::ExecutableDisplayName(exe));
            const auto label = tr({L"恢复显示：", L"恢復顯示：", L"Restore: "}) + display;
            rows_.Action(OwnText(label), [this, exe](int) {
                const bool ok = controller_.RemoveExcluded(exe);
                RebuildAfterCommit();
                return ok;
            });
        }
        rows_.Action({L"恢复全部已忽略应用", L"恢復全部已忽略應用程式", L"Restore all ignored apps"},
            [this](int) {
                const bool ok = controller_.ClearExcluded();
                RebuildAfterCommit();
                return ok;
            });
    }
}

}  // namespace lume::remake
