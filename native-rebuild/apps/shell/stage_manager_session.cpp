#include "apps/shell/stage_manager_session.h"
#include "core/stage_manager/stage_manager_store.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/stage_manager/stage_strip_window.h"
#include "platform/windows/stage_manager/window_tracker.h"
#include "vendor/nlohmann/json.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace lume::shell {
namespace {
namespace sm = lume::stage_manager;
namespace win_sm = lume::platform::windows::stage_manager;

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

std::string BasenameKey(std::string_view normalizedPath) {
    const std::size_t slash = normalizedPath.find_last_of("\\/");
    return std::string(slash == std::string_view::npos ? normalizedPath : normalizedPath.substr(slash + 1));
}
}  // namespace

struct StageManagerSession::Impl {
    StageManagerSessionOptions options;
    Notify notify;
    std::function<void()> openSettings;
    std::function<void()> onStateChanged;

    platform::windows::LocalSettingsFileStore localFiles;
    settings::IFileStore& files;
    sm::StageManagerStore store;
    sm::Preferences prefs;
    sm::StageManagerModel model;

    std::string loadStatus = "fresh";
    std::string error;
    bool stopped = false;
    bool applying = false;
    bool transitioning = false;
    bool english = false;

    win_sm::WindowTracker tracker;
    win_sm::StageStripWindow strip;
    std::set<std::uint64_t> managedMinimized;
    std::map<std::string, std::uint32_t> attentionGroupCounts;

    Impl(HINSTANCE instance,
         StageManagerSessionOptions opts,
         Notify onNotify,
         std::function<void()> onOpenSettings,
         settings::IFileStore* customFiles)
        : options(std::move(opts)),
          notify(std::move(onNotify)),
          openSettings(std::move(onOpenSettings)),
          files(customFiles ? *customFiles : localFiles),
          store(options.preferencesPath, files),
          strip(instance, MakeCallbacks()) {
        Load();
    }

    ~Impl() { Shutdown(); }

    win_sm::StageStripCallbacks MakeCallbacks() {
        win_sm::StageStripCallbacks cb;
        cb.onWindowsDirty = [this] { SyncWindows(); };
        cb.onActivateGroup = [this](const std::string& groupId) { ActivateGroup(groupId); };
        cb.onCloseWindow = [this](std::uint64_t handle) { CloseWindowHandle(handle); };
        cb.onCloseGroup = [this](const std::string& groupId) { CloseGroup(groupId); };
        cb.onExcludeExecutable = [this](const std::string& exe) { ExcludeExecutable(exe); };
        cb.onSwitchSide = [this](sm::Side side) {
            auto next = prefs;
            next.side = side;
            const bool saved = Apply(next);
            EmitState(saved, saved);
        };
        cb.onOpenSettings = [this] {
            if (openSettings) openSettings();
        };
        cb.onDisable = [this] {
            auto next = prefs;
            next.enabled = false;
            const bool saved = Apply(next);
            EmitState(saved, saved);
        };
        cb.onDisplayChanged = [this] {
            if (!stopped && !applying) EmitState(false, false);
        };
        cb.onStateChanged = [this] {
            if (!stopped && !applying) EmitState(false, false);
        };
        return cb;
    }

    void EmitState(bool applied, bool saved) const {
        if (notify) notify(applied ? State(true, saved) : State(), applied && !saved);
        if (onStateChanged) onStateChanged();
    }

    void Load() {
        const auto status = store.Load(prefs);
        loadStatus = sm::LoadStatusName(status);
    }

    bool Running() const {
        return strip.Running() && (options.verification || tracker.Running());
    }

