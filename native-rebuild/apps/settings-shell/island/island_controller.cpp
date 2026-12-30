#include "apps/settings-shell/island/island_controller.h"

#include "apps/shell/dynamic_island_session.h"
#include "apps/shell/island_notification_preferences.h"
#include "apps/shell/widget_style_access.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/dynamic_island/system_media_session.h"
#include "platform/windows/dynamic_island/island_tools_data.h"
#include "platform/windows/local_settings_file_store.h"
#include <algorithm>
#include <filesystem>
#include <utility>

namespace lume::remake {
namespace {
using namespace platform::windows;
using shell::DynamicIslandSession;
}  // namespace

const IslandDisplay& IslandController::Defaults() {
    static const auto defaults = [] {
        IslandDisplay display;
        display.shape = IslandShape::Standard;
        display.topmost = true;
        display.hoverDelayMs = 700;
        display.compactCanvas = true;
        display.compactWidgetsOnly = true;
        display.compactPlayback = true;
        display.offersAcrylic = false;
        display.leftWidget = dynamic_island::CompactWidget::Clock;
        display.rightWidget = dynamic_island::CompactWidget::Date;
        display.clockStyle = IslandClockStyle::Progress;
        using Widget = dynamic_island::ExpandedWidget;
        display.expandedWidgets = {Widget::Clock, Widget::Music, Widget::CalendarWeather};
        return display;
    }();
    return defaults;
}

namespace {
bool MemberClock(IslandClockStyle style) {
    const auto desktop = DesktopClockStyle(style);
    return desktop && shell::MemberClockStyle(static_cast<int>(*desktop));
}

bool MemberMusic(IslandMusicStyle style) {
    // The desktop player stores a one-based index.
    return shell::MemberMusicStyle(static_cast<int>(style) + 1);
}

void ProjectStyles(IslandDisplay& display, bool member) {
    const auto& defaults = IslandController::Defaults();
    if (display.calendarStyle == IslandCalendarStyle::ChineseAlmanac)
        display.calendarStyle = defaults.calendarStyle;
    if (member) return;
    if (MemberClock(display.clockStyle)) display.clockStyle = defaults.clockStyle;
    if (MemberMusic(display.musicStyle)) display.musicStyle = defaults.musicStyle;
}

bool AddsWeather(const IslandDisplay& previous, const IslandDisplay& next) {
    // Swapping compact slots or moving a calendar tab is not a new choice.
    for (const auto widget : {next.leftWidget, next.rightWidget}) {
        if (dynamic_island::WeatherCompactWidget(widget) &&
            widget != previous.leftWidget && widget != previous.rightWidget) return true;
    }
    constexpr auto calendar = dynamic_island::ExpandedWidget::CalendarWeather;
    constexpr auto clock = dynamic_island::ExpandedWidget::Clock;
    if (next.clockStyle == IslandClockStyle::Gradient &&
        dynamic_island::HasExpandedWidget(next.expandedWidgets, clock) &&
        (previous.clockStyle != next.clockStyle || !dynamic_island::HasExpandedWidget(previous.expandedWidgets, clock)))
        return true;
    return !DesktopCalendarStyle(next.calendarStyle) &&
        dynamic_island::HasExpandedWidget(next.expandedWidgets, calendar) &&
        (!dynamic_island::HasExpandedWidget(previous.expandedWidgets, calendar) ||
         next.calendarStyle != previous.calendarStyle);
}
}  // namespace

IslandController::IslandController() = default;
IslandController::~IslandController() { Shutdown(); }

bool IslandController::Initialize(HINSTANCE instance, const std::string& preferencesPath,
        std::function<void()> changed, std::function<void()> openSettings, bool english,
        std::function<void()> openUpdates, std::function<void()> openFeatures, IslandTodoSource todos) {
    Shutdown();
    try {
        if (!std::filesystem::u8path(preferencesPath).is_absolute()) return false;
        instance_ = instance;
        preferencesPath_ = preferencesPath;
        english_ = english;
        changed_ = std::move(changed);
        openSettings_ = std::move(openSettings);
        openUpdates_ = std::move(openUpdates);
        openFeatures_ = std::move(openFeatures);
        todos_ = std::move(todos);

        // Read only the widget switch (including its normal backup recovery).
        // The actual session loads tool history, so don't create it while off.
        LocalSettingsFileStore files;
        const widget::PreferencesStore store(files, DynamicIslandSession::Limits);
        const auto saved = store.Load(preferencesPath_);
        if (saved.state == widget::LoadState::Failed) return false;
        const bool enabled = saved.state == widget::LoadState::Fresh ? DefaultEnabled : saved.value.enabled;
        return !enabled || Start();
    } catch (...) {
        Stop();
        return false;
    }
}

bool IslandController::Start() {
    if (preferencesPath_.empty()) return false;
    try {
        shell::DynamicIslandSessionOptions options;
        options.preferencesPath = preferencesPath_;
        options.displayDefaults = Defaults();
        options.toolsDefaults.clipboardEnabled = false;
        options.toolsDefaults.stashEnabled = false;
        options.toolsDefaults.clipboardLimit = 100;
        options.notificationDefaults.messagesQQ = true;
        options.notificationDefaults.messagesWeChat = true;
        options.notificationDefaults.messagePreview = true;
        options.availableWidgets = AvailableWidgets();
        options.compactWidgetsEnabled = true;
        options.projectStyles = [this](IslandDisplay& display) { ProjectStyles(display, member_); };
        options.onSettingsChanged = [this] {
            if (changed_) changed_();
        };
        options.openSettings = openSettings_;
        options.openUpdateSettings = openUpdates_ ? openUpdates_ : openSettings_;
        options.openReminderSettings = openFeatures_ ? openFeatures_ : openSettings_;
        options.todos = todos_;
        options.onFeaturesChanged = changed_;
        options.activateAppWindow = [this](std::uint64_t hwnd, const std::wstring& exe) {
            return activateApp_ ? activateApp_(hwnd, exe) : false;
        };
        options.notifyAppAttention = [this](std::uint64_t hwnd, const std::wstring& exe, std::uint32_t unread) {
            if (notifyAttention_) notifyAttention_(hwnd, exe, unread);
        };
        options.weatherUpdatedAt = [this] { return weatherActive_ ? weatherObservedAt_ : 0; };
        options.openWeatherSettings = [this] { if (openWeatherSettings_) openWeatherSettings_(); };
        options.weatherActive = [this](bool active) {
            weatherActive_ = active;
            if (!active) weatherObservedAt_ = 0;
        };
        options.weather = [this] {
            return weatherActive_ && weather_ ? *weather_ : dynamic_island::Weather{};
        };
        options.externalMedia = [this] { return media_->Snapshot(); };
        options.externalControl = [this](dynamic_island::Action action, const dynamic_island::Media& track) {
            media_->Control(action, track.session, track.id);
        };
        options.externalRequestPlaying = [this](const dynamic_island::Media& track, bool playing) {
            return media_->SetPlaying(track.session, track.id, playing);
        };
        options.externalSeek = [this](std::uint64_t session, std::string_view id, double seconds) {
            if (!media_->Seek(session, id, seconds)) return false;
            // Show the same pending position as the desktop widget without
            // waiting for the island's next one-second media poll.
            if (auto current = media_->Snapshot(); session_ && current && current->session == session && current->id == id)
                session_->UpdateExternal(std::move(*current));
            return true;
        };

        media_ = std::make_unique<SystemMediaSession>();
        session_ = std::make_unique<DynamicIslandSession>(instance_, std::move(options));
        session_->SetEnglish(english_);
        const bool started = Enabled() ? session_->Restore() : session_->SetEnabled(true);
        if (started && Enabled() && Running()) {
            if (mediaOwner_) WatchMusic(mediaOwner_, mediaMessage_);
            return true;
        }
    } catch (...) {
        // Keep the switch retryable even if the platform failed during startup.
    }
    Stop();
    return false;
}

void IslandController::Stop() {
    // Shutdown releases the HWNDs and their callbacks before retiring the
    // single media worker shared by all connected displays.
    if (session_) session_->Shutdown();
    session_.reset();
    media_.reset();
    weatherActive_ = false;
    weatherObservedAt_ = 0;
    if (weather_) { weather_.reset(); ++weatherRevision_; }
}

void IslandController::Shutdown() {
    changed_ = {};
    // Closing settings or toggling the island is not an application exit.
    if (session_) {
        if (session_->Features().tools.history.clearOnExit) session_->ClearClipboardHistory();
    } else if (!preferencesPath_.empty()) {
        LocalSettingsFileStore files;
        if (shell::IslandToolsPreferences(files,preferencesPath_).Snapshot().history.clearOnExit) {
            IslandToolsData stored(std::filesystem::u8path(preferencesPath_ + ".tools"));
            stored.ClearHistory();
        }
    }
    Stop();
    mediaOwner_ = nullptr;
    mediaMessage_ = 0;
    openSettings_ = {};
    openUpdates_ = {};
    openFeatures_ = {};
    todos_ = {};
    requestWeather_ = {};
    openWeatherSettings_ = {};
    preferencesPath_.clear();
    instance_ = nullptr;
}

bool IslandController::Enabled() const { return session_ && session_->Snapshot().enabled; }
bool IslandController::Running() const { return session_ && session_->Running(); }
HWND IslandController::Handle() const { return session_ ? session_->Handle() : nullptr; }

void IslandController::WatchMusic(HWND owner, UINT message) {
    mediaOwner_ = owner;
    mediaMessage_ = message;
    if (!media_ || !Running()) return;
    media_->Watch(owner, message);
    UpdateMusic(); // Also covers an already-playing session shared with the Dock.
}

void IslandController::UpdateMusic() {
    if (session_) session_->RefreshExternalMedia();
}

void IslandController::RefreshTodos() {
    if (session_) session_->RefreshTodos();
}

bool IslandController::SetEnabled(bool enabled) {
    if (enabled && Enabled() && Running()) return true;
    const bool disabling = !enabled && Enabled();
    if (disabling) {
        // A failed save restores the original island; retain that live session.
        if (!session_->SetEnabled(false)) return false;
    }
    Stop();
    if (enabled && !Start()) return false;
    if ((enabled || disabling) && changed_) changed_();
    if (enabled && NeedsWeather() && requestWeather_) requestWeather_();
    return true;
}

bool IslandController::NeedsWeather() const { return Enabled() && weatherActive_; }

void IslandController::SetMembership(bool active) {
    if (member_ == active) return;
    member_ = active;
    if (!Enabled() || (!MemberClock(Display().clockStyle) && !MemberMusic(Display().musicStyle))) return;
    // Refresh all mirrors without saving a fallback over the preferred style.
    // If a live window cannot be updated, don't leave a restricted style active.
    if (!session_->RefreshStyles()) Stop();
    if (!NeedsWeather() && weather_) { weather_.reset(); ++weatherRevision_; }
    if (changed_) changed_();
}

void IslandController::SetWeather(dynamic_island::Weather weather, std::uint64_t observedAt) {
    if (!NeedsWeather()) return;
    if (!weather_) weather_ = std::make_unique<dynamic_island::Weather>();
    *weather_ = std::move(weather);
    weatherObservedAt_ = observedAt;
    ++weatherRevision_;
    session_->RefreshWeather();
}

void IslandController::SetWeatherRequestHandler(std::function<void()> callback) {
    requestWeather_ = std::move(callback);
}

void IslandController::SetOpenWeatherSettingsHandler(std::function<void()> callback) {
    openWeatherSettings_ = std::move(callback);
}

const IslandDisplay& IslandController::Display() const {
    return session_ ? session_->Display() : Defaults();
}

std::size_t IslandController::AvailableWidgetCount() {
    return AvailableWidgets().size();
}

const std::vector<dynamic_island::ExpandedWidget>& IslandController::AvailableWidgets() {
    using Widget = dynamic_island::ExpandedWidget;
    static const std::vector<Widget> values{
        Widget::Music, Widget::CalendarWeather, Widget::Todos, Widget::Clock, Widget::System};
    return values;
}

const std::vector<dynamic_island::CompactWidget>& IslandController::AvailableCompactWidgets() {
    static const auto values = [] {
        std::vector<dynamic_island::CompactWidget> result;
        for (int id = 1; id < static_cast<int>(dynamic_island::CompactWidget::Count); ++id) {
            const auto value = static_cast<dynamic_island::CompactWidget>(id);
            if (dynamic_island::SelectableCompactWidget(value)) result.push_back(value);
        }
        return result;
    }();
    return values;
}

IslandDisplay IslandController::PreviewDisplay() const {
    return session_ ? session_->PreviewDisplay() : Defaults();
}

IslandPreviewFrame IslandController::Preview(bool expanded) {
    return session_ ? session_->Preview(expanded) : IslandPreviewFrame{};
}

IslandPreviewFrame IslandController::PreviewCompactWidget(dynamic_island::CompactWidget widget) {
    return session_ ? session_->PreviewCompactWidget(widget) : IslandPreviewFrame{};
}

bool IslandController::SetDisplay(const IslandDisplay& display) {
    if (!Enabled()) return false;
    const auto& saved = session_->Display();
    // Edits to unrelated fields can carry a dormant preference from an earlier
    // membership. Only a new selection requires access.
    if (!member_ && ((saved.clockStyle != display.clockStyle && MemberClock(display.clockStyle)) ||
                     (saved.musicStyle != display.musicStyle && MemberMusic(display.musicStyle)))) return false;
    if (saved.calendarStyle != display.calendarStyle &&
        display.calendarStyle == IslandCalendarStyle::ChineseAlmanac) return false;
    if (display.leftWidget != saved.leftWidget || display.rightWidget != saved.rightWidget) {
        const auto valid = [](dynamic_island::CompactWidget value) {
            return value == dynamic_island::CompactWidget::None || dynamic_island::SelectableCompactWidget(value);
        };
        if (!valid(display.leftWidget) || !valid(display.rightWidget) ||
            (display.leftWidget != dynamic_island::CompactWidget::None &&
             display.leftWidget == display.rightWidget)) return false;
    }
    const auto& current = session_->Display().expandedWidgets;
    if (display.expandedWidgets != current) {
        // Preserve an unchanged legacy selection while unrelated settings are edited.
        if (display.expandedWidgets.size() > 5) return false;
        for (auto widget = display.expandedWidgets.begin();
             widget != display.expandedWidgets.end(); ++widget) {
            if (std::find(display.expandedWidgets.begin(), widget, *widget) != widget)
                return false;
            if (!dynamic_island::HasExpandedWidget(AvailableWidgets(), *widget))
                return false;
        }
    }
    auto next = display;
    if (next.calendarStyle == IslandCalendarStyle::ChineseAlmanac)
        next.calendarStyle = Defaults().calendarStyle;
    const bool changed = next != saved;
    auto visible = next;
    ProjectStyles(visible, member_);
    const bool addedWeather = changed && AddsWeather(session_->PreviewDisplay(), visible);
    if (!session_->SetDisplay(next)) return false;
    if (!NeedsWeather() && weather_) { weather_.reset(); ++weatherRevision_; }
    if (changed && changed_) changed_();
    if (addedWeather && NeedsWeather() && requestWeather_) requestWeather_();
    return true;
}

bool IslandController::ResetAppearance() {
    auto next = Display();
    const auto& defaults = Defaults();
    next.shape = defaults.shape;
    next.material = defaults.material;
    next.size = defaults.size;
    next.expandedSize = defaults.expandedSize;
    next.scalePercent = defaults.scalePercent;
    next.topOffsetDip = defaults.topOffsetDip;
    return SetDisplay(next);
}

bool IslandController::ResetAnimation() {
    auto next = Display();
    const auto& defaults = Defaults();
    next.hoverExpand = defaults.hoverExpand;
    next.hoverDelayMs = defaults.hoverDelayMs;
    next.animationSpeed = defaults.animationSpeed;
    next.bounce = defaults.bounce;
    return SetDisplay(next);
}

bool IslandController::ResetGeneral() {
    if (!Enabled()) return false;
    auto next = Display();
    const auto& defaults = Defaults();
    next.screen = defaults.screen;
    next.screenIdentity = defaults.screenIdentity;
    next.autoPopupEnabled = defaults.autoPopupEnabled;
    next.autoHide = defaults.autoHide;
    next.hideFullscreen = defaults.hideFullscreen;
    next.topmost = defaults.topmost;

    return SetDisplay(next);
}

void IslandController::SetFeaturesVisible(bool visible) {
    if (session_) session_->SetToolsVisible(visible);
}

shell::IslandFeatureState IslandController::Features() const {
    return session_ ? session_->Features() : shell::IslandFeatureState{};
}

bool IslandController::SaveNotifications(const shell::IslandNotificationSettings& next) {
    if (!Enabled()) return false;
    const bool usedWeather = NeedsWeather();
    const bool updates = UpdateNoticesEnabled();
    if (!session_->SaveNotifications(next)) return false;
    if ((usedWeather != NeedsWeather() || updates != UpdateNoticesEnabled()) && changed_) changed_();
    if (!usedWeather && NeedsWeather() && requestWeather_) requestWeather_();
    return true;
}

bool IslandController::PreviewAppNotification(unsigned durationMs) {
    return Enabled() && session_->PreviewAppNotification(durationMs);
}

void IslandController::SetAppNotificationHandlers(
    std::function<bool(std::uint64_t, const std::wstring&)> activateApp,
    std::function<void(std::uint64_t, const std::wstring&, std::uint32_t)> notifyAttention) {
    activateApp_ = std::move(activateApp);
    notifyAttention_ = std::move(notifyAttention);
}

bool IslandController::SaveTools(const shell::IslandToolsSettings& next) {
    return Enabled() && session_->SaveTools(next);
}


const std::vector<IslandMonitor>& IslandController::Monitors() const {
    static const std::vector<IslandMonitor> empty;
    return session_ ? session_->Monitors() : empty;
}

void IslandController::RefreshScreens() {
    // The island's own Close action can disable it independently of the page.
    // Its notification must unwind before destroying the owning session.
    if (!Enabled()) Stop();
    else session_->RefreshScreens();
}

void IslandController::SetEnglish(bool english) {
    if (english_ == english) return;
    english_ = english;
    if (session_) session_->SetEnglish(english);
}

bool IslandController::UpdateNoticesEnabled() const {
    return session_ && session_->UpdateRemindersEnabled();
}

bool IslandController::SetUpdateNoticesEnabled(bool enabled) {
    return Enabled() && session_->SetUpdateRemindersEnabled(enabled);
}

bool IslandController::ShowUpdateNotice(const std::string& version) {
    return UpdateNoticesEnabled() && session_->ShowUpdateNotice(version);
}

}  // namespace lume::remake
