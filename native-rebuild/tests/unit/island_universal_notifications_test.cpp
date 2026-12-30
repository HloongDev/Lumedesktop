#include "apps/shell/island_notification_preferences.h"
#include "platform/windows/dynamic_island/notification_receiver.h"

#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

namespace {

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::cerr << "FAIL: " << msg << '\n';
        std::exit(1);
    }
}

class MemoryStore final : public lume::settings::IFileStore {
public:
    bool Read(const std::string& p, std::string& o) const override {
        auto it = data_.find(p);
        if (it == data_.end()) return false;
        o = it->second;
        return true;
    }
    bool ReadBounded(const std::string& p, std::size_t limit, std::string& o) const override {
        auto it = data_.find(p);
        if (it == data_.end() || it->second.size() > limit) return false;
        o = it->second;
        return true;
    }
    bool Exists(const std::string& p) const override { return data_.count(p) != 0; }
    bool Write(const std::string& p, const std::string& v) override { data_[p] = v; return true; }
    bool Rename(const std::string& f, const std::string& t) override {
        auto it = data_.find(f);
        if (it == data_.end()) return false;
        data_[t] = std::move(it->second);
        data_.erase(it);
        return true;
    }
    bool Remove(const std::string& p) override { data_.erase(p); return true; }
private:
    std::map<std::string, std::string> data_;
};

void TestUniversalAppHelpers() {
    using namespace lume::platform::windows;
    // Office IM apps for issue #303
    Check(AppNotificationSourceKey(LR"(C:\Program Files (x86)\WXWork\WXWork.exe)") == "app:wxwork", "WeCom key");
    Check(AppNotificationSourceKey(LR"(C:\Users\demo\AppData\Local\DingTalk\DingTalk.exe)") == "app:dingtalk", "DingTalk key");
    Check(AppNotificationSourceKey(LR"(C:\Program Files\Feishu\Feishu.exe)") == "app:feishu", "Feishu key");
    Check(AppNotificationSourceKey(LR"(C:\Program Files\Tencent\Weixin\Weixin.exe)") == "wechat", "WeChat 4.x key");
    Check(AppNotificationSourceKey(LR"(C:\Program Files\Tencent\QQNT\QQ.exe)") == "qq", "QQ key");

    Check(FriendlyAppDisplayName(LR"(C:\WXWork\WXWork.exe)", {}, false) == L"\u4f01\u4e1a\u5fae\u4fe1", "WeCom zh name");
    Check(FriendlyAppDisplayName(LR"(C:\WXWork\WXWork.exe)", {}, true) == L"WeCom", "WeCom en name");
    Check(FriendlyAppDisplayName(LR"(C:\DingTalk\DingTalk.exe)", {}, false) == L"\u9489\u9489", "DingTalk zh name");
    Check(FriendlyAppDisplayName(LR"(C:\Feishu\Feishu.exe)", {}, false) == L"\u98de\u4e66", "Feishu zh name");

    Check(IsIgnoredAttentionExecutable(LR"(C:\Windows\explorer.exe)"), "ignore explorer");
    Check(IsIgnoredAttentionExecutable(LR"(E:\Lume\LumeShell.exe)"), "ignore LumeShell");
    Check(!IsIgnoredAttentionExecutable(LR"(C:\WXWork\WXWork.exe)"), "allow WeCom");
    Check(!IsIgnoredAttentionExecutable(LR"(C:\DingTalk\DingTalk.exe)"), "allow DingTalk");

    const std::vector<std::string> muted{"app:wxwork", "dingtalk.exe"};
    Check(IsMutedNotificationApp("app:wxwork", LR"(C:\WXWork\WXWork.exe)", muted), "mute by source key");
    Check(IsMutedNotificationApp("app:dingtalk", LR"(C:\DingTalk\DingTalk.exe)", muted), "mute by exe");
    Check(!IsMutedNotificationApp("app:feishu", LR"(C:\Feishu\Feishu.exe)", muted), "unmuted allowed");

    // Unread count parser positive and anti-false-positive cases
    Check(ParseUnreadCountFromWindowTitle(L"(3) Discord") == 3, "discord leading parens");
    Check(ParseUnreadCountFromWindowTitle(L"\uff0812\uff09\u5fae\u4fe1") == 12, "wechat fullwidth parens");
    Check(ParseUnreadCountFromWindowTitle(L"[2\u6761\u65b0\u6d88\u606f] \u9489\u9489") == 2, "dingtalk bracketed count");
    Check(ParseUnreadCountFromWindowTitle(L"\u30105\u6761\u672a\u8bfb\u3011\u98de\u4e66") == 5, "feishu cjk brackets");
    Check(ParseUnreadCountFromWindowTitle(L"(99+) Telegram") == 100, "telegram 99+ cap");
    Check(ParseUnreadCountFromWindowTitle(L"Slack - 4 unread") == 4, "slack trailing unread");
    Check(ParseUnreadCountFromWindowTitle(L"Report (1)") == 0, "reject trailing doc index");
    Check(ParseUnreadCountFromWindowTitle(L"Python (3.12)") == 0, "reject version suffix");
    Check(ParseUnreadCountFromWindowTitle(L"Meeting 2026") == 0, "reject year");
}