    std::wstring State(bool applied = false, bool saved = false) const {
        const auto text = nlohmann::json{
            {"version", 1},
            {"type", "stage-manager-state"},
            {"enabled", prefs.enabled},
            {"running", Running()},
            {"visible", strip.Visible()},
            {"side", sm::SideName(prefs.side)},
            {"stripWidth", prefs.stripWidth},
            {"maxCards", prefs.maxCards},
            {"grouping", sm::GroupingName(prefs.grouping)},
            {"minimizeInactive", prefs.minimizeInactive},
            {"autoHideOnOverlap", prefs.autoHideOnOverlap},
            {"livePreview", prefs.livePreview},
            {"livePreviewStatus", strip.LivePreviewStatus()},
            {"screen", prefs.screen},
            {"screenCount", strip.MonitorCount()},
            {"groupCount", static_cast<int>(model.SidebarCount())},
            {"loadStatus", loadStatus},
            {"error", error},
            {"result", applied ? "applied" : "snapshot"},
            {"saved", saved},
        }.dump();
        return std::wstring(text.begin(), text.end());
    }

    void RestoreManagedWindows() {
        for (const auto handle : managedMinimized) {
            const HWND hwnd = reinterpret_cast<HWND>(handle);
            if (hwnd && IsWindow(hwnd) && IsIconic(hwnd)) {
                ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            }
        }
        managedMinimized.clear();
    }

    void SyncWindows() {
        if (stopped || !prefs.enabled || !strip.Running() || transitioning) return;
        if (options.verification) return;

        const auto windows = win_sm::WindowTracker::EnumerateWindows();
        const auto fg = win_sm::WindowTracker::CurrentForegroundHandle();
        const auto prevCount = model.SidebarCount();
        model.SyncWindows(fg, windows, GetTickCount64(), prefs);

        // Prune closed or restored handles from managedMinimized.
        for (auto it = managedMinimized.begin(); it != managedMinimized.end();) {
            const HWND hwnd = reinterpret_cast<HWND>(*it);
            if (!hwnd || !IsWindow(hwnd) || !IsIconic(hwnd)) {
                it = managedMinimized.erase(it);
            } else {
                ++it;
            }
        }

        // Clear unread badges for the active foreground group or any closed groups.
        if (!attentionGroupCounts.empty()) {
            const auto& activeId = model.ActiveGroupId();
            std::set<std::string> liveIds;
            for (const auto& group : model.Groups()) liveIds.insert(group.id);
            for (auto it = attentionGroupCounts.begin(); it != attentionGroupCounts.end();) {
                if (it->first == activeId || liveIds.count(it->first) == 0) {
                    it = attentionGroupCounts.erase(it);
                } else {
                    ++it;
                }
            }
        }

        std::vector<std::uint64_t> activeHandles;
        if (fg) activeHandles.push_back(fg);
        strip.SetAttentionGroups(attentionGroupCounts);
        strip.UpdateGroups(model.SidebarGroups(0, 0), activeHandles);
        if (model.SidebarCount() != prevCount && !applying) {
            EmitState(false, false);
        }
    }

    std::string FindGroupForApp(std::uint64_t hwnd, const std::wstring& executablePath) const {
        if (hwnd) {
            for (const auto& group : model.Groups()) {
                for (const auto& win : group.windows) {
                    if (win.handle == hwnd) return group.id;
                }
            }
        }
        const std::string normalizedExe = sm::NormalizeExecutableKey(WideToUtf8(executablePath));
        if (normalizedExe.empty()) return {};
        const std::string wantedBase = BasenameKey(normalizedExe);
        std::string baseMatch;
        for (const auto& group : model.Groups()) {
            const std::string groupExe = sm::NormalizeExecutableKey(group.executable);
            if (groupExe == normalizedExe) return group.id;
            if (baseMatch.empty() && !wantedBase.empty() && BasenameKey(groupExe) == wantedBase) {
                baseMatch = group.id;
            }
        }
        return baseMatch;
    }

