#pragma once
#include "core/settings/file_store.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::shell {
struct IslandNotificationSettings {
    bool waterEnabled = false;
    int waterIntervalMinutes = 60;
    int waterGoal = 8;
    bool standEnabled = false;
    int standIntervalMinutes = 60;
    bool sleepEnabled = false;
    std::string sleepTime = "23:30";
    int sleepLeadMinutes = 30;
    bool offWorkEnabled = false;
    std::string offWorkTime = "18:00";
    std::string offWorkStyle = "default";
    bool weatherSevere = false;
    bool weatherRain = false;
    bool weatherTemperatureDrop = false;
    int temperatureDropDegrees = 5;
    bool messagesQQ = false;
    bool messagesWeChat = false;
    bool messagesAllApps = false;
    bool messagePreview = false;
    bool updateEnabled = true;
    int notificationDurationSeconds = 5;
    std::string notificationSize = "standard";
    std::vector<std::string> mutedApps{};
};

// Page preferences only. Reading or saving these settings never grants access,
// starts a scheduler, or subscribes to notifications from another application.
class IslandNotificationPreferences final {
public:
    IslandNotificationPreferences(settings::IFileStore&, const std::string& islandPreferencesPath,
                                  const IslandNotificationSettings& defaults = {});
    std::optional<std::wstring> Handle(std::wstring_view);
    bool SetUpdateEnabled(bool);
    bool MuteApp(std::string_view key);
    bool UnmuteApp(std::string_view key);
    bool ClearMutedApps();
    bool Save(const IslandNotificationSettings&);
    bool LoadFailed() const { return loaded_ == "failed"; }
    std::wstring State() const;
    const IslandNotificationSettings& Snapshot() const { return preferences_; }
private:
    void Load();
    bool Commit(const IslandNotificationSettings&);
    std::wstring State(bool applied, bool saved) const;
    settings::IFileStore& files_;
    std::string path_;
    const IslandNotificationSettings defaults_;
    IslandNotificationSettings preferences_;
    std::uint64_t revision_ = 0;
    std::string loaded_ = "fresh";
    std::string error_;
};
}  // namespace lume::shell
