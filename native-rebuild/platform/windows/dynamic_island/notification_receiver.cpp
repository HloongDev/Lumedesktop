#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/dynamic_island/notification_text.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/dynamic_island/qq_notification_signal.h"
#include "platform/windows/dynamic_island/qq_tray_activation.h"
#include <windows.h>
#include <appmodel.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <shldisp.h>
#include <wrl/client.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace lume::platform::windows {
namespace {
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using Access = UserNotificationListenerAccessStatus;
constexpr std::size_t MaxPending = 16, MaxBaseline = 1024;
constexpr UINT WakeMessage = WM_APP + 0x361;
bool Same(const NotificationReceiverOptions& a, const NotificationReceiverOptions& b) {
    return a.enabled == b.enabled && a.qq == b.qq && a.wechat == b.wechat &&
        a.preview == b.preview && a.mail == b.mail;
}
bool PackageIdentity() {
    UINT32 length = 0;
    return GetCurrentPackageFullName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}
std::wstring Lower(std::wstring_view value) {
    std::wstring result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return result;
}
std::wstring Executable(HWND window) {
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (!processId || processId == GetCurrentProcessId()) return {};
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) return {};
    wchar_t path[32768]; DWORD length = static_cast<DWORD>(std::size(path));
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
    CloseHandle(process);
    return ok ? std::wstring(path, length) : std::wstring{};
}
bool ApplicationWindow(HWND window, std::string_view source) {
    if (!IsWindow(window) || GetAncestor(window, GA_ROOT) != window) return false;
    const auto path = Executable(window);
    if (source == "wechat") return IsWeChatExecutablePath(path);
    if (source == "mail") return IsMailMasterExecutablePath(path);
    return source == "qq" && IsQQExecutablePath(path);
}
// An application can be running without any top-level window (tray, startup,
// or another desktop). Failure to enumerate is not evidence that it exited.
bool ApplicationAbsent(std::string_view source) {
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) return false;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool absent = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            const auto matches = source == "qq" ? IsQQExecutablePath(entry.szExeFile) :
                source == "wechat" ? IsWeChatExecutablePath(entry.szExeFile) :
                source == "mail" && IsMailMasterExecutablePath(entry.szExeFile);
            if (!matches) continue;
            DWORD candidate = 0;
            if (!ProcessIdToSessionId(entry.th32ProcessID, &candidate) || candidate == session) {
                CloseHandle(snapshot);
                return false;
            }
        } while (Process32NextW(snapshot, &entry));
        absent = GetLastError() == ERROR_NO_MORE_FILES;
    }
    CloseHandle(snapshot);
    return absent;
}

// QQ NT keeps several hidden Chromium windows with the same caption. Only
// consider resizable main frames for tray restore; never show a helper window.
int HiddenQQFrameRank(HWND window) {
    wchar_t name[64]{}, title[16]{};
    if (!GetClassNameW(window, name, 64)) return 0;
    if (!wcscmp(name, L"TXGuiFoundation")) return (GetWindowLongPtrW(window, GWL_STYLE) & WS_MINIMIZEBOX) ? 1 : 0;
    if (wcscmp(name, L"Chrome_WidgetWin_1") || !GetWindowTextW(window, title, 16) ||
        _wcsicmp(title, L"QQ")) return 0;
    constexpr LONG_PTR frame = WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    if ((GetWindowLongPtrW(window, GWL_STYLE) & frame) != frame) return 0;
    MINMAXINFO limits{};
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(window, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&limits),
            SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 60, &result)) return 0;
    // Preloaded auxiliary windows often have no minimum size. A maximized
    // client must not lose to a larger, invisible preview on another monitor.
    const auto dpi = GetDpiForWindow(window);
    if (!dpi || limits.ptMinTrackSize.x <= 0 || limits.ptMinTrackSize.y <= 0) return 0;
    return MulDiv(limits.ptMinTrackSize.x, 96, static_cast<int>(dpi));
}
struct AppWindowSearch {
    std::string_view source;
    HWND best = nullptr;
    DWORD pid = 0;
    bool visible = false;
    int rank = 0;
    static BOOL CALLBACK Visit(HWND window, LPARAM data) {
        auto& self = *reinterpret_cast<AppWindowSearch*>(data);
        const bool shown = IsWindowVisible(window) != FALSE;
        if ((!shown && (self.source != "qq" || self.visible)) || GetWindow(window, GW_OWNER) ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) ||
            !ApplicationWindow(window, self.source)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(window, &pid)) return TRUE;
        const int rank = shown ? 1 : HiddenQQFrameRank(window);
        if (rank <= 0 || (self.best && shown == self.visible && rank <= self.rank)) return TRUE;
        if (!IsWindowEnabled(window) && GetLastActivePopup(window) == window) return TRUE;
        self.best = window;
        self.pid = pid;
        self.visible = shown;
        self.rank = rank;
        return !shown;
    }
    bool Matches(HWND window) const {
        DWORD current = 0;
        return GetWindowThreadProcessId(window, &current) && current == pid && ApplicationWindow(window, source);
    }
    bool RestoreMinimized(HWND window) const {
        if (!IsIconic(window)) return true;
        // Use the application's restore command before requesting foreground.
        // A posted SW_SHOW / SW_RESTORE alone can expose a stale Chromium frame.
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(window, WM_SYSCOMMAND, SC_RESTORE, 0,
                SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 250, &result)) return false;
        return Matches(window) && IsWindowVisible(window) && !IsIconic(window);
    }
    bool Restore() const {
        if (!Matches(best)) return false;
        // A tray-hidden QQ is not an iconic window. Let its tray handler
        // restore its own view hierarchy; never force the outer HWND visible.
        if (!IsWindowVisible(best))
            return source == "qq" && IsWindowEnabled(best) && qq_tray::RequestOpen(best, pid);
        if (!RestoreMinimized(best)) return false;
        HWND target = GetLastActivePopup(best);
        if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target) ||
            GetAncestor(target, GA_ROOTOWNER) != best || !Matches(target) ||
            (GetWindowLongPtrW(target, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)))
            target = best;
        if (!IsWindowEnabled(target) || !IsWindowVisible(target) || !RestoreMinimized(target)) return false;
        if (GetForegroundWindow() == target || SetForegroundWindow(target)) return true;
        return SetWindowPos(target, HWND_TOP, 0, 0, 0, 0,
            SWP_ASYNCWINDOWPOS | SWP_NOMOVE | SWP_NOSIZE) != FALSE;
    }
};
struct ShellProperty {
    VARIANT value{};
    ~ShellProperty() { VariantClear(&value); }
    std::wstring Read(FolderItem2& item, const wchar_t* name) {
        const auto key = SysAllocString(name);
        if (!key) return {};
        const auto result = item.ExtendedProperty(key, &value);
        SysFreeString(key);
        if (FAILED(result) || value.vt != VT_BSTR || !value.bstrVal) return {};
        return std::wstring(value.bstrVal, SysStringLen(value.bstrVal));
    }
};
bool OpenInstalledApp(std::string_view source) {
    using Microsoft::WRL::ComPtr;
    // Use the same per-user application entries that Windows Start exposes.
    // Resolve the target locally since the copied notification contains no launch data.
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return false;
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    CLSID shellClass{};
    ComPtr<IShellDispatch> shell;
    if (FAILED(CLSIDFromProgID(L"Shell.Application", &shellClass)) ||
        FAILED(CoCreateInstance(shellClass, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&shell)))) return false;
    ShellProperty name;
    name.value.vt = VT_BSTR;
    name.value.bstrVal = SysAllocString(L"shell:AppsFolder");
    ComPtr<Folder> directory;
    ComPtr<FolderItems> items;
    long count = 0;
    if (!name.value.bstrVal || FAILED(shell->NameSpace(name.value, &directory)) || !directory ||
        FAILED(directory->Items(&items)) || !items || FAILED(items->get_Count(&count))) return false;
    for (long i = 0; i < count && i < 4096; ++i) {
        VARIANT index{};
        index.vt = VT_I4;
        index.lVal = i;
        ComPtr<FolderItem> item;
        ComPtr<FolderItem2> properties;
        if (FAILED(items->Item(index, &item)) || !item || FAILED(item.As(&properties))) continue;
        const auto identity = ShellProperty{}.Read(*properties.Get(), L"System.AppUserModel.ID");
        // MailMaster 的普通 Win32 快捷方式可能没有 AUMID；mail 来源只按目标路径匹配，
        // 所以不要求 identity 非空。
        if (source != "mail" && (identity.empty() || (source == "qq" && !IsQQNotificationSource(identity)))) continue;
        const auto target = ShellProperty{}.Read(*properties.Get(), L"System.Link.TargetParsingPath");
        if (!MatchesInstalledNotificationApp(source, identity, target)) continue;
        const auto attributes = GetFileAttributesW(target.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        VARIANT defaultVerb{};
        defaultVerb.vt = VT_ERROR;
        defaultVerb.scode = DISP_E_PARAMNOTFOUND;
        // The app might have started while AppsFolder was being enumerated.
        // MailMaster may keep a tray-only process without a top-level window,
        // so its shell entry is also allowed to activate an existing instance.
        return (source == "mail" || ApplicationAbsent(source)) && SUCCEEDED(properties->InvokeVerb(defaultVerb));
    }
    return false;
}
std::string AccessName(Access access) {
    return access == Access::Allowed ? "connected" : access == Access::Denied ? "denied" : "access-required";
}
}

