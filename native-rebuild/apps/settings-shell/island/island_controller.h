#pragma once

#include "platform/windows/dynamic_island/island_window.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lume::shell { class DynamicIslandSession; struct IslandFeatureState; struct IslandNotificationSettings; struct IslandToolsSettings; }
namespace lume::platform::windows { class SystemMediaSession; }

namespace lume::remake {

// UI-thread owner. The changed callback posts a message back to the shell;
// RefreshScreens handles that message after the island window's callback returns.
class IslandController final {
public:
    IslandController();
    ~IslandController();
    IslandController(const IslandController&) = delete;
    IslandController& operator=(const IslandController&) = delete;

    bool Initialize(HINSTANCE instance, const std::string& preferencesPath,
        std::function<void()> changed, std::function<void()> openSettings, bool english,
        std::function<void()> openUpdates = {}, std::function<void()> openFeatures = {},
        platform::windows::IslandTodoSource todos = {});
    void Shutdown();
    bool Enabled() const;
    bool Running() const;
    static constexpr bool DefaultEnabled = true;
    static const platform::windows::IslandDisplay& Defaults();
    static std::size_t AvailableWidgetCount();
    static const std::vector<dynamic_island::ExpandedWidget>& AvailableWidgets();
    static const std::vector<dynamic_island::CompactWidget>& AvailableCompactWidgets();
    HWND Handle() const;
    bool SetEnabled(bool enabled);
    void SetMembership(bool active);
    bool Member() const { return member_; }
    // The settings HWND survives mirror recreation and display changes.
    void WatchMusic(HWND owner, UINT message);
    void UpdateMusic();
    void RefreshTodos();
    const platform::windows::IslandDisplay& Display() const;
    platform::windows::IslandDisplay PreviewDisplay() const;
    platform::windows::IslandPreviewFrame Preview(bool expanded);
    platform::windows::IslandPreviewFrame PreviewCompactWidget(dynamic_island::CompactWidget);
    bool SetDisplay(const platform::windows::IslandDisplay& display);
    bool ResetAppearance();
    bool ResetAnimation();
    bool ResetGeneral();
    const std::vector<platform::windows::IslandMonitor>& Monitors() const;
    void RefreshScreens();
    void SetEnglish(bool english);
    bool NeedsWeather() const;
    void SetWeather(dynamic_island::Weather, std::uint64_t observedAt = 0);
    void SetFeaturesVisible(bool visible);
    shell::IslandFeatureState Features() const;
    bool SaveNotifications(const shell::IslandNotificationSettings&);
    bool PreviewAppNotification(unsigned durationMs = 2500);
    void SetAppNotificationHandlers(
        std::function<bool(std::uint64_t hwnd, const std::wstring& executablePath)> activateApp,
        std::function<void(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount)> notifyAttention);
    bool SaveTools(const shell::IslandToolsSettings&);
    std::uint64_t WeatherRevision() const { return weatherRevision_; }
    // Register after Initialize. A restored layout consumes weather silently;
    // only a successful user edit can request the host's location reminder.
    void SetWeatherRequestHandler(std::function<void()>);
    void SetOpenWeatherSettingsHandler(std::function<void()>);
    bool UpdateNoticesEnabled() const;
    bool SetUpdateNoticesEnabled(bool enabled);
    bool ShowUpdateNotice(const std::string& version);

private:
    bool Start();
    void Stop();
    HINSTANCE instance_ = nullptr;
    std::string preferencesPath_;
    std::function<void()> changed_, openSettings_, openUpdates_, openFeatures_;
    std::function<void()> requestWeather_, openWeatherSettings_;
    std::function<bool(std::uint64_t, const std::wstring&)> activateApp_;
    std::function<void(std::uint64_t, const std::wstring&, std::uint32_t)> notifyAttention_;
    platform::windows::IslandTodoSource todos_;
    std::unique_ptr<dynamic_island::Weather> weather_;
    std::uint64_t weatherRevision_ = 0, weatherObservedAt_ = 0;
    bool weatherActive_ = false;
    bool member_ = false;
    bool english_ = false;
    HWND mediaOwner_ = nullptr;
    UINT mediaMessage_ = 0;
    std::unique_ptr<platform::windows::SystemMediaSession> media_;
    std::unique_ptr<shell::DynamicIslandSession> session_;
};

}  // namespace lume::remake