    void MarkAppAttention(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount) {
        if (stopped || !prefs.enabled || !Running() || options.verification) return;
        SyncWindows();
        const std::string groupId = FindGroupForApp(hwnd, executablePath);
        if (groupId.empty() || groupId == model.ActiveGroupId()) return;
        const auto it = attentionGroupCounts.find(groupId);
        const std::uint32_t nextCount = unreadCount ? unreadCount : (it != attentionGroupCounts.end() ? it->second : 0u);
        if (it == attentionGroupCounts.end() || it->second != nextCount) {
            attentionGroupCounts[groupId] = nextCount;
            strip.SetAttentionGroups(attentionGroupCounts);
        }
    }

    bool ActivateAppFromNotification(std::uint64_t hwnd, const std::wstring& executablePath) {
        if (stopped || !prefs.enabled || !Running() || transitioning || options.verification) return false;
        SyncWindows();
        const std::string groupId = FindGroupForApp(hwnd, executablePath);
        if (groupId.empty()) return false;
        if (attentionGroupCounts.erase(groupId) > 0) {
            strip.SetAttentionGroups(attentionGroupCounts);
        }
        if (groupId == model.ActiveGroupId()) {
            if (hwnd && IsWindow(reinterpret_cast<HWND>(hwnd))) {
                const auto res = win_sm::WindowTracker::ActivateWindowRobust(hwnd);
                return res.visibleAfter;
            }
            return true;
        }
        ActivateGroup(groupId);
        return true;
    }

    void ActivateGroup(const std::string& groupId) {
        if (stopped || !prefs.enabled || transitioning || options.verification) return;
        const auto plan = model.PlanActivation(groupId, prefs.minimizeInactive);
        if (plan.activateHandles.empty()) return;

        transitioning = true;
        if (prefs.minimizeInactive && !plan.minimizeHandles.empty()) {
            // Capture fresh live frames right before minimizing so the outgoing windows
            // glide into the 3D strip with crisp, up-to-date thumbnails.
            strip.CaptureBeforeMinimize(plan.minimizeHandles);
        }

        bool anyVisibleOrRestored = false;
        bool anyBlockedByElevation = false;
        bool primaryFocused = false;
        std::uint64_t primaryHandle = plan.activateHandles.front();

        for (const auto handle : plan.activateHandles) {
            const auto res = win_sm::WindowTracker::ActivateWindowRobust(handle);
            if (res.visibleAfter) {
                managedMinimized.erase(handle);
                anyVisibleOrRestored = true;
            }
            if (handle == primaryHandle && res.focused) {
                primaryFocused = true;
            }
            if (res.blockedByElevation) {
                anyBlockedByElevation = true;
            }
        }

        // If target window(s) stayed minimized because Windows UIPI blocked restoring an
        // elevated (Administrator) window from a non-elevated Lume process, do NOT minimize
        // the user's current active window; surface a clear transient notice instead.
        if (!anyVisibleOrRestored) {
            if (anyBlockedByElevation) {
                strip.ShowNotice(english
                    ? L"Elevated window: restore it from the taskbar or run Lume as administrator."
                    : L"\u7ba1\u7406\u5458\u7a97\u53e3\uff1a\u8bf7\u4ece\u4efb\u52a1\u680f\u8fd8\u539f\uff0c\u6216\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c Lume");
            }
            transitioning = false;
            SyncWindows();
            return;
        }

        if (prefs.minimizeInactive) {
            for (const auto handle : plan.minimizeHandles) {
                const HWND hwnd = reinterpret_cast<HWND>(handle);
                if (hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
                    ShowWindow(hwnd, SW_MINIMIZE);
                    if (IsIconic(hwnd)) {
                        managedMinimized.insert(handle);
                    }
                }
            }
        }

        // If an un-minimized elevated window was behind a standard foreground window,
        // promote it to foreground once the covering window has been minimized.
        if (!primaryFocused) {
            win_sm::WindowTracker::PromoteForeground(primaryHandle);
        }

        transitioning = false;
        SyncWindows();
        strip.RequestRefresh();
    }