bool IsQQNotificationSource(std::wstring_view identity) {
    // QQ's desktop shortcut registers this exact AppUserModelID. Other QQ
    // products, arbitrary Tencent identities and display names are excluded.
    return identity == L"QQ";
}
bool IsQQExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767) return false;
    const auto slash = path.find_last_of(L"\\/");
    return Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1)) == L"qq.exe";
}
bool IsWeChatExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767) return false;
    const auto slash = path.find_last_of(L"\\/");
    const auto name = Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1));
    return name == L"wechat.exe" || name == L"weixin.exe";
}
bool IsWeChatNotificationSource(std::wstring_view identity) {
    // Legacy WeChat desktop toast identities are based on the Tencent
    // Start-menu entry, not a display name. Match the product-specific
    // executable suffix while excluding arbitrary "WeChat.exe" identities.
    if (identity.empty() || identity.size() > 32767 ||
        identity.find_first_of(L":<>|\"*?\r\n", 2) != std::wstring_view::npos ||
        identity.find(L'\0') != std::wstring_view::npos) return false;
    const auto value = Lower(identity);
    constexpr std::wstring_view weixin = L"\\tencent\\weixin\\weixin.exe";
    constexpr std::wstring_view wechat = L"\\tencent\\wechat\\wechat.exe";
    const auto endsWith = [&](std::wstring_view suffix) {
        return value.size() >= suffix.size() &&
            value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    const bool filePath = value.size() >= 3 &&
        ((value[0] >= L'a' && value[0] <= L'z') && value[1] == L':' && value[2] == L'\\');
    constexpr std::wstring_view programFiles = L"{6d809377-6af0-444b-8957-a3773f02200e}";
    constexpr std::wstring_view programFilesX86 = L"{7c5a40ef-a0fb-4bfc-874a-c0f2e0b9fa8e}";
    const auto startsWithAppId = [&](std::wstring_view prefix) {
        return value.size() > prefix.size() && value.compare(0, prefix.size(), prefix) == 0 &&
            (value[prefix.size()] == L'\\' || value[prefix.size()] == L'/');
    };
    const bool programFilesAppId = startsWithAppId(programFiles) || startsWithAppId(programFilesX86);
    return (filePath || programFilesAppId) && (endsWith(weixin) || endsWith(wechat));
}
bool IsMailMasterExecutablePath(std::wstring_view path) {
    if (path.empty() || path.size() > 32767) return false;
    const auto slash = path.find_last_of(L"\\/");
    return Lower(path.substr(slash == std::wstring_view::npos ? 0 : slash + 1)) == L"mailmaster.exe";
}
bool IsMailMasterNotificationSource(std::wstring_view identity) {
    // NetEase MailMaster desktop shortcuts use either an executable-path AUMID
    // or a product-specific package-style identity. Accept only those forms,
    // never a display name or an arbitrary executable named MailMaster.
    if (identity.empty() || identity.size() > 32767 ||
        identity.find_first_of(L":<>|\"*?\r\n", 2) != std::wstring_view::npos ||
        identity.find(L'\0') != std::wstring_view::npos) return false;
    const auto value = Lower(identity);
    const auto slash = value.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        if (value.substr(slash + 1) != L"mailmaster.exe") return false;
        return value.find(L"\\netease\\mailmaster\\") != std::wstring::npos ||
            value.find(L"\\mailmaster\\") != std::wstring::npos;
    }
    if (value == L"mailmaster" || value == L"netease.mailmaster") return true;
    constexpr std::wstring_view prefix = L"netease.mailmaster.";
    if (value.size() <= prefix.size() || value.compare(0, prefix.size(), prefix) != 0) return false;
    return std::all_of(value.begin() + static_cast<std::ptrdiff_t>(prefix.size()), value.end(), [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'.' || c == L'_' || c == L'-';
    });
}
bool MatchesInstalledNotificationApp(std::string_view source, std::wstring_view identity, std::wstring_view target) {
    // A desktop shortcut has an absolute local executable target. Accept a
    // DOS path and reject notification URLs, arguments and remote shares.
    if (target.size() < 4 || target.size() > 32767 || target[1] != L':' || target[2] != L'\\' ||
        !((target[0] >= L'A' && target[0] <= L'Z') || (target[0] >= L'a' && target[0] <= L'z')) ||
        target.find_first_of(L":<>|\"*?\r\n", 2) != std::wstring_view::npos ||
        target.find(L'\0') != std::wstring_view::npos || identity.find(L'\0') != std::wstring_view::npos)
        return false;
    if (source == "qq") return IsQQNotificationSource(identity) && IsQQExecutablePath(target);
    if (source == "mail") return IsMailMasterNotificationSource(target);
    return source == "wechat" && IsWeChatExecutablePath(target) && Lower(identity) == Lower(target);
}
QQNotificationChannel SelectQQNotificationChannel(bool enabled, bool /*packaged*/,
                                                  QQNotificationAccess access, bool systemUsable) {
    if (!enabled) return QQNotificationChannel::Disabled;
    if (access == QQNotificationAccess::Allowed && systemUsable) return QQNotificationChannel::System;
    // Shell attention reports no notification text. It remains usable without
    // requesting or overriding Windows notification-listener permission.
    return QQNotificationChannel::Attention;
}
void QQNotificationDeduplicator::Reset(std::int64_t listeningSince) {
    since_ = listeningSince; discardedThrough_ = 0; order_.clear(); seen_.clear();
}
bool QQNotificationDeduplicator::CanAccept(std::uint32_t id, std::int64_t creationTime) const {
    if (creationTime < since_ || creationTime <= discardedThrough_) return false;
    const auto key = std::to_string(id) + ":" + std::to_string(creationTime);
    if (seen_.count(key)) return false;
    return order_.size() < Capacity || creationTime > std::max(discardedThrough_, order_.front().second);
}
bool QQNotificationDeduplicator::Accept(std::uint32_t id, std::int64_t creationTime) {
    if (!CanAccept(id, creationTime)) return false;
    const auto key = std::to_string(id) + ":" + std::to_string(creationTime);
    if (order_.size() == Capacity) {
        discardedThrough_ = std::max(discardedThrough_, order_.front().second);
        seen_.erase(order_.front().first); order_.pop_front();
        if (creationTime <= discardedThrough_) return false;
    }
    seen_.insert(key); order_.emplace_back(key, creationTime); return true;
}

