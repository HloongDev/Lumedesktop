#pragma once
#include "apps/shell/material_selection_request.h"

#include "core/dynamic_island/island_model.h"
#include "core/pomodoro/pomodoro_timer.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include "apps/shell/island_reminder_scheduler.h"
#include "apps/shell/island_tools_preferences.h"
#include "platform/windows/dynamic_island/island_window.h"
#include <windows.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::shell {
struct IslandCountdownSettings {
    std::string title;
    int date = 0;
    bool reminder = false;
    platform::windows::IslandCountdownStyle style = platform::windows::IslandCountdownStyle::Standard;
    std::uint32_t textColor = 0x262626;
    std::uint32_t backgroundColor = 0x2183c0;
    std::uint32_t solidColor = 0x8264a5;
    unsigned textAlpha = 255;
    unsigned backgroundAlpha = 255;
    unsigned solidAlpha = 255;
    bool countUp = false;
};
// The settings page never receives clipboard contents.
struct IslandFeatureState {
    IslandNotificationSettings notices;
    IslandToolsSettings tools;
    bool noticeLoadFailed = false, toolsLoadFailed = false;
    std::string qq, wechat, apps;
    std::size_t stashCount = 0, historyCount = 0;
};
struct DynamicIslandSessionOptions {
    std::string preferencesPath;
    bool remoteMessagesEnabled = false;
    // UI-thread ports. The host validates media identity and queues playback work.
    std::function<void(const std::wstring&)> notify;
    std::function<void(dynamic_island::Action, const dynamic_island::Media&)> control;
    std::function<std::optional<dynamic_island::Media>()> externalMedia;
    std::function<void(dynamic_island::Action, const dynamic_island::Media&)> externalControl;
    std::function<std::optional<dynamic_island::Media>(const dynamic_island::Media&, bool)> externalRequestPlaying;
    // Legacy injection hook retained for isolated callers that do not provide
    // the shared, track-bound request path.
    std::function<void(bool playing)> externalSetPlaying;
    std::function<void()> openSettings;
    std::function<void()> openUpdateSettings;
    std::function<void()> openReminderSettings;
    std::function<void()> openPomodoroSettings;
    std::function<void()> openCountdownSettings;
    platform::windows::IslandWindow::EditWidget editWidget;
    std::function<std::uint64_t()> monotonicMillis;
    // The calendar todo store shared with the calendar and today todo widgets.
    platform::windows::IslandTodoSource todos;
    // Current weather, read on demand from the weather component. The island
    // never fetches, locates or stores weather itself.
    std::function<dynamic_island::Weather()> weather;
    // UTC milliseconds of the provider snapshot, so stale cached readings do
    // not generate weather alerts. Zero means that freshness is unknown.
    std::function<std::uint64_t()> weatherUpdatedAt;
    // Optional deterministic context for isolated reminder verification.
    std::function<IslandReminderTick()> notificationContext;
    std::function<bool()> notificationAllowed;
    std::function<void()> openWeatherSettings;
    std::function<void()> openPerformanceSettings;
    std::function<void(bool)> weatherActive;
    // Bundled Forest sample background; independent of the user's desktop.
    std::function<std::wstring()> previewWallpaper;
    // Optional display inventory port; production reads the connected Windows monitors.
    std::function<std::vector<platform::windows::IslandMonitor>()> monitors;
    // Optional isolated voice ports. Production uses a dedicated WAV device;
    // verification can observe synchronized presentation without audible output.
    std::function<void(bool)> reminderVoice;
    std::function<float()> reminderVoiceLevel;
    std::function<std::optional<unsigned>()> reminderVoicePosition;
    // A host may supply its own first-run settings without changing other editions.
    platform::windows::IslandDisplay displayDefaults;
    IslandNotificationSettings notificationDefaults;
    IslandToolsSettings toolsDefaults;
    // Native hosts consume the typed display snapshot, not serialized playback state.
    std::function<void()> onSettingsChanged;
    std::function<void()> onFeaturesChanged;
    // A host may expose a subset of released widgets. Filter only the live
    // layout, leaving hidden selections intact in the stored preferences.
    std::optional<std::vector<dynamic_island::ExpandedWidget>> availableWidgets;
    // Opt in to the native host's compact readouts. Other hosts retain their
    // existing runtime filter and may keep legacy selections in storage.
    bool compactWidgetsEnabled = false;
    platform::windows::IslandWindow::Seek externalSeek;
    // Apply host-specific style availability to windows, previews and data
    // consumers, without replacing the user's saved choices.
    std::function<void(platform::windows::IslandDisplay&)> projectStyles;
    // Optional Stage Manager coordination ports.
    std::function<bool(std::uint64_t hwnd, const std::wstring& executablePath)> activateAppWindow;
    std::function<void(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount)> notifyAppAttention;
};