    void CloseWindowHandle(std::uint64_t handle) {
        if (!handle || stopped || !prefs.enabled || options.verification) return;
        bool blockedByElevation = false;
        if (win_sm::WindowTracker::CloseWindowGraceful(handle, &blockedByElevation)) {
            managedMinimized.erase(handle);
            strip.RequestRefresh();
        } else if (blockedByElevation) {
            strip.ShowNotice(english
                ? L"Elevated window: run Lume as administrator to close it."
                : L"\u7ba1\u7406\u5458\u7a97\u53e3\uff1a\u666e\u901a\u6743\u9650\u65e0\u6cd5\u5173\u95ed\uff0c\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c Lume");
        }
    }

    void CloseGroup(const std::string& groupId) {
        if (groupId.empty() || stopped || !prefs.enabled || options.verification) return;
        std::vector<std::uint64_t> handles;
        for (const auto& group : model.Groups()) {
            if (group.id == groupId) {
                for (const auto& win : group.windows) {
                    if (win.handle) handles.push_back(win.handle);
                }
                break;
            }
        }
        bool anyPosted = false;
        bool anyBlockedByElevation = false;
        for (const auto handle : handles) {
            bool blocked = false;
            if (win_sm::WindowTracker::CloseWindowGraceful(handle, &blocked)) {
                managedMinimized.erase(handle);
                anyPosted = true;
            } else if (blocked) {
                anyBlockedByElevation = true;
            }
        }
        if (anyPosted) {
            strip.RequestRefresh();
        }
        if (anyBlockedByElevation) {
            strip.ShowNotice(english
                ? L"Elevated window: run Lume as administrator to close it."
                : L"\u7ba1\u7406\u5458\u7a97\u53e3\uff1a\u666e\u901a\u6743\u9650\u65e0\u6cd5\u5173\u95ed\uff0c\u8bf7\u4ee5\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c Lume");
        }
    }

    void ExcludeExecutable(const std::string& executable) {
        if (executable.empty() || stopped || applying) return;
        auto next = prefs;
        const std::string normalized = sm::NormalizeExecutableKey(executable);
        if (normalized.empty() || next.excludedExecutables.size() >= sm::MaxExcludedExecutables) return;
        const bool exists = std::any_of(next.excludedExecutables.begin(), next.excludedExecutables.end(),
                                        [&](const std::string& existing) {
                                            return sm::NormalizeExecutableKey(existing) == normalized;
                                        });
        if (!exists) {
            next.excludedExecutables.push_back(normalized);
            const bool saved = Apply(next);
            EmitState(saved, saved);
        }
    }

    bool StartOrUpdateRuntime(const sm::Preferences& value) {
        if (!value.enabled) {
            tracker.Stop();
            strip.Stop();
            model.Clear();
            attentionGroupCounts.clear();
            RestoreManagedWindows();
            return true;
        }
        if (!strip.Running()) {
            if (!strip.Start(value)) return false;
        } else {
            if (!strip.UpdatePreferences(value)) return false;
        }
        if (!options.verification) {
            if (!tracker.Start(strip.Handle())) {
                strip.Stop();
                return false;
            }
        }
        return true;
    }

    bool Restore() {
        if (stopped) return false;
        applying = true;
        const bool ok = StartOrUpdateRuntime(prefs);
        applying = false;
        if (!ok) {
            tracker.Stop();
            strip.Stop();
            error = "runtime";
            return false;
        }
        if (prefs.enabled) SyncWindows();
        return true;
    }

    bool Apply(sm::Preferences next) {
        if (stopped || applying || !sm::Valid(next)) return false;
        applying = true;
        const auto previous = prefs;
        const bool runtimeOk = StartOrUpdateRuntime(next);
        if (!runtimeOk || !store.Save(next)) {
            const bool rollbackOk = StartOrUpdateRuntime(previous);
            error = rollbackOk ? (runtimeOk ? "save" : "runtime") : "rollback";
            applying = false;
            return false;
        }
        prefs = std::move(next);
        loadStatus = "loaded";
        error.clear();
        applying = false;
        if (prefs.enabled) SyncWindows();
        return true;
    }