struct IslandNotificationReceiver::Impl : std::enable_shared_from_this<Impl> {
    mutable std::mutex mutex;
    std::condition_variable wake;
    NotificationReceiverOptions options;
    NotificationReceiverState state;
    std::deque<ReceivedIslandNotification> pending;
    struct NotificationEvent { std::uint32_t id; std::uint64_t generation; ULONGLONG arrived; bool removed; };
    std::deque<NotificationEvent> notificationEvents;
    std::unordered_set<std::uint32_t> removedNotificationIds;
    std::deque<std::uint32_t> removedNotificationOrder;
    std::int64_t listeningSince = 0;
    HWND wakeTarget = nullptr;
    UINT wakeTargetMessage = 0;
    WPARAM wakeTargetCookie = 0;
    bool wakePosted = false;
    std::atomic<bool> stopped{false}, dirty{false};
    std::atomic<DWORD> threadId{0};
    std::uint64_t generation = 0;
    const bool packaged = PackageIdentity();
    bool done = false;
    bool qqAttention = false, qqDenied = false, qqAccessAllowed = false;
    UINT shellMessage = 0;
    ULONGLONG lastWechat = 0, lastWechatToast = 0, lastQQ = 0;
    ULONGLONG pendingWechatAttentionDue = 0;
    std::string pendingWechatAttentionId;
    std::deque<std::string> failures;
    // These objects are confined to the existing receiver thread.
    QQNotificationSignal qqSignal;
    QQNotificationPairs qqPairs;
    // Worker-only hints. Notification IDs are opaque: no correctness, identity
    // or deduplication decision depends on their order.
    std::uint32_t latestToastId = 0;
    std::int64_t latestToastTime = 0, qqPreviewRequested = 0, latestQQPreview = 0;
    void ObserveToast(std::uint32_t id, std::int64_t created) {
        if (created > latestToastTime) { latestToastId = id; latestToastTime = created; }
    }

    void Failure(const char* stage, HRESULT code) {
        char value[16]{};
        std::snprintf(value, sizeof(value), "0x%08lX", static_cast<unsigned long>(code));
        const auto detail = std::string("stage=") + stage + " hr=" + value;
        if (std::find(failures.begin(), failures.end(), detail) != failures.end()) return;
        if (failures.size() == 16) failures.pop_front();
        failures.push_back(detail);
        // Do not record notification contents, titles, identities or exception text.
        diag::Log("island-receiver", detail + " packaged=" + (packaged ? "true" : "false"));
    }