class DynamicIslandSession final {
public:
    static constexpr std::array ReleasedWidgets{
        dynamic_island::ExpandedWidget::Music, dynamic_island::ExpandedWidget::CalendarWeather,
        dynamic_island::ExpandedWidget::Todos, dynamic_island::ExpandedWidget::Clock,
        dynamic_island::ExpandedWidget::System, dynamic_island::ExpandedWidget::Countdown};
    static constexpr widget::Limits Limits{260,48,220,44,560,220};
    DynamicIslandSession(HINSTANCE, DynamicIslandSessionOptions, settings::IFileStore* = nullptr);
    ~DynamicIslandSession();
    bool Restore();
    bool SetEnabled(bool);
    const platform::windows::IslandDisplay& Display() const;
    const std::vector<platform::windows::IslandMonitor>& Monitors() const;
    void RefreshScreens();
    bool RefreshStyles();
    // UI thread: apply to the live windows, then persist or roll back.
    bool SetDisplay(const platform::windows::IslandDisplay&);
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    void Open();
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    std::optional<std::wstring> HandleNotifications(std::wstring_view);
    std::wstring NotificationsState() const;
    void PollNotifications();
    bool UpdateRemindersEnabled() const;
    bool SetUpdateRemindersEnabled(bool);
    bool ShowUpdateNotice(const std::string& version);
    std::optional<std::wstring> HandleTools(std::wstring_view);
    // The management host gates history updates on its visible, ready lifetime.
    void SetToolsVisible(bool);
    IslandFeatureState Features() const;
    bool SaveNotifications(const IslandNotificationSettings&);
    bool PreviewAppNotification(unsigned durationMs = 2500);
    bool SaveTools(const IslandToolsSettings&);
    void ClearClipboardHistory();
    std::wstring State() const;
    void Update(dynamic_island::Media);
    void UpdateExternal(dynamic_island::Media);
    // Refresh just the external playback snapshot on the UI thread.
    void RefreshExternalMedia();
    void SetEnglish(bool);
    void RefreshTodos();
    // Re-reads the weather component for compact widgets.
    void RefreshWeather();
    IslandCountdownSettings CountdownSettings() const;
    bool SaveCountdownSettings(IslandCountdownSettings);
    platform::windows::IslandDisplay PreviewDisplay() const;
    platform::windows::IslandPreviewFrame Preview(bool expanded);
    platform::windows::IslandPreviewFrame PreviewCompactWidget(dynamic_island::CompactWidget);
    void ReleasePreview();
    bool ShowNotice(const std::string& taskId,const std::wstring& title,const std::wstring& time);
    void RecordTodoReminder(const std::wstring& title, const std::wstring& time, const std::string& taskId = {});
    void RecordPomodoroReminder(pomodoro::Phase phase);
    const widget::Preferences& Snapshot() const;
    void Shutdown();
    bool Running() const;
    // Atomic consumer state, safe for the music worker to query.
    bool AnalysisActive() const;
    HWND Handle() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