    std::optional<std::wstring> HandlePage(ui::PageCommand command) {
        if (stopped || applying) return {};
        using ui::PageCommand;
        if (command == PageCommand::Ready) return State();

        auto next = prefs;
        const int cmdNum = static_cast<int>(command);
        if (cmdNum >= static_cast<int>(PageCommand::StageManagerWidthFirst) &&
            cmdNum <= static_cast<int>(PageCommand::StageManagerWidthLast)) {
            next.stripWidth = cmdNum - static_cast<int>(PageCommand::StageManagerWidthFirst) + sm::MinStripWidth;
        } else if (cmdNum >= static_cast<int>(PageCommand::StageManagerMaxCardsFirst) &&
                   cmdNum <= static_cast<int>(PageCommand::StageManagerMaxCardsLast)) {
            next.maxCards = cmdNum - static_cast<int>(PageCommand::StageManagerMaxCardsFirst) + sm::MinMaxCards;
        } else if (cmdNum >= static_cast<int>(PageCommand::StageManagerScreenFirst) &&
                   cmdNum <= static_cast<int>(PageCommand::StageManagerScreenLast)) {
            next.screen = cmdNum - static_cast<int>(PageCommand::StageManagerScreenFirst);
            next.screenIdentity.clear();
        } else {
            switch (command) {
            case PageCommand::StageManagerEnable: next.enabled = true; break;
            case PageCommand::StageManagerDisable: next.enabled = false; break;
            case PageCommand::StageManagerSideLeft: next.side = sm::Side::Left; break;
            case PageCommand::StageManagerSideRight: next.side = sm::Side::Right; break;
            case PageCommand::StageManagerGroupByApp: next.grouping = sm::Grouping::ByApp; break;
            case PageCommand::StageManagerGroupByWindow: next.grouping = sm::Grouping::ByWindow; break;
            case PageCommand::StageManagerMinimizeInactiveOn: next.minimizeInactive = true; break;
            case PageCommand::StageManagerMinimizeInactiveOff:
                next.minimizeInactive = false;
                RestoreManagedWindows();
                break;
            case PageCommand::StageManagerAutoHideOn: next.autoHideOnOverlap = true; break;
            case PageCommand::StageManagerAutoHideOff: next.autoHideOnOverlap = false; break;
            case PageCommand::StageManagerLivePreviewOn:
                next.livePreview = true;
                // Windows pauses rendering of minimized apps; turn off auto-minimize automatically
                // when enabling live preview so background windows keep animating immediately.
                next.minimizeInactive = false;
                RestoreManagedWindows();
                break;
            case PageCommand::StageManagerLivePreviewOff: next.livePreview = false; break;
            case PageCommand::StageManagerReset: {
                const bool keepEnabled = prefs.enabled;
                next = {};
                next.enabled = keepEnabled;
                break;
            }
            default:
                return {};
            }
        }
        const bool saved = Apply(next);
        return State(saved, saved);
    }

    void Shutdown() {
        if (stopped) return;
        stopped = true;
        tracker.Stop();
        strip.Stop();
        model.Clear();
        attentionGroupCounts.clear();
        RestoreManagedWindows();
    }
};

StageManagerSession::StageManagerSession(HINSTANCE instance,
                                         StageManagerSessionOptions options,
                                         Notify notify,
                                         std::function<void()> openSettings,
                                         settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(options), std::move(notify),
                                   std::move(openSettings), files)) {}