    void Wake() {
        wake.notify_all();
        if (const auto id = threadId.load()) PostThreadMessageW(id, WakeMessage, 0, 0);
    }
    void PostPendingWake() {
        // The caller holds mutex. PostMessage is asynchronous: shutdown can
        // clear this target under the same lock without ever waiting on the UI.
        if (!stopped && !pending.empty() && wakeTarget && wakeTargetMessage && !wakePosted)
            wakePosted = PostMessageW(wakeTarget, wakeTargetMessage, wakeTargetCookie, 0) != FALSE;
    }
    void Queue(ReceivedIslandNotification notice) {
        const bool empty = pending.empty();
        if (pending.size() == MaxPending) pending.pop_front();
        pending.push_back(std::move(notice));
        if (empty) PostPendingWake();
    }
    static std::string SignalId(std::int64_t stamp) { return "qq:signal:" + std::to_string(stamp); }
    void OnQQSignal(std::uint64_t expected) {
        const auto stamp = qqSignal.Consume();
        if (!stamp) return;
        const auto now = winrt::clock::now().time_since_epoch().count();
        std::lock_guard lock(mutex);
        if (stopped || generation != expected || !options.enabled || !options.qq || qqDenied || !qqAccessAllowed ||
            stamp < listeningSince || stamp > now + 10000000 || now - stamp > 300000000) return;
        // The timestamp contains no message. With previews on, only a readable
        // Toast may start a capsule, even if the system query takes seconds.
        if (options.preview) qqPreviewRequested = stamp;
        else if (!qqPairs.Signal(stamp)) Queue({"qq", SignalId(stamp), {}, {}});
        dirty = true;
    }
    void ClearSource(std::string_view source) {
        pending.erase(std::remove_if(pending.begin(), pending.end(), [source](const auto& notice) {
            return notice.source == source;
        }), pending.end());
        if (pending.empty()) wakePosted = false;
    }
    void Attention(HWND window) {
        NotificationReceiverOptions current;
        bool allowQQ;
        { std::lock_guard lock(mutex); current = options; allowQQ = qqAttention; }
        if (!current.enabled) return;
        const bool qq = current.qq && allowQQ && ApplicationWindow(window, "qq");
        if (!qq && (!current.wechat || !ApplicationWindow(window, "wechat"))) return;
        // An attention event means only that the app requested attention. It
        // is not a message count and provides no access to chat text.
        const auto now = GetTickCount64();
        std::lock_guard lock(mutex);
        if (stopped || !options.enabled || (qq ? !options.qq || !qqAttention : !options.wechat)) return;
        if (qq && options.preview && qqAccessAllowed) { dirty = true; return; }
        auto& last = qq ? lastQQ : lastWechat;
        if (last && now - last < 30000) return;
        last = now;
        const auto source = qq ? "qq" : "wechat";
        // The Shell hook may report the same event after Windows already
        // delivered its readable Toast. Keep it active as a fallback, but
        // avoid displaying a duplicate generic alert for a recent Toast.
        if (!qq && lastWechatToast && now - lastWechatToast < 3000) return;
        if (!qq) {
            // Give the richer Toast event a short window to arrive before
            // falling back to a content-free Shell reminder.
            pendingWechatAttentionDue = now + 900;
            pendingWechatAttentionId = "wechat:attention:" + std::to_string(now);
            if (options.preview && qqAccessAllowed) dirty = true;
            return;
        }
        Queue({source, std::string(source) + ":attention:" + std::to_string(now), {}, {}});
    }
    void FlushWechatAttention(ULONGLONG completedReadStarted = 0) {
        const auto now = GetTickCount64();
        std::lock_guard lock(mutex);
        if (!pendingWechatAttentionDue || now < pendingWechatAttentionDue) return;
        // A query started before the flash cannot establish that the Toast
        // has no preview. Give a fresh snapshot the first opportunity.
        if (options.preview && qqAccessAllowed && completedReadStarted < pendingWechatAttentionDue - 900 &&
            now - pendingWechatAttentionDue < 20000) return;
        if (!stopped && options.enabled && options.wechat &&
            (!lastWechatToast || now - lastWechatToast >= 3000))
            Queue({"wechat", std::move(pendingWechatAttentionId), {}, {}});
        pendingWechatAttentionId.clear();
        pendingWechatAttentionDue = 0;
    }
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == self->shellMessage && wparam == HSHELL_FLASH) self->Attention(reinterpret_cast<HWND>(lparam));
        return DefWindowProcW(window, message, wparam, lparam);
    }
    HWND CreateAttentionWindow() {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW type{}; type.lpfnWndProc = WindowProc; type.hInstance = instance;
        type.lpszClassName = L"LumeIslandNotificationReceiver";
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
        shellMessage = RegisterWindowMessageW(L"SHELLHOOK");
        const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP,
                                            0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (window && shellMessage && RegisterShellHookWindow(window)) return window;
        if (window) DestroyWindow(window);
        return nullptr;
    }
    template<class Operation> bool Complete(Operation const& operation, std::uint64_t expected,
                                            const std::function<void()>& processEvents) {
        // No unbounded WinRT .get(): a wedged notification service must not
        // hold shutdown or keep an old subscription alive forever.
        const auto deadline = GetTickCount64() + 10000;
        while (operation.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
            if (stopped || GetTickCount64() >= deadline) { operation.Cancel(); return false; }
            {
                std::unique_lock lock(mutex);
                if (generation != expected) { lock.unlock(); operation.Cancel(); return false; }
                wake.wait_for(lock, std::chrono::milliseconds(50));
            }
            // A slow Windows notification query must not hold WeChat shell
            // attention events behind it for the duration of the query.
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message != WakeMessage) { TranslateMessage(&message); DispatchMessageW(&message); }
            }
            if (qqSignal.Handle() && WaitForSingleObject(qqSignal.Handle(), 0) == WAIT_OBJECT_0)
                OnQQSignal(expected);
            if (processEvents) processEvents();
            // The Toast snapshot can be slow. Keep the taskbar fallback live
            // while it runs instead of delaying WeChat alerts until it ends.
            FlushWechatAttention();
        }
        return operation.Status() == winrt::Windows::Foundation::AsyncStatus::Completed;
    }
    static ReceivedIslandNotification Notice(UserNotification const& notification, std::string_view source,
                                               std::uint32_t id, std::int64_t created, bool preview) {
        ReceivedIslandNotification notice{std::string(source), std::string(source) + ":" + std::to_string(id) + ":" + std::to_string(created), {}, {}};
        if (preview) {
          try {
            const auto binding = notification.Notification().Visual().GetBinding(KnownNotificationBindings::ToastGeneric());
            if (binding) {
                const auto elements = binding.GetTextElements();
                const auto count = std::min<std::uint32_t>(8, elements.Size());
                std::vector<std::wstring> lines;
                for (std::uint32_t i = 0; i < count; ++i) {
                    const auto text = elements.GetAt(i).Text();
                    lines.emplace_back(text.c_str(), std::min<std::size_t>(512, text.size()));
                }
                SetNotificationPreview(notice, lines);
            }
          } catch (...) { notice.title.clear(); notice.body.clear(); }
        }
        return notice;
    }
    void InvalidateQQEvents(std::uint64_t expected, bool denied) {
        std::lock_guard lock(mutex);
        if (generation != expected) return;
        latestToastId = 0; latestToastTime = qqPreviewRequested = 0;
        notificationEvents.clear(); removedNotificationIds.clear(); removedNotificationOrder.clear();
        ClearSource("qq"); ClearSource("wechat"); ClearSource("mail"); qqAttention = false; qqAccessAllowed = false;
        state.qqRealtime = false;
        if (denied) { qqDenied = true; state.qq = "denied"; }
        else if (state.qq != "requesting") state.qq = "access-required";
    }
    // A single delivery gate for events, the timestamp fast path and snapshots.
    // In particular, do not consume a key while Windows is still filling in text.
    void DeliverToast(UserNotification const& notification, std::string_view source,
                      std::uint32_t id, std::int64_t created, std::uint64_t expected,
                      QQNotificationDeduplicator& seen) {
        const bool qq = source == "qq";
        const bool wechat = source == "wechat";
        const auto active = [&] {
            const bool wanted = qq ? options.qq : wechat ? options.wechat : options.mail;
            return !stopped && generation == expected && options.enabled && qqAccessAllowed && !qqDenied &&
                wanted && !removedNotificationIds.count(id);
        };
        bool preview;
        {
            std::lock_guard lock(mutex);
            // The island coalesces by app. An older item from a slow snapshot
            // must not replace a more recent QQ message delivered directly.
            if (!active() || (qq && created < latestQQPreview) || !seen.CanAccept(id, created)) return;
            preview = options.preview;
        }
        auto notice = Notice(notification, source, id, created, preview);
        if (preview && notice.body.empty()) return;
        std::lock_guard lock(mutex);
        if (!active() || !seen.Accept(id, created)) return;
        if (qq) {
            if (preview) latestQQPreview = created;
            // With previews disabled an earlier content-free signal suffices.
            if (!preview && qqSignal.Handle() && qqPairs.Preview(created)) return;
        } else if (wechat) {
            lastWechatToast = GetTickCount64();
            pendingWechatAttentionDue = 0;
            pendingWechatAttentionId.clear();
        }
        Queue(std::move(notice));
    }
    void ReadSignalledQQ(UserNotificationListener const& listener, std::uint64_t expected,
                         QQNotificationDeduplicator& seen) {
        if (!qqPreviewRequested || !latestToastId || !listener) return;
        const auto stamp = std::exchange(qqPreviewRequested, 0);
        // Some desktop builds reject NotificationChanged and take seconds to
        // return a list. Try nearby IDs only on an authorized QQ wake. Missing,
        // non-sequential and recycled IDs all fall back to normal synchronization.
        const auto base = latestToastId;
        const auto until = GetTickCount64() + 600;
        const auto access = listener.GetAccessStatus();
        if (access != Access::Allowed) { InvalidateQQEvents(expected, access == Access::Denied); return; }
        for (std::uint32_t step = 1; step <= 24 && step <= UINT32_MAX - base && GetTickCount64() < until; ++step) {
            {
                std::lock_guard lock(mutex);
                if (stopped || generation != expected || !options.enabled || !options.qq ||
                    !options.preview || !qqAccessAllowed || qqDenied) return;
            }
            try {
                const auto item = listener.GetNotification(base + step);
                if (!item || item.Id() != base + step) continue;
                const auto created = item.CreationTime().time_since_epoch().count();
                if (created < stamp - 10000000 || created > stamp + 10000000) continue;
                const auto info = item.AppInfo();
                if (!info || !IsQQNotificationSource(info.AppUserModelId())) continue;
                ObserveToast(base + step, created);
                DeliverToast(item, "qq", base + step, created, expected, seen);
                return;
            } catch (const winrt::hresult_error& error) {
                if (error.code() == E_ACCESSDENIED) throw;
                if (error.code() != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) return;
            }
        }
    }
    void ProcessEvents(UserNotificationListener const& listener, const NotificationReceiverOptions current,
                       std::uint64_t expected, QQNotificationDeduplicator& qqDeduplicator,
                       QQNotificationDeduplicator& wechatDeduplicator, QQNotificationDeduplicator& mailDeduplicator) {
        std::deque<NotificationEvent> events;
        {
            std::lock_guard lock(mutex);
            if (stopped || expected != generation || !options.enabled || (!options.qq && !options.wechat && !options.mail)) return;
            events.swap(notificationEvents);
        }
        if (events.empty()) return;
        try {
            const auto access = listener.GetAccessStatus();
            if (access != Access::Allowed) { InvalidateQQEvents(expected, access == Access::Denied); dirty = true; return; }
        } catch (...) { dirty = true; return; }
        for (const auto& event : events) {
            if (event.generation != expected) continue;
            const auto qqPrefix = "qq:" + std::to_string(event.id) + ":";
            const auto wechatPrefix = "wechat:" + std::to_string(event.id) + ":";
            const auto mailPrefix = "mail:" + std::to_string(event.id) + ":";
            if (event.removed) {
                std::lock_guard lock(mutex);
                if (generation == expected) {
                    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const auto& notice) {
                        return notice.id.compare(0, qqPrefix.size(), qqPrefix) == 0 ||
                               notice.id.compare(0, wechatPrefix.size(), wechatPrefix) == 0 ||
                               notice.id.compare(0, mailPrefix.size(), mailPrefix) == 0;
                    }), pending.end());
                    if (pending.empty()) wakePosted = false;
                }
                continue;
            }
            try {
                const auto notification = listener.GetNotification(event.id);
                if (!notification) continue;
                const auto info = notification.AppInfo();
                if (!info) continue;
                const auto identity = info.AppUserModelId();
                const std::string_view source = IsQQNotificationSource(identity) ? "qq" :
                    IsWeChatNotificationSource(identity) ? "wechat" :
                    IsMailMasterNotificationSource(identity) ? "mail" : std::string_view{};
                const bool sourceEnabled = source == "qq" ? current.qq :
                    source == "wechat" ? current.wechat : current.mail;
                if (source.empty() || !sourceEnabled) continue;
                auto& deduplicator = source == "qq" ? qqDeduplicator :
                    source == "wechat" ? wechatDeduplicator : mailDeduplicator;
                const auto created = notification.CreationTime().time_since_epoch().count();
                DeliverToast(notification, source, event.id, created, expected, deduplicator);
            } catch (const winrt::hresult_error& error) {
                // A dismissed toast can disappear before GetNotification. It
                // is not an error that warrants replaying a full snapshot.
                if (error.code() == E_ACCESSDENIED) { InvalidateQQEvents(expected, true); dirty = true; return; }
            } catch (...) { dirty = true; }
        }
    }
    bool ReadNotifications(UserNotificationListener const& listener, const NotificationReceiverOptions current,
                           std::uint64_t expected, QQNotificationDeduplicator& qqDeduplicator,
                           QQNotificationDeduplicator& wechatDeduplicator, QQNotificationDeduplicator& mailDeduplicator,
                           bool eventsAvailable, const char*& stage) {
        stage = "snapshot-request";
        const auto operation = listener.GetNotificationsAsync(NotificationKinds::Toast);
        const auto fastEvents = [&] {
            if (eventsAvailable) ProcessEvents(listener, current, expected, qqDeduplicator, wechatDeduplicator, mailDeduplicator);
            else if (qqPreviewRequested) ReadSignalledQQ(listener, expected, qqDeduplicator);
        };
        fastEvents();
        stage = "snapshot-wait";
        if (!Complete(operation, expected, fastEvents)) {
            const auto code = operation.Status() == winrt::Windows::Foundation::AsyncStatus::Error
                ? operation.ErrorCode() : winrt::hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            throw winrt::hresult_error(code);
        }
        stage = "snapshot-results";
        const auto notifications = operation.GetResults();
        const auto access = listener.GetAccessStatus();
        if (access != Access::Allowed) { InvalidateQQEvents(expected, access == Access::Denied); return false; }
        std::size_t examined = 0, matchingExamined = 0;
        stage = "snapshot-enumerate";
        for (const auto& notification : notifications) {
            if (++examined > 4096) break;
            if (eventsAvailable) ProcessEvents(listener, current, expected, qqDeduplicator, wechatDeduplicator, mailDeduplicator);
            try {
            const auto id = notification.Id();
            const auto created = notification.CreationTime().time_since_epoch().count();
            ObserveToast(id, created);
            stage = "snapshot-app-info";
            const auto info = notification.AppInfo();
            stage = "snapshot-app-id";
            if (!info) continue;
            const auto identity = info.AppUserModelId();
            const std::string_view source = IsQQNotificationSource(identity) ? "qq" :
                IsWeChatNotificationSource(identity) ? "wechat" :
                IsMailMasterNotificationSource(identity) ? "mail" : std::string_view{};
            const bool sourceEnabled = source == "qq" ? current.qq :
                source == "wechat" ? current.wechat : current.mail;
            if (source.empty() || !sourceEnabled) continue;
            if (++matchingExamined > MaxBaseline) break;
            auto& deduplicator = source == "qq" ? qqDeduplicator :
                source == "wechat" ? wechatDeduplicator : mailDeduplicator;
            stage = "snapshot-metadata";
            DeliverToast(notification, source, id, created, expected, deduplicator);
            } catch (const winrt::hresult_error& error) {
                if (error.code() == E_ACCESSDENIED) throw;
                // One desktop toast without AppInfo must not disconnect the
                // subscription or hide subsequent, identifiable QQ toasts.
                // Never read text from a notification whose source is unknown.
                Failure(stage, error.code());
            }
        }
        if (!eventsAvailable && qqPreviewRequested) ReadSignalledQQ(listener, expected, qqDeduplicator);
        std::lock_guard lock(mutex);
        if (stopped || expected != generation || !options.enabled || (!options.qq && !options.wechat && !options.mail)) return false;
        return qqAccessAllowed;
    }
    void Run() {
        threadId = GetCurrentThreadId();
        MSG message{}; PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
        bool apartment = false;
        try { winrt::init_apartment(winrt::apartment_type::multi_threaded); apartment = true; } catch (...) {}
        UserNotificationListener listener{nullptr};
        winrt::event_token subscription{}; bool subscribed = false, eventsUnavailable = false;
        QQNotificationDeduplicator qqDeduplicator, wechatDeduplicator, mailDeduplicator;
        HWND attentionWindow = nullptr;
        std::uint64_t observed = ~std::uint64_t{0};
        ULONGLONG nextRead = 0, nextAttentionAttempt = 0;
        auto channel = QQNotificationChannel::Disabled;
        for (;;) {
            NotificationReceiverOptions current; std::uint64_t expected; std::int64_t listenSince;
            {
                std::unique_lock lock(mutex);
                if (!options.enabled || (!options.qq && !options.wechat && !options.mail)) {
                    // Tear down before sleeping as well as after a pump. A
                    // disable can arrive between the last pump and this lock.
                    lock.unlock();
                    qqSignal.Close();
                    if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr; }
                    if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                    listener = nullptr;
                    const auto now = winrt::clock::now().time_since_epoch().count();
                    qqDeduplicator.Reset(now); wechatDeduplicator.Reset(now); mailDeduplicator.Reset(now);
                    lock.lock();
                    wake.wait(lock, [this] { return stopped || (options.enabled && (options.qq || options.wechat || options.mail)); });
                }
                if (stopped) break;
                current = options; expected = generation; listenSince = listeningSince;
            }
            if (observed != expected) {
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                qqDeduplicator.Reset(listenSince); wechatDeduplicator.Reset(listenSince); mailDeduplicator.Reset(listenSince);
                qqSignal.Close();
                qqPairs = {};
                latestToastId = 0; latestToastTime = qqPreviewRequested = latestQQPreview = 0;
                nextRead = 0; nextAttentionAttempt = 0; observed = expected; lastWechat = lastWechatToast = lastQQ = 0;
                eventsUnavailable = false;
                failures.clear();
            }
            FlushWechatAttention();
            if (current.wechat && !attentionWindow && GetTickCount64() >= nextAttentionAttempt) {
                nextAttentionAttempt = GetTickCount64() + 30000;
                attentionWindow = CreateAttentionWindow();
            }
            if (current.wechat) {
                std::lock_guard lock(mutex);
                if (expected == generation && state.wechat == "starting")
                    state.wechat = attentionWindow ? "listening" : "error";
            }
            if (!current.qq && !current.wechat && !current.mail) {
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                listener = nullptr;
                const auto now = winrt::clock::now().time_since_epoch().count();
                qqDeduplicator.Reset(now); wechatDeduplicator.Reset(now); mailDeduplicator.Reset(now);
                std::lock_guard lock(mutex);
                channel = QQNotificationChannel::Disabled;
                if (expected == generation) {
                    state.qq = "disabled"; state.qqRealtime = false; qqAttention = false;
                    state.wechat = "disabled"; state.mail = "disabled";
                }
            } else if (!apartment) {
                channel = current.qq
                    ? SelectQQNotificationChannel(true, packaged, QQNotificationAccess::Unavailable, false)
                    : QQNotificationChannel::Disabled;
            } else {
                if (subscribed && listener) ProcessEvents(listener, current, expected, qqDeduplicator, wechatDeduplicator, mailDeduplicator);
                if (dirty.exchange(false) || GetTickCount64() >= nextRead) {
                const auto readStarted = GetTickCount64();
                nextRead = readStarted + 5000;
                    auto observedAccess = QQNotificationAccess::Unavailable;
                    bool snapshotUsable = false;
                const char* stage = "listener-current";
                try {
                    if (!listener) listener = UserNotificationListener::Current();
                    stage = "access-status";
                    const auto access = listener.GetAccessStatus();
                    observedAccess = access == Access::Allowed ? QQNotificationAccess::Allowed :
                        access == Access::Denied ? QQNotificationAccess::Denied : QQNotificationAccess::Unspecified;
                    {
                        std::lock_guard lock(mutex);
                        if (expected == generation) {
                            qqDenied = access == Access::Denied;
                            qqAccessAllowed = access == Access::Allowed;
                            if (state.qq != "requesting" && access != Access::Allowed) state.qq = AccessName(access);
                        }
                        if (access != Access::Allowed) {
                            ClearSource("qq"); ClearSource("wechat"); ClearSource("mail");
                            notificationEvents.clear(); state.qqRealtime = false;
                        }
                    }
                    if (access == Access::Allowed) {
                        if (!subscribed && !eventsUnavailable) {
                            const std::weak_ptr<Impl> weak = shared_from_this();
                            try {
                                subscription = listener.NotificationChanged([weak, expected](auto&&, UserNotificationChangedEventArgs const& args) noexcept {
                                    try {
                                        const auto kind = args.ChangeKind();
                                        if (kind != UserNotificationChangedKind::Added && kind != UserNotificationChangedKind::Removed) return;
                                        if (const auto self = weak.lock()) {
                                            const auto id = args.UserNotificationId();
                                            {
                                                std::lock_guard lock(self->mutex);
                                                if (self->stopped || self->generation != expected || !self->options.enabled ||
                                                    (!self->options.qq && !self->options.wechat && !self->options.mail) ||
                                                    (self->options.qq && self->qqDenied && !self->options.wechat && !self->options.mail)) return;
                                                const bool removed = kind == UserNotificationChangedKind::Removed;
                                                if (removed) {
                                                    if (!self->removedNotificationIds.count(id)) {
                                                        if (self->removedNotificationOrder.size() == 64) {
                                                            self->removedNotificationIds.erase(self->removedNotificationOrder.front());
                                                            self->removedNotificationOrder.pop_front();
                                                        }
                                                        self->removedNotificationIds.insert(id); self->removedNotificationOrder.push_back(id);
                                                    }
                                                    const auto qqPrefix = "qq:" + std::to_string(id) + ":";
                                                    const auto wechatPrefix = "wechat:" + std::to_string(id) + ":";
                                                    const auto mailPrefix = "mail:" + std::to_string(id) + ":";
                                                    self->pending.erase(std::remove_if(self->pending.begin(), self->pending.end(), [&](const auto& notice) {
                                                        return notice.id.compare(0, qqPrefix.size(), qqPrefix) == 0 ||
                                                               notice.id.compare(0, wechatPrefix.size(), wechatPrefix) == 0 ||
                                                               notice.id.compare(0, mailPrefix.size(), mailPrefix) == 0;
                                                    }), self->pending.end());
                                                    if (self->pending.empty()) self->wakePosted = false;
                                                } else {
                                                    self->removedNotificationIds.erase(id);
                                                    self->removedNotificationOrder.erase(std::remove(self->removedNotificationOrder.begin(), self->removedNotificationOrder.end(), id), self->removedNotificationOrder.end());
                                                }
                                                // Supersede duplicate additions; a removal also cancels
                                                // additions not yet passed to GetNotification.
                                                self->notificationEvents.erase(std::remove_if(self->notificationEvents.begin(), self->notificationEvents.end(),
                                                    [id](const auto& event) { return event.id == id; }), self->notificationEvents.end());
                                                if (self->notificationEvents.size() == 64) { self->notificationEvents.pop_front(); self->dirty = true; }
                                                self->notificationEvents.push_back({id, expected, GetTickCount64(), removed});
                                            }
                                            self->Wake();
                                        }
                                    } catch (...) {}
                                });
                                subscribed = true;
                            } catch (...) { eventsUnavailable = true; Failure("subscribe", winrt::to_hresult()); }
                        }
                        if (current.qq && eventsUnavailable && !qqSignal.Handle()) {
                            qqSignal.Open(HKEY_CURRENT_USER,
                                LR"(Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\QQ)");
                        }
                        stage = "snapshot";
                        snapshotUsable = ReadNotifications(listener, current, expected, qqDeduplicator,
                                                           wechatDeduplicator, mailDeduplicator, subscribed, stage);
                        if (snapshotUsable) FlushWechatAttention(readStarted);
                        channel = current.qq
                            ? SelectQQNotificationChannel(true, packaged, observedAccess, snapshotUsable)
                            : QQNotificationChannel::Disabled;
                        // Some desktop environments allow the public snapshot
                        // API but reject the change event. Keep that working
                        // channel with bounded, content-filtered synchronization.
                        const auto finished = GetTickCount64();
                        nextRead = eventsUnavailable ? std::max(readStarted + 1000, finished + 100) : finished + 5000;
                    } else {
                        qqSignal.Close();
                        qqPairs = {};
                        latestToastId = 0; latestToastTime = qqPreviewRequested = 0;
                        if (subscribed) { listener.NotificationChanged(subscription); subscribed = false; }
                        const auto now = winrt::clock::now().time_since_epoch().count();
                        qqDeduplicator.Reset(now); wechatDeduplicator.Reset(now); mailDeduplicator.Reset(now);
                        channel = current.qq
                            ? SelectQQNotificationChannel(true, packaged, observedAccess, false)
                            : QQNotificationChannel::Disabled;
                    }
                } catch (...) {
                    const auto code = winrt::to_hresult();
                    Failure(stage, code);
                    if (code == E_ACCESSDENIED) {
                        qqSignal.Close();
                        qqPairs = {};
                        observedAccess = QQNotificationAccess::Denied;
                        InvalidateQQEvents(expected, true);
                        const auto now = winrt::clock::now().time_since_epoch().count();
                        qqDeduplicator.Reset(now); wechatDeduplicator.Reset(now); mailDeduplicator.Reset(now);
                    }
                    if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                    listener = nullptr;
                    // A transient timeout must not move the baseline past an unread message.
                    { std::lock_guard lock(mutex); if (expected == generation) { notificationEvents.clear(); state.qqRealtime = false; } }
                    channel = current.qq
                        ? SelectQQNotificationChannel(true, packaged, observedAccess, false)
                        : QQNotificationChannel::Disabled;
                    nextRead = GetTickCount64() + 5000;
                }
                }
            }
            // Keep the Shell hook active even when the listener is connected:
            // a client can have toast access without actually publishing
            // Windows toasts. Recent verified WeChat toasts suppress duplicate
            // Shell flashes in Attention().
            const bool attentionWanted = current.wechat ||
                (current.qq && channel == QQNotificationChannel::Attention);
            if (attentionWanted) {
                if (!attentionWindow && GetTickCount64() >= nextAttentionAttempt) {
                    nextAttentionAttempt = GetTickCount64() + 30000;
                    attentionWindow = CreateAttentionWindow();
                }
            } else if (attentionWindow) {
                DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr;
            }
            {
                std::lock_guard lock(mutex);
                if (expected == generation) {
                    const bool wechatToastListening = current.wechat && apartment && listener && qqAccessAllowed;
                    const bool mailToastListening = current.mail && apartment && listener && qqAccessAllowed;
                    if (current.qq && qqDenied) channel = QQNotificationChannel::Attention;
                    state.qqRealtime = channel == QQNotificationChannel::System && subscribed && qqAccessAllowed;
                    qqAttention = channel == QQNotificationChannel::Attention;
                    if (current.wechat) state.wechat = !attentionWindow && !wechatToastListening ? "error" :
                        wechatToastListening ? "connected" : "listening";
                    if (current.mail) state.mail = !mailToastListening ? "error" : "connected";
                    if (state.qq != "requesting") {
                        switch (channel) {
                        case QQNotificationChannel::Disabled: state.qq = "disabled"; break;
                        case QQNotificationChannel::System: state.qq = "connected"; break;
                        case QQNotificationChannel::Denied: state.qq = "denied"; ClearSource("qq"); break;
                        case QQNotificationChannel::AccessRequired: state.qq = "access-required"; break;
                        case QQNotificationChannel::Attention: state.qq = attentionWindow ? "attention" : "package-required"; break;
                        default: state.qq = "error"; ClearSource("qq"); break;
                        }
                    }
                }
            }
            // Shell notifications are event driven. The five-second QQ sync
            // repairs a missed change event and rechecks permission revocation.
            DWORD waitMilliseconds = 500;
            if ((current.qq || current.wechat || current.mail) && apartment) {
                const auto now = GetTickCount64();
                waitMilliseconds = nextRead > now ? static_cast<DWORD>(std::min<ULONGLONG>(500, nextRead - now)) : 0;
            }
            const HANDLE signal = qqSignal.Handle();
            const auto result = MsgWaitForMultipleObjectsEx(signal ? 1 : 0, signal ? &signal : nullptr,
                (current.qq || current.wechat || current.mail) && apartment && dirty.load() ? 0 : waitMilliseconds, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (signal && result == WAIT_OBJECT_0) OnQQSignal(expected);
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message != WakeMessage) { TranslateMessage(&message); DispatchMessageW(&message); }
            }
            // Disabling must destroy listeners before going back to idle.
            bool inactive;
            { std::lock_guard lock(mutex); inactive = !options.enabled || (!options.qq && !options.wechat && !options.mail); }
            if (inactive) {
                qqSignal.Close();
                if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); attentionWindow = nullptr; }
                if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} subscribed = false; }
                listener = nullptr;
                const auto now = winrt::clock::now().time_since_epoch().count();
                qqDeduplicator.Reset(now); wechatDeduplicator.Reset(now); mailDeduplicator.Reset(now);
            }
        }
        qqSignal.Close();
        if (attentionWindow) { DeregisterShellHookWindow(attentionWindow); DestroyWindow(attentionWindow); }
        if (subscribed) { try { listener.NotificationChanged(subscription); } catch (...) {} }
        listener = nullptr;
        if (apartment) winrt::uninit_apartment();
        { std::lock_guard lock(mutex); pending.clear(); notificationEvents.clear(); state.qqRealtime = false; wakePosted = false; done = true; }
        wake.notify_all(); threadId = 0;
    }
};

