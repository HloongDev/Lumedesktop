#include "apps/settings-shell/island/island_features_page.h"
#include "apps/shell/dynamic_island_session.h"
#include <algorithm>

namespace lume::remake {
namespace {
using labels::Text;
using Notices = shell::IslandNotificationSettings;
using Tools = shell::IslandToolsSettings;
using Policy = dynamic_island::ClipboardPolicy;
std::string ClockTime(int minutes) {
    const auto digits=[](int n){ return (n<10 ? "0" : "")+std::to_string(n); };
    return digits(minutes/60)+":"+digits(minutes%60);
}
Text Connection(const std::string& state) {
    if (state=="connected") return {L"已连接系统通知",L"已連接系統通知",L"Connected to system notifications"};
    if (state=="attention" || state=="listening") return {L"仅提示应用有新消息，不读取聊天正文。",L"僅提示應用程式有新訊息，不讀取聊天內容。",L"App alerts only. Chat content is not read."};
    if (state=="starting" || state=="requesting" || state=="disabled") return {L"正在连接…",L"正在連接…",L"Connecting…"};
    return {L"暂时无法连接，请稍后重试。",L"暫時無法連接，請稍後重試。",L"Unavailable. Try again later."};
}
}

Text IslandFeaturesPage::Value(std::wstring value) {
    values_.push_back(std::move(value));
    auto text=values_.back().c_str();
    return {text,text,text};
}

void IslandFeaturesPage::Hide() {
    rows_.Clear();
    values_.clear();
}

void IslandFeaturesPage::Number(Text label, int value, int low, int high, SettingsRows::Commit commit) {
    rows_.NumericInput(label, value, [this, value, low, high, commit = std::move(commit)](float center) {
        editNumber_(center, value, low, high, commit);
    });
}

void IslandFeaturesPage::Build() {
    values_.clear();
    if (!island_.Enabled()) return;
    const auto state=island_.Features();
    if (state.noticeLoadFailed || state.toolsLoadFailed) rows_.SetError(true);
    const auto& n=state.notices;
    const auto save=[this](auto edit) {
        return [this,edit](int value) {
            auto next=island_.Features().notices;
            edit(next,value);
            RebuildAfterCommit();
            return island_.SaveNotifications(next);
        };
    };
    const auto flag=[&](Text label,bool Notices::*field,Text note=labels::Empty) {
        rows_.Switch(label,n.*field,save([field](Notices& next,int v){next.*field=v!=0;}),note);
    };
    const auto number=[&](Text label,int Notices::*field,int low,int high) {
        Number(label,n.*field,low,high,save([field](Notices& next,int v){next.*field=v;}));
    };
    const auto time=[&](Text label,std::string Notices::*field) {
        const auto& t=n.*field;
        const int minutes=((t[0]-'0')*10+t[1]-'0')*60+(t[3]-'0')*10+t[4]-'0';
        rows_.Time(label,minutes,save([field](Notices& next,int v){next.*field=ClockTime(v);}));
    };
    rows_.Group({L"音频播放",L"音訊播放",L"Audio playback"});
    rows_.Switch({L"收缩时显示播放器",L"收合時顯示播放器",L"Show compact player"},island_.Display().compactPlayback,
        [this](int on){auto d=island_.Display();d.compactPlayback=on!=0;return island_.SetDisplay(d);},
        {L"播放时自动显示封面和音频条，暂停后恢复原有组件。",L"播放時自動顯示封面和音訊條，暫停後恢復原有元件。",L"Show cover art and audio bars while playing. Pause to restore widgets."}, language_=="en");

    rows_.Group({L"日常关怀",L"日常關懷",L"Daily care"});
    flag({L"喝水提醒",L"喝水提醒",L"Drink water"},&Notices::waterEnabled);
    if (n.waterEnabled) {
        number({L"喝水间隔（分钟）",L"喝水間隔（分鐘）",L"Water interval (min)"},&Notices::waterIntervalMinutes,15,240);
        number({L"每日目标（杯）",L"每日目標（杯）",L"Daily goal (cups)"},&Notices::waterGoal,1,20);
    }
    flag({L"久坐提醒",L"久坐提醒",L"Stand up"},&Notices::standEnabled);
    if (n.standEnabled) number({L"久坐间隔（分钟）",L"久坐間隔（分鐘）",L"Break interval (min)"},&Notices::standIntervalMinutes,15,240);
    flag({L"睡眠提醒",L"睡眠提醒",L"Bedtime reminder"},&Notices::sleepEnabled);
    if (n.sleepEnabled) {
        time({L"就寝时间",L"就寢時間",L"Bedtime"},&Notices::sleepTime);
        number({L"提前提醒（分钟）",L"提前提醒（分鐘）",L"Minutes before bed"},&Notices::sleepLeadMinutes,0,120);
    }
    flag({L"下班提醒",L"下班提醒",L"End of work"},&Notices::offWorkEnabled);
    if (n.offWorkEnabled) {
        time({L"下班时间",L"下班時間",L"End time"},&Notices::offWorkTime);
        constexpr Text normal{L"默认样式",L"預設樣式",L"Default"}, voice{L"章鱼哥",L"章魚哥",L"Squidward"};
        rows_.Choice({L"提醒样式",L"提醒樣式",L"Reminder style"},{normal.For(language_),voice.For(language_)},
            n.offWorkStyle=="squidward",save([](Notices& next,int i){next.offWorkStyle=i ? "squidward" : "default";}));
    }
    rows_.Group({L"天气提醒",L"天氣提醒",L"Weather alerts"});
    flag({L"恶劣天气",L"惡劣天氣",L"Severe weather"},&Notices::weatherSevere);
    flag({L"降雨",L"降雨",L"Rain"},&Notices::weatherRain);
    flag({L"降温",L"降溫",L"Temperature drop"},&Notices::weatherTemperatureDrop);
    if (n.weatherTemperatureDrop) number({L"降温幅度（°C）",L"降溫幅度（°C）",L"Drop (°C)"},&Notices::temperatureDropDegrees,1,15);

    rows_.Group({L"消息通知",L"訊息通知",L"Notifications"});
    flag({L"更新通知",L"更新通知",L"Update notifications"},&Notices::updateEnabled);
    flag({L"QQ 通知",L"QQ 通知",L"QQ notifications"},&Notices::messagesQQ,n.messagesQQ ? Connection(state.qq) : labels::Empty);
    flag({L"微信提醒",L"微信提醒",L"WeChat alerts"},&Notices::messagesWeChat,n.messagesWeChat ? Connection(state.wechat) : labels::Empty);
    flag({L"全应用消息通知",L"全應用程式訊息通知",L"All app notifications"},&Notices::messagesAllApps,
         n.messagesAllApps ? Connection(state.apps) :
         Text{L"支持企业微信、钉钉、飞书、Slack、Discord 等后台应用；右键胶囊可屏蔽单个应用。",
              L"支援企業微信、釘釘、飛書、Slack、Discord 等背景應用程式；右鍵膠囊可封鎖單一應用。",
              L"Supports WeCom, DingTalk, Feishu, Slack, Discord and more. Right-click a banner to mute an app."});
    if (n.messagesQQ || n.messagesWeChat || n.messagesAllApps) {
        number({L"悬浮时长（秒）",L"懸浮時間（秒）",L"Banner duration (sec)"},&Notices::notificationDurationSeconds,2,15);
        const auto tr=[this](Text text){return std::wstring(text.For(language_));};
        const int sizeIndex = n.notificationSize == "small" ? 0 : n.notificationSize == "large" ? 2 : 1;
        rows_.Choice({L"通知胶囊尺寸",L"通知膠囊尺寸",L"Banner size"},
            {tr({L"小（220×44）",L"小（220×44）",L"Small (220×44)"}),
             tr({L"标准（268×50）",L"標準（268×50）",L"Standard (268×50)"}),
             tr({L"大（324×58）",L"大（324×58）",L"Large (324×58)"})},
            sizeIndex,
            save([](Notices& next,int i){
                next.notificationSize = i == 0 ? "small" : i == 2 ? "large" : "standard";
            }));
        rows_.Action({L"顶部预览一下",L"頂部預覽一下",L"Preview on island"},
            [this](int){ return island_.PreviewAppNotification(); });
    }
    flag({L"显示消息摘要",L"顯示訊息摘要",L"Show message previews"},&Notices::messagePreview,
         {L"仅显示 Windows 通知中由应用提供的正文。",L"僅顯示 Windows 通知中由應用程式提供的內容。",L"Shows only content supplied by apps in Windows notifications."});
    if (!n.mutedApps.empty()) {
        rows_.Group({L"已屏蔽应用通知",L"已封鎖應用通知",L"Muted app notifications"});
        const auto tr=[this](Text text){return std::wstring(text.For(language_));};
        for (const auto& muted : n.mutedApps) {
            std::wstring label = tr({L"恢复提醒：",L"恢復提醒：",L"Unmute: "}) + std::wstring(muted.begin(), muted.end());
            rows_.Action(Value(std::move(label)), [this, muted](int){
                auto next = island_.Features().notices;
                next.mutedApps.erase(std::remove(next.mutedApps.begin(), next.mutedApps.end(), muted), next.mutedApps.end());
                RebuildAfterCommit();
                return island_.SaveNotifications(next);
            });
        }
        rows_.Action({L"恢复全部已屏蔽应用",L"恢復全部已封鎖應用",L"Restore all muted apps"}, [this](int){
            auto next = island_.Features().notices;
            next.mutedApps.clear();
            RebuildAfterCommit();
            return island_.SaveNotifications(next);
        });
    }
    BuildTools(state);
}

void IslandFeaturesPage::BuildTools(const shell::IslandFeatureState& state) {
    const auto& t=state.tools;
    const auto& p=t.history;
    const auto save=[this](auto edit) {
        return [this,edit](int value) {
            auto next=island_.Features().tools;
            edit(next,value);
            RebuildAfterCommit();
            if (!island_.SaveTools(next)) return false;
            return true;
        };
    };
    const auto flag=[&](Text label,bool Policy::*field,Text note=labels::Empty) {
        rows_.Switch(label,p.*field,save([field](Tools& next,int on){next.history.*field=on!=0;}),note);
    };
    const auto tr=[this](Text text){return text.For(language_);};
    rows_.Group({L"剪贴板历史",L"剪貼簿歷史",L"Clipboard history"});
    rows_.Switch({L"启用剪贴板历史",L"啟用剪貼簿歷史",L"Keep clipboard history"},t.clipboardEnabled,
        save([](Tools& next,int on){next.clipboardEnabled=on!=0;}),
        {L"只保存在本机。",L"只儲存在本機。",L"Stored on this PC only."});
    if (t.clipboardEnabled) {
        Number({L"保留条数",L"保留則數",L"History capacity"},t.clipboardLimit,1,1000,
            save([](Tools& next,int v){next.clipboardLimit=v;}));
        rows_.Choice({L"保留时长",L"保留時間",L"Keep for"},
            {tr({L"一直保留",L"一直保留",L"Forever"}),tr({L"1 天",L"1 天",L"1 day"}),tr({L"7 天",L"7 天",L"7 days"}),tr({L"30 天",L"30 天",L"30 days"})},
            p.days==30 ? 3 : p.days==7 ? 2 : p.days==1 ? 1 : 0,
            save([](Tools& next,int i){constexpr int days[]{0,1,7,30};next.history.days=days[i];}));
        rows_.Choice({L"排列顺序",L"排列順序",L"Sort by"},
            {tr({L"最近使用",L"最近使用",L"Recently used"}),tr({L"首次复制",L"首次複製",L"First copied"}),tr({L"使用次数",L"使用次數",L"Most used"})},
            static_cast<int>(p.order),save([](Tools& next,int i){next.history.order=static_cast<Policy::Order>(i);}));
        flag({L"退出时清空",L"結束時清空",L"Clear on exit"},&Policy::clearOnExit);
        rows_.MultiChoice({L"记录的内容",L"記錄的內容",L"Content to record"},
            {L"关闭的类型不再记录，已有记录会保留。代码和颜色按文字处理。",L"關閉的類型不再記錄，已有記錄會保留。程式碼和顏色視為文字。",L"Existing entries are kept. Code and colors count as text."},
            {tr({L"文字",L"文字",L"Text"}),tr({L"链接",L"連結",L"Links"}),tr({L"图片",L"圖片",L"Images"}),tr({L"文件",L"檔案",L"Files"})},
            static_cast<int>(p.text) | (p.links<<1) | (p.images<<2) | (p.files<<3),save([](Tools& next,int mask){
                auto& h=next.history;
                h.text=(mask&1)!=0; h.links=(mask&2)!=0; h.images=(mask&4)!=0; h.files=(mask&8)!=0;
            }));
    }
    rows_.Group({L"文件暂存",L"檔案暫存",L"File stash"});
    rows_.Switch({L"启用文件暂存",L"啟用檔案暫存",L"Enable file stash"},t.stashEnabled,
        save([](Tools& next,int on){next.stashEnabled=on!=0;}),t.stashEnabled ?
        Value(std::wstring(tr({L"已暂存文件：",L"已暫存檔案：",L"Stashed files: "}))+std::to_wstring(state.stashCount)) : labels::Empty);
}
}