StageManagerSession::~StageManagerSession() = default;
bool StageManagerSession::Restore() { return impl_->Restore(); }
std::optional<std::wstring> StageManagerSession::HandlePage(ui::PageCommand command) {
    return impl_->HandlePage(command);
}
std::wstring StageManagerSession::State() const { return impl_->State(); }
bool StageManagerSession::Running() const { return impl_->Running(); }
bool StageManagerSession::Visible() const { return impl_->strip.Visible(); }
int StageManagerSession::MonitorCount() const { return impl_->strip.MonitorCount(); }
std::size_t StageManagerSession::SidebarCount() const { return impl_->model.SidebarCount(); }
const char* StageManagerSession::LivePreviewStatus() const { return impl_->strip.LivePreviewStatus(); }
bool StageManagerSession::LoadFailed() const { return impl_->loadStatus == "failed"; }
const std::string& StageManagerSession::LastError() const { return impl_->error; }
HWND StageManagerSession::Handle() const { return impl_->strip.Handle(); }
const stage_manager::Preferences& StageManagerSession::Snapshot() const { return impl_->prefs; }
bool StageManagerSession::SavePreferences(const stage_manager::Preferences& input) {
    auto next = input;
    if (next.livePreview && !impl_->prefs.livePreview) {
        next.minimizeInactive = false;
        impl_->RestoreManagedWindows();
    } else if (!next.minimizeInactive && impl_->prefs.minimizeInactive) {
        impl_->RestoreManagedWindows();
    }
    const bool saved = impl_->Apply(next);
    impl_->EmitState(true, saved);
    return saved;
}
bool StageManagerSession::SetEnabled(bool enabled) {
    if (impl_->prefs.enabled == enabled && impl_->Running() == enabled) return true;
    auto next = impl_->prefs;
    next.enabled = enabled;
    const bool saved = impl_->Apply(next);
    impl_->EmitState(true, saved);
    return saved;
}
bool StageManagerSession::Reset() {
    const bool keepEnabled = impl_->prefs.enabled;
    stage_manager::Preferences next;
    next.enabled = keepEnabled;
    if (impl_->prefs.minimizeInactive) impl_->RestoreManagedWindows();
    const bool saved = impl_->Apply(next);
    impl_->EmitState(true, saved);
    return saved;
}
bool StageManagerSession::RemoveExcluded(const std::string& executable) {
    const std::string target = stage_manager::NormalizeExecutableKey(executable);
    if (target.empty()) return false;
    auto next = impl_->prefs;
    const auto before = next.excludedExecutables.size();
    next.excludedExecutables.erase(
        std::remove_if(next.excludedExecutables.begin(), next.excludedExecutables.end(),
                       [&](const std::string& existing) {
                           return stage_manager::NormalizeExecutableKey(existing) == target;
                       }),
        next.excludedExecutables.end());
    if (next.excludedExecutables.size() == before) return true;
    const bool saved = impl_->Apply(next);
    impl_->EmitState(true, saved);
    return saved;
}
bool StageManagerSession::ClearExcluded() {
    if (impl_->prefs.excludedExecutables.empty()) return true;
    auto next = impl_->prefs;
    next.excludedExecutables.clear();
    const bool saved = impl_->Apply(next);
    impl_->EmitState(true, saved);
    return saved;
}
void StageManagerSession::SetEnglish(bool english) { impl_->english = english; }
void StageManagerSession::SetStateChangedHandler(std::function<void()> callback) {
    impl_->onStateChanged = std::move(callback);
}
bool StageManagerSession::ActivateAppFromNotification(std::uint64_t hwnd, const std::wstring& executablePath) {
    return impl_->ActivateAppFromNotification(hwnd, executablePath);
}
void StageManagerSession::MarkAppAttention(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount) {
    impl_->MarkAppAttention(hwnd, executablePath, unreadCount);
}
void StageManagerSession::Refresh() { impl_->SyncWindows(); }
void StageManagerSession::Shutdown() { impl_->Shutdown(); }

}  // namespace lume::shell