IslandNotificationReceiver::IslandNotificationReceiver() : impl_(std::make_shared<Impl>()), worker_([self = impl_] { self->Run(); }) {}
IslandNotificationReceiver::~IslandNotificationReceiver() { Shutdown(); }
void IslandNotificationReceiver::Configure(NotificationReceiverOptions next) {
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopped || Same(impl_->options, next)) return;
        impl_->options = next; ++impl_->generation; impl_->pending.clear(); impl_->notificationEvents.clear(); impl_->wakePosted = false; impl_->qqAttention = false;
        impl_->pendingWechatAttentionDue = 0; impl_->pendingWechatAttentionId.clear();
        impl_->removedNotificationIds.clear(); impl_->removedNotificationOrder.clear();
        impl_->listeningSince = winrt::clock::now().time_since_epoch().count();
        impl_->state.qqRealtime = false; impl_->qqAccessAllowed = false;
        impl_->state.qq = !next.enabled || !next.qq ? "disabled" : "access-required";
        impl_->state.wechat = !next.enabled || !next.wechat ? "disabled" : "starting";
        impl_->state.mail = !next.enabled || !next.mail ? "disabled" : "starting";
    }
    impl_->Wake();
}
void IslandNotificationReceiver::SetWakeTarget(HWND target, UINT message, WPARAM cookie) {
    std::lock_guard lock(impl_->mutex);
    if (impl_->stopped) return;
    if (impl_->wakeTarget != target || impl_->wakeTargetMessage != message || impl_->wakeTargetCookie != cookie)
        impl_->wakePosted = false;
    impl_->wakeTarget = target;
    impl_->wakeTargetMessage = target ? message : 0;
    impl_->wakeTargetCookie = target ? cookie : 0;
    impl_->PostPendingWake();
}
bool IslandNotificationReceiver::RequestAccess() {
    // Retained for older callers; production never launches consent UI.
    return false;
}
NotificationReceiverState IslandNotificationReceiver::Snapshot() const {
    std::lock_guard lock(impl_->mutex); return impl_->state;
}
std::vector<ReceivedIslandNotification> IslandNotificationReceiver::Drain() {
    std::lock_guard lock(impl_->mutex);
    std::vector<ReceivedIslandNotification> result;
    result.reserve(impl_->pending.size());
    while (!impl_->pending.empty()) { result.push_back(std::move(impl_->pending.front())); impl_->pending.pop_front(); }
    impl_->wakePosted = false;
    return result;
}
bool IslandNotificationReceiver::OpenApp(std::string_view source, NotificationOpenOrigin origin) {
    if (source != "qq" && source != "wechat" && source != "mail") return false;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopped) return false;
        const bool enabled = source == "qq" ? impl_->options.qq :
            source == "wechat" ? impl_->options.wechat : impl_->options.mail;
        if (origin == NotificationOpenOrigin::Popup && (!impl_->options.enabled || !enabled)) return false;
    }
    AppWindowSearch search{source};
    EnumWindows(AppWindowSearch::Visit, reinterpret_cast<LPARAM>(&search));
    if (search.best) return search.Restore();
    if (source == "mail") return OpenInstalledApp(source);
    return origin == NotificationOpenOrigin::History && ApplicationAbsent(source) && OpenInstalledApp(source);
}
void IslandNotificationReceiver::Shutdown() {
    if (!impl_ || !worker_.joinable()) return;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->stopped = true; ++impl_->generation; impl_->pending.clear(); impl_->state = {}; impl_->qqAttention = false;
        impl_->notificationEvents.clear();
        impl_->wakeTarget = nullptr; impl_->wakeTargetMessage = 0; impl_->wakeTargetCookie = 0; impl_->wakePosted = false;
    }
    impl_->Wake();
    bool done;
    { std::unique_lock lock(impl_->mutex); done = impl_->wake.wait_for(lock, std::chrono::milliseconds(750), [this] { return impl_->done; }); }
    // The worker owns shared state and never calls the UI. A broken system
    // service therefore cannot block closing Lume or use a destroyed session.
    if (done) worker_.join(); else worker_.detach();
}
}
