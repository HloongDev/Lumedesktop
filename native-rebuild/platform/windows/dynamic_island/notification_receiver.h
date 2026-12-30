#pragma once
#include <windows.h>
#include <memory>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <unordered_set>
#include <utility>

namespace lume::platform::windows {
struct NotificationReceiverOptions {
    bool enabled = false, qq = false, wechat = false, preview = false, allApps = false;
    std::vector<std::string> mutedApps{};
};
struct NotificationReceiverState {
    // QQ: disabled, package-required, access-required, requesting, denied,
    // connected, attention or error. attention is a content-free Shell fallback
    // when notification access or source metadata is unavailable. WeChat:
    // disabled, starting, listening, connected (Windows Toast listener active)
    // or error. A connected listener does not imply that WeChat publishes Toasts.
    std::string qq = "disabled", wechat = "disabled", apps = "disabled";
    bool qqRealtime = false;
};
struct ReceivedIslandNotification {
    std::string source, id;
    std::wstring title, body;
    std::wstring executablePath, appUserModelId;
    std::uint64_t hwnd = 0;
    std::uint32_t unreadCount = 0;  // 0 = unknown, 1..99 = exact count, 100 = 99+
};
// Exact identities only. Matching a display name, a substring, or a window
// title could mistake another program for a messaging application.
bool IsQQNotificationSource(std::wstring_view appUserModelId);
bool IsQQExecutablePath(std::wstring_view path);
bool IsWeChatExecutablePath(std::wstring_view path);
bool IsWeChatNotificationSource(std::wstring_view appUserModelId);
bool IsIgnoredAttentionExecutable(std::wstring_view path);
bool IsMutedNotificationApp(std::string_view source, std::wstring_view executablePath,
                            const std::vector<std::string>& mutedApps);
// Extracts a bounded unread count from standard IM/web-chat window titles
// (e.g. "(3) Discord", "[2条未读] 飞书", "Slack - 4 unread") without matching
// document suffixes like "Report (1)". Returns 0 if absent, 1..99, or 100 for 99+.
std::uint32_t ParseUnreadCountFromWindowTitle(std::wstring_view title);
std::string AppNotificationSourceKey(std::wstring_view executablePath);
std::wstring FriendlyAppDisplayName(std::wstring_view executablePath, std::wstring_view fallbackTitle = {},
                                    bool english = false);
bool MatchesInstalledNotificationApp(std::string_view source, std::wstring_view identity, std::wstring_view target);
enum class QQNotificationAccess { Unspecified, Allowed, Denied, Unavailable };
enum class QQNotificationChannel { Disabled, System, Attention, AccessRequired, Denied, Unavailable };
enum class NotificationOpenOrigin { Popup, History };
// Only existing Windows access can expose notification content. Every other
// state uses content-free Shell attention without requesting permission.
QQNotificationChannel SelectQQNotificationChannel(bool enabled, bool packaged,
                                                   QQNotificationAccess access, bool systemUsable);
// Shared event/snapshot deduplication. Only stable numeric identity metadata is
// retained. At capacity, older creations are dropped rather than replayed.
class QQNotificationDeduplicator final {
public:
    static constexpr std::size_t Capacity = 2048;
    void Reset(std::int64_t listeningSince);
    bool CanAccept(std::uint32_t id, std::int64_t creationTime) const;
    bool Accept(std::uint32_t id, std::int64_t creationTime);
private:
    std::int64_t since_ = 0, discardedThrough_ = 0;
    std::deque<std::pair<std::string, std::int64_t>> order_;
    std::unordered_set<std::string> seen_;
};

class IslandNotificationReceiver final {
public:
    IslandNotificationReceiver();
    ~IslandNotificationReceiver();
    IslandNotificationReceiver(const IslandNotificationReceiver&) = delete;
    IslandNotificationReceiver& operator=(const IslandNotificationReceiver&) = delete;
    void Configure(NotificationReceiverOptions);
    // Optional UI-thread dispatcher. Posts only the cookie (wParam) and zero
    // lParam when notices become pending; never passes notice text or a pointer.
    // Clear the target before destroying its HWND. Drain acknowledges the wake.
    void SetWakeTarget(HWND, UINT message, WPARAM cookie);
    // Compatibility no-op for older callers. No permission UI is opened.
    bool RequestAccess();
    NotificationReceiverState Snapshot() const;
    std::vector<ReceivedIslandNotification> Drain();
    // Both clicks reuse a running instance. History may start a verified
    // application only when it is absent from the current Windows session.
    bool OpenApp(std::string_view source, NotificationOpenOrigin origin = NotificationOpenOrigin::Popup);
    bool OpenAppWindow(std::string_view source,
                       std::wstring_view executablePath,
                       std::uint64_t hwnd = 0,
                       std::wstring_view appUserModelId = {},
                       NotificationOpenOrigin origin = NotificationOpenOrigin::Popup);
    void Shutdown();
private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
    std::thread worker_;
};
}