void TestPreferencesExtensions() {
    MemoryStore store;
    const std::string islandPath = R"(C:\temp\dynamic-island.json)";
    const std::string prefPath = R"(C:\temp\dynamic-island-notifications.json)";
    // Legacy 19-field payload without messagesAllApps / duration / size / mutedApps
    const std::string legacy = R"({"version":1,"preferences":{
        "waterEnabled":false,"waterIntervalMinutes":60,"waterGoal":8,
        "standEnabled":false,"standIntervalMinutes":60,
        "sleepEnabled":false,"sleepTime":"23:30","sleepLeadMinutes":30,
        "offWorkEnabled":false,"offWorkTime":"18:00","offWorkStyle":"default",
        "weatherSevere":false,"weatherRain":false,"weatherTemperatureDrop":false,"temperatureDropDegrees":5,
        "messagesQQ":true,"messagesWeChat":true,"messagePreview":false,"updateEnabled":true}})";
    store.Write(prefPath, legacy);

    lume::shell::IslandNotificationPreferences prefs(store, islandPath);
    Check(!prefs.LoadFailed(), "legacy payload migrates cleanly");
    Check(!prefs.Snapshot().messagesAllApps, "default allApps false on legacy");
    Check(prefs.Snapshot().notificationDurationSeconds == 5, "default duration 5s");
    Check(prefs.Snapshot().notificationSize == "standard", "default size standard");
    Check(prefs.Snapshot().mutedApps.empty(), "default mutedApps empty");

    Check(prefs.MuteApp("app:wxwork"), "mute wxwork");
    Check(prefs.MuteApp("APP:DINGTALK"), "mute dingtalk normalized");
    Check(prefs.Snapshot().mutedApps.size() == 2, "two muted apps stored");
    Check(prefs.UnmuteApp("app:wxwork"), "unmute wxwork");
    Check(prefs.Snapshot().mutedApps.size() == 1 && prefs.Snapshot().mutedApps[0] == "app:dingtalk", "unmuted removed");
    Check(prefs.ClearMutedApps(), "clear muted apps");
    Check(prefs.Snapshot().mutedApps.empty(), "mutedApps cleared");

    auto next = prefs.Snapshot();
    next.messagesAllApps = true;
    next.notificationDurationSeconds = 12;
    next.notificationSize = "large";
    Check(prefs.Save(next), "save extended preferences");
    Check(prefs.Snapshot().messagesAllApps && prefs.Snapshot().notificationDurationSeconds == 12 &&
          prefs.Snapshot().notificationSize == "large", "extended fields round-trip");

    next.notificationDurationSeconds = 99;
    Check(!prefs.Save(next), "reject out-of-range duration");
    next.notificationDurationSeconds = 5;
    next.notificationSize = "huge";
    Check(!prefs.Save(next), "reject invalid size");
}

}  // namespace

int main() {
    TestUniversalAppHelpers();
    TestPreferencesExtensions();
    std::cout << "PASS: island universal notifications\n";
    return 0;
}
