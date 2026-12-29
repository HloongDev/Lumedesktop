#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_app_identity.h"
#include "platform/windows/dock/dock_animation_targets.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/windows_settings.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propkey.h>
#include <exdisp.h>
#include <shldisp.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>

namespace lume::platform::windows::dock_sources {
namespace {
std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) result = raw;
    CoTaskMemFree(raw);
    return result;
}
bool EndsWithLnk(const std::wstring& path) {
    return path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".lnk") == 0;
}
std::wstring ImagePath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(process, 0, path.data(), &size) != FALSE;
    CloseHandle(process);
    if (!ok) return {};
    path.resize(size);
    return path;
}
std::wstring HostedImage(HWND frame, DWORD hostPid, std::string& appId) {
    if (appId == OrganizerPathKey(OrganizerUtf8(WindowsSettingsAppId))) return WindowsSettingsImage();
    // The frame host itself must never be used as the app's launch target.
    struct Search { DWORD host; std::string& appId; std::wstring image; } search{hostPid, appId, {}};
    EnumChildWindows(frame, [](HWND child, LPARAM data) -> BOOL {
        auto& result = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (!pid || pid == result.host) return TRUE;
        auto image = ImagePath(pid);
        if (image.empty()) return TRUE;
        const auto id = dock_identity::WindowAppId(child, pid);
        if (_wcsicmp(image.c_str(), WindowsSettingsImage().c_str()) &&
            (id.empty() || (!result.appId.empty() && id != result.appId))) return TRUE;
        if (result.appId.empty()) result.appId = id;
        result.image = std::move(image);
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.image;
}
std::wstring Description(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return {};
    std::vector<unsigned char> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Translation { WORD language, codePage; }* translations = nullptr;
    UINT bytes = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &bytes) ||
        bytes < sizeof(Translation)) return {};
    for (const auto* field : {L"FileDescription", L"ProductName"}) {
        wchar_t query[96]{};
        swprintf_s(query, L"\\StringFileInfo\\%04x%04x\\%s", translations[0].language, translations[0].codePage, field);
        wchar_t* value = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&value), &length) && value && length > 1)
            return std::wstring(value, wcsnlen(value, length));
    }
    return {};
}
bool NeedsExplorerLocationResolution(const std::string& executable) {
    const auto path = OrganizerWide(executable);
    if (path.empty()) return true;
    const std::filesystem::path target(path);
    const auto extension = target.extension().wstring();
    if (_wcsicmp(extension.c_str(), L".exe") != 0) return true;
    // File Explorer windows represent folders rather than explorer.exe, so
    // keep resolving them when the Dock target is Explorer itself.
    return _wcsicmp(target.filename().c_str(), L"explorer.exe") == 0;
}
bool VisibleSurface(HWND window) {
    if (!IsWindowVisible(window)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) {
        // Keep the same Dock item while its real window is hidden behind
        // the Genie surface. Shell cloaks (e.g. another desktop) still win.
        return cloaked == DWM_CLOAKED_APP && GetPropW(window,window_ids::AnimationOwnerProperty);
    }
    if (IsIconic(window)) return true;
    RECT rect{};
    return GetWindowRect(window, &rect) && rect.right - rect.left > 1 && rect.bottom - rect.top > 1;
}
// Filter the entire ownership chain: a splash, helper or hidden frame is
// not a usable representative for the app's only visible dialog.
bool RepresentedByOwner(HWND frame, DWORD process) {
    if ((GetWindowLongPtrW(frame, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return true;
    HWND current = frame;
    for (int remaining = 16; remaining > 0; --remaining) {
        current = GetWindow(current, GW_OWNER);
        if (!current) return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(current, &pid);
        if (pid != process || current == frame) return true;
        if (!VisibleSurface(current)) continue;
        const auto style = GetWindowLongPtrW(current, GWL_EXSTYLE);
        if (style & WS_EX_APPWINDOW) return true;
        if (style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) continue;
        if (GetWindowTextLengthW(current) && !GetWindow(current, GW_OWNER)) return true;
    }
    return true;
}
bool TaskbarWindow(HWND window) {
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId() || !VisibleSurface(window)) return false;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    bool lone = false;
    if (!(extended & WS_EX_APPWINDOW)) {
        if (extended & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        if (GetWindow(window, GW_OWNER)) {
            if (RepresentedByOwner(window, pid)) return false;
            lone = true;
        }
    }
    if (!lone && !GetWindowTextLengthW(window)) return false;
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    for (const auto* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(name, shell)) return false;
    return true;
}
using Microsoft::WRL::ComPtr;
struct Window {
    HWND handle;
    std::string key, target, name;
    std::string program, programKey;  // image path; Explorer folders keep the folder as key/target
    bool explorer;
    std::string appId;
};
// Remember only frames minimized together by the Dock. A window brought back
// separately through a preview or the taskbar leaves the group.
struct HiddenFrame {
    HWND frame;
    DWORD pid, tid;
    bool StillHidden() const {
        DWORD current = 0;
        return GetWindowThreadProcessId(frame, &current) == tid && current == pid &&
               (IsIconic(frame) || GetPropW(frame, window_ids::AnimationOwnerProperty));
    }
};
thread_local std::vector<HiddenFrame> hiddenFrames;

// Prefer a positive identity across all windows. Some normal Win32 shortcuts
// publish an ID only on the link; the executable is then the only join key.
struct WindowMatch {
    std::string key;
    const std::string& id;
    MatchScope scope;
    bool pathFallback, explorerPin;
    WindowMatch(const std::vector<Window>& windows, const std::string& path, const std::string& requested, MatchScope from)
        : key(PathKey(path)), id(requested), scope(from), pathFallback(false), explorerPin(false) {
        const auto target = OrganizerWide(path);
        const auto file = std::filesystem::path(target);
        const auto extension = file.extension().wstring();
        if (extension.size() == 4 && _wcsicmp(extension.c_str(), L".exe") == 0 &&
            _wcsicmp(file.filename().c_str(), L"explorer.exe") == 0) {
            // Folder windows report explorer.exe as their image even though
            // their key is the open folder. Any File Explorer pin or group
            // (including the shell AppUserModelID pin) owns all of them.
            explorerPin = true;
            return;
        }
        if (scope == MatchScope::Running || id.empty() || std::any_of(windows.begin(), windows.end(),
                [&](const auto& w) { return w.appId == id; })) return;
        pathFallback = !_wcsicmp(extension.c_str(), L".exe") &&
                       !dock_identity::SharedHost(target);
    }
    bool operator()(const Window& w) const {
        if (explorerPin && w.explorer && w.programKey == key) return true;
        if (id.empty()) return w.key == key && (scope == MatchScope::Pin || w.appId.empty());
        return w.appId == id || (pathFallback && w.appId.empty() && w.key == key);
    }
};

void ResolveExplorerLocations(std::vector<Window>& windows) {
    std::map<HWND, Window*> explorer;
    for (auto& window : windows)
        if (window.explorer) explorer.emplace(window.handle, &window);
    if (explorer.empty()) return;
    ComPtr<IShellWindows> shell;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                               IID_PPV_ARGS(&shell)))) return;
    long count = 0;
    if (FAILED(shell->get_Count(&count))) return;
    std::map<HWND, std::pair<const wchar_t*, std::string>> locations;
    for (long index = 0; index < count; ++index) {
        VARIANT item{};
        item.vt = VT_I4;
        item.lVal = index;
        ComPtr<IDispatch> entry;
        ComPtr<IWebBrowserApp> browser;
        SHANDLE_PTR handle = 0;
        if (shell->Item(item, &entry) != S_OK || !entry || FAILED(entry.As(&browser)) ||
            FAILED(browser->get_HWND(&handle))) continue;
        const HWND frame = GetAncestor(reinterpret_cast<HWND>(handle), GA_ROOT);
        const auto found = explorer.find(frame);
        if (found == explorer.end()) continue;
        ComPtr<IServiceProvider> services;
        ComPtr<IShellBrowser> shellBrowser;
        HWND tab = nullptr;
        if (SUCCEEDED(entry.As(&services)) &&
            SUCCEEDED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&shellBrowser))) &&
            SUCCEEDED(shellBrowser->GetWindow(&tab)) && tab && !IsWindowVisible(tab)) continue;
        auto [candidate, unique] = locations.try_emplace(frame);
        if (!unique) {
            candidate->second = {};
            continue;
        }
        ComPtr<IDispatch> document;
        ComPtr<IShellFolderViewDual> view;
        ComPtr<Folder> folder;
        ComPtr<Folder2> folderDetails;
        ComPtr<FolderItem> location;
        if (FAILED(browser->get_Document(&document)) || !document || FAILED(document.As(&view)) ||
            FAILED(view->get_Folder(&folder)) || !folder || FAILED(folder.As(&folderDetails)) ||
            FAILED(folderDetails->get_Self(&location)) || !location) continue;
        BSTR path = nullptr;
        location->get_Path(&path);
        const auto* system = path ? DockShellLocation(path) : nullptr;
        SysFreeString(path);
        if (!system) continue;
        BSTR name = nullptr;
        location->get_Name(&name);
        candidate->second = {system, name ? OrganizerUtf8(name) : std::string{}};
        SysFreeString(name);
    }
    for (auto& [frame, location] : locations) {
        if (!location.first || location.second.empty()) continue;
        auto& window = *explorer.at(frame);
        window.target = OrganizerUtf8(location.first);
        window.key = PathKey(window.target);
        window.appId.clear();
        window.name = std::move(location.second);
    }
}

std::vector<Window> Windows(bool resolveExplorerLocations = true) {
    hiddenFrames.erase(std::remove_if(hiddenFrames.begin(), hiddenFrames.end(),
        [](const auto& entry) { return !entry.StillHidden(); }), hiddenFrames.end());
    std::vector<Window> windows;
    struct Enumeration {
        std::vector<Window>& rows;
        std::map<DWORD, std::wstring> images;
        std::map<DWORD, std::string> packageIds;
    } context{windows, {}, {}};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<Enumeration*>(data);
        if (!TaskbarWindow(window)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        auto found = state.images.find(pid);
        if (found == state.images.end()) found = state.images.emplace(pid, ImagePath(pid)).first;
        const auto& process = found->second;
        const bool hosted = _wcsicmp(std::filesystem::path(process).filename().c_str(), L"ApplicationFrameHost.exe") == 0;
        auto id = dock_identity::WindowAppId(window, pid, &state.packageIds);
        const auto image = hosted ? HostedImage(window, pid, id) : process;
        if (image.empty()) return TRUE;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(image));
        if (!normalized) return TRUE;
        const bool explorer = _wcsicmp(std::filesystem::path(image).filename().c_str(), L"explorer.exe") == 0;
        wchar_t name[64]{};
        if (explorer) GetClassNameW(window, name, ARRAYSIZE(name));
        const auto key = PathKey(*normalized);
        state.rows.push_back({window, key, *normalized, {},
                              *normalized, key,
                              explorer && (wcscmp(name, L"CabinetWClass") == 0 || wcscmp(name, L"ExploreWClass") == 0),
                              explorer ? std::string{} : std::move(id)});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    if (resolveExplorerLocations) ResolveExplorerLocations(windows);
    return windows;
}
}  // namespace

std::string PathKey(std::string_view path) { return OrganizerPathKey(path); }
std::string SearchKey(std::string_view text) { return OrganizerSearchKey(text); }
bool IsWindowsSettings(const std::string& path) {
    return !WindowsSettingsImage().empty() && _wcsicmp(OrganizerWide(path).c_str(), WindowsSettingsImage().c_str()) == 0;
}

std::vector<std::string> DesktopPaths() {
    std::vector<std::string> paths;
    for (const auto& folder : {KnownFolder(FOLDERID_Desktop), KnownFolder(FOLDERID_PublicDesktop)}) {
        if (folder.empty()) continue;
        std::error_code error;
        for (std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, error), end;
             !error && it != end; it.increment(error)) {
            const auto path = it->path().wstring();
            const DWORD attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)))
                continue;
            if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(path))) paths.push_back(*normalized);
        }
    }
    return paths;
}

std::string ShortcutTarget(const std::string& path, std::string* appId) {
    if (appId) appId->clear();
    const auto wide = OrganizerWide(path);
    if (!EndsWithLnk(wide)) return path;
    IShellLinkW* link = nullptr;
    std::string result = path;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
            wchar_t target[MAX_PATH * 4]{};
            const bool loaded = SUCCEEDED(file->Load(wide.c_str(), STGM_READ));
            if (loaded && appId) *appId = dock_identity::ShortcutAppId(link);
            if (loaded && SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0]) {
                if (!dock_identity::RequiresShortcut(link, target)) {
                    if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(target))) result = *normalized;
                }
            } else if (loaded) {
                PIDLIST_ABSOLUTE id = nullptr;
                if (SUCCEEDED(link->GetIDList(&id)) && id) {
                    PWSTR parsing = nullptr;
                    if (SUCCEEDED(SHGetNameFromIDList(id, SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing)
                        if (const auto* location = DockShellLocation(parsing)) result = OrganizerUtf8(location);
                    CoTaskMemFree(parsing);
                }
                CoTaskMemFree(id);
            }
            file->Release();
        }
        link->Release();
    }
    return result;
}

std::vector<dock::RunningApp> RunningApps() {
    // Windows() is top-down Z-order and changes whenever a window is
    // activated. Assign each executable a stable first-seen sequence instead,
    // so the Dock does not reshuffle running icons on every foreground change.
    static std::map<std::string, std::uint64_t> firstSeen;
    static std::uint64_t nextSequence = 1;
    std::vector<std::pair<std::uint64_t, dock::RunningApp>> ordered;
    std::map<std::string, std::size_t> seen;
    const auto windows = Windows();
    for (const auto& window : windows) {
        // Every File Explorer folder window is the same program: one Dock
        // icon stands for all of them, while each window stays individually
        // addressable as a preview tile.
        const auto group = window.explorer ? "exe:" + window.programKey :
            window.appId.empty() ? window.key : "id:" + window.appId;
        const auto [entry, first] = seen.emplace(group, ordered.size());
        if (!first) {
            ordered[entry->second].second.windows.push_back(reinterpret_cast<std::uint64_t>(window.handle));
            continue;
        }
        auto sequence = firstSeen.find(group);
        if (sequence == firstSeen.end()) {
            if (firstSeen.size() > 512) {
                firstSeen.clear();
                nextSequence = 1;
            }
            sequence = firstSeen.emplace(group, nextSequence++).first;
        }
        const auto frontWindow = reinterpret_cast<std::uint64_t>(window.handle);
        const auto& executable = window.explorer ? window.program : window.target;
        if (!window.explorer && !window.name.empty()) {
            ordered.push_back({sequence->second, {executable, window.name, false, frontWindow, {frontWindow}}});
            continue;
        }
        // Version resources are file reads; the Dock refreshes every few seconds.
        static std::map<std::string, std::wstring> descriptions;
        auto cached = descriptions.find(executable);
        if (cached == descriptions.end()) {
            if (descriptions.size() > 512) descriptions.clear();
            cached = descriptions.emplace(executable, Description(OrganizerWide(executable))).first;
        }
        const auto& name = cached->second;
        dock::RunningApp app{executable, name.empty() ? dock::EntryName(executable) : OrganizerUtf8(name), false, frontWindow, {frontWindow}};
        app.appId = window.explorer ? std::string{} : window.appId;
        app.sharedHost = dock_identity::SharedHost(OrganizerWide(executable));
        ordered.push_back({sequence->second, std::move(app)});
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const auto& left, const auto& right) { return left.first < right.first; });
    std::vector<dock::RunningApp> apps;
    apps.reserve(ordered.size());
    for (auto& entry : ordered) apps.push_back(std::move(entry.second));
    return apps;
}

std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable, const std::string& appId, MatchScope scope) {
    const auto windows = Windows();
    const WindowMatch matches(windows, executable, appId, scope);
    // Each window keeps the place it first appeared in while it exists, so
    // thumbnails do not reshuffle when windows are activated.
    static std::map<HWND, std::uint64_t> since;
    static std::uint64_t nextSequence = 1;
    std::vector<std::pair<std::uint64_t, dock::ProgramWindow>> ordered;
    std::map<HWND, std::uint64_t> still;
    for (const auto& window : windows) {
        const auto found = since.find(window.handle);
        const auto sequence = found != since.end() ? found->second : nextSequence++;
        still[window.handle] = sequence;
        if ((!executable.empty() && !matches(window)) || ordered.size() >= 48) continue;
        wchar_t title[256]{};
        GetWindowTextW(window.handle, title, 256);
        ordered.push_back({sequence, {window.program, OrganizerUtf8(title), reinterpret_cast<std::uint64_t>(window.handle),
                                      IsIconic(window.handle) != FALSE}});
    }
    since = std::move(still);
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<dock::ProgramWindow> result;
    for (auto& entry : ordered) result.push_back(std::move(entry.second));
    return result;
}
std::vector<dock::ProgramWindow> ProgramWindows() { return ProgramWindowsFor({}); }

namespace {
// A restore command can block the Dock's UI thread until the target is
// foreground. Remember the handoff, so input queued before it finished
// cannot turn into a request to minimize the newly restored window.
struct ClickGuard {
    HWND window = nullptr;
    HWND popup = nullptr;
    ULONGLONG finished = 0;
};
thread_local ClickGuard lastHandoff, lastRestore;

bool BringForward(HWND window, bool animateActivation = false);
bool MinimizeFromDock(HWND window, bool animate) {
    // A foreign-thread ShowWindow can minimize without a transition on the window's GUI thread.
    if (animate && PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    return ShowWindowAsync(window, SW_MINIMIZE) != FALSE;
}
bool ShowSibling(HWND window, int command, ULONGLONG deadline) {
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(window, &pid);
    if (!tid || !IsWindowEnabled(window) || !IsWindowVisible(window)) return false;
    const auto now = GetTickCount64();
    if (deadline > now) {
        const auto message = dock_animation::GroupSiblingMessage();
        if (message) SendMessageTimeoutW(window, message, command, static_cast<LPARAM>(GetTickCount()),
            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, static_cast<UINT>(std::min<ULONGLONG>(40, deadline - now)), nullptr);
    }
    DWORD current = 0;
    if (GetWindowThreadProcessId(window, &current) != tid || current != pid ||
        (IsIconic(window) != FALSE) != (command == SW_SHOWNOACTIVATE)) return false;
    return ShowWindowAsync(window, command) != FALSE;
}
}
bool FocusWindow(std::uint64_t handle) {
    const auto window = reinterpret_cast<HWND>(handle);
    return IsWindow(window) && BringForward(window);
}

HWND MinimizeCandidate(HWND foreground) {
    if (!foreground || !IsWindowVisible(foreground) || !IsWindowEnabled(foreground) || IsIconic(foreground) ||
        GetPropW(foreground, window_ids::AnimationOwnerProperty)) return nullptr;
    return foreground;
}

HWND MinimizeCandidate(HWND foreground, DWORD pressedAt) {
    const auto now = GetTickCount64();
    const auto queued = [&](const ClickGuard& guard) {
        return (foreground == guard.window || foreground == guard.popup) &&
               now - guard.finished <= static_cast<DWORD>(now) - pressedAt;
    };
    if (queued(lastHandoff) || queued(lastRestore)) return nullptr;
    return MinimizeCandidate(foreground);
}

bool ActivateWindow(std::uint64_t handle, bool animateActivation, Activation click) {
    const auto window = reinterpret_cast<HWND>(handle);
    if (!VisibleSurface(window)) return false;
    if (click.foreground == window && IsWindowEnabled(window) && !IsIconic(window)) {
        // An activation already in progress counts as handled. In particular a
        // pinned shortcut must not fall back to starting a second instance.
        if (click.pressed != window || !MinimizeCandidate(window)) return true;
        return MinimizeFromDock(window, animateActivation);
    }
    return BringForward(window, animateActivation);
}

namespace {
HWND ActivationTarget(HWND window) {
    const bool modal = !IsWindowEnabled(window);
    const auto usable = [=](HWND popup) {
        if (!popup || popup == window || !IsWindowEnabled(popup) || !VisibleSurface(popup)) return false;
        const auto style = GetWindowLongPtrW(popup, GWL_EXSTYLE);
        // A floating palette can remain the last active popup long after
        // the user left the app. A modal tool dialog is different: its
        // owner cannot accept input until the dialog is dismissed.
        if ((style & WS_EX_NOACTIVATE) || (!modal && (style & WS_EX_TOOLWINDOW))) return false;
        return IsIconic(popup) || MonitorFromWindow(popup, MONITOR_DEFAULTTONULL) != nullptr;
    };
    HWND popup = GetLastActivePopup(window);
    if (usable(popup)) return popup;
    if (modal && usable(popup = GetWindow(window, GW_ENABLEDPOPUP))) return popup;
    return window;
}

bool Restore(HWND window) {
    if (!IsIconic(window)) return true;
    // Run restoration on the application's GUI thread even with animation
    // disabled. A timed-out command can still complete; do not replay it or
    // block the Dock in a synchronous ShowWindow on the same thread.
    SetLastError(ERROR_SUCCESS);
    const auto sent = SendMessageTimeoutW(window, WM_SYSCOMMAND, SC_RESTORE, 0,
                                          SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 250, nullptr);
    const auto error = GetLastError();
    if (!IsWindow(window)) return false;
    if (!IsIconic(window)) return true;
    if (sent || error == ERROR_ACCESS_DENIED) ShowWindowAsync(window, SW_RESTORE);
    return false;
}

bool InFront(HWND window, HWND target) {
    const auto front = GetForegroundWindow();
    return front && !IsIconic(window) && !IsIconic(front) &&
           (front == target || front == window || GetAncestor(front, GA_ROOTOWNER) == window);
}

bool BringForward(HWND window, bool animateActivation) {
    if (!VisibleSurface(window)) return false;
    HWND target = ActivationTarget(window);
    const bool restoring = IsIconic(window) || IsIconic(target);
    const bool incoming = restoring || GetForegroundWindow() != target;
    if (animateActivation && incoming) {
        // Prepare both minimized and background windows before their native activation.
        SendMessageTimeoutW(window, dock_animation::ActivatedMessage(), 0, 0, SMTO_ABORTIFHUNG, 200, nullptr);
    }
    if (!Restore(window)) return false;
    // Restoring the owner can cause the OS to show its owned dialog again.
    target = ActivationTarget(window);
    if (!IsWindowEnabled(target) || (target != window && !Restore(target))) return false;
    // An actual restore must guard queued clicks even on a non-input
    // desktop where Windows refuses to transfer foreground ownership.
    if (restoring) lastRestore = {window, target, GetTickCount64()};
    const auto confirmed = [&] {
        if (!InFront(window, target)) return false;
        if (incoming) lastHandoff = {window, target, GetTickCount64()};
        return true;
    };
    if (GetForegroundWindow() == target) return confirmed();
    if (SetForegroundWindow(target) && !InFront(window, target)) {
        // Cross-thread activation can complete asynchronously. Let the
        // target process its activation before deciding to retry.
        SendMessageTimeoutW(target, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 75, nullptr);
    }
    if (confirmed()) return true;
    // The foreground lock can refuse a request that came from the Dock click;
    // join the input queue of the current foreground thread and retry once.
    const DWORD self = GetCurrentThreadId();
    const auto front = GetForegroundWindow();
    const DWORD foreground = GetWindowThreadProcessId(front, nullptr);
    const bool attached = foreground && foreground != self && !IsHungAppWindow(front) &&
                          foreground != GetWindowThreadProcessId(target, nullptr) &&
                          AttachThreadInput(self, foreground, TRUE);
    SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    SetForegroundWindow(target);
    if (attached) AttachThreadInput(self, foreground, FALSE);
    return confirmed();
}
}  // namespace

bool ActivateProgram(const std::string& executable, bool animateActivation, Activation click, const std::string& appId,
                     MatchScope scope) {
    // An unresolved shortcut must go to the Shell with its arguments.
    const auto path = OrganizerWide(executable);
    if (appId.empty() && (EndsWithLnk(path) || _wcsicmp(std::filesystem::path(path).extension().c_str(), L".url") == 0)) return false;
    std::vector<HWND> mine;
    // Matching an ordinary executable only needs process paths. Explorer's
    // ShellWindows COM query is synchronous and only matters for folder pins.
    const auto windows = Windows(NeedsExplorerLocationResolution(executable));
    const WindowMatch matches(windows, executable, appId, scope);
    for (const auto& window : windows)
        if (matches(window)) mine.push_back(window.handle);
    if (mine.empty()) return false;
    // Consume a saved group exactly once, even if the user manually minimizes
    // one of the restored frames again before the next inventory refresh.
    std::vector<HWND> group;
    hiddenFrames.erase(std::remove_if(hiddenFrames.begin(), hiddenFrames.end(), [&](const HiddenFrame& entry) {
        if (std::find(mine.begin(), mine.end(), entry.frame) == mine.end()) return false;
        group.push_back(entry.frame);
        return true;
    }), hiddenFrames.end());
    // Once an existing program has been identified, a delayed restore or
    // foreground refusal must not fall through to launching another copy.
    if (mine.size() == 1) {
        ActivateWindow(reinterpret_cast<std::uint64_t>(mine.front()), animateActivation, click);
        return true;
    }
    const HWND owner = GetAncestor(click.foreground, GA_ROOTOWNER);
    const auto deadline = animateActivation ? GetTickCount64() + 80 : 0;
    const auto front = std::find_if(mine.begin(), mine.end(), [&](HWND h) {
        return (h == click.foreground || h == owner) && !IsIconic(h);
    });
    if (front != mine.end()) {
        if (click.pressed != click.foreground || !MinimizeCandidate(click.foreground) ||
            !MinimizeCandidate(*front)) return true;
        std::rotate(mine.begin(), front, front + 1);
        for (HWND h : mine) {
            if (!MinimizeCandidate(h)) continue;
            DWORD pid = 0;
            const auto tid = GetWindowThreadProcessId(h, &pid);
            if (tid && (h == mine.front() ? MinimizeFromDock(h, animateActivation) :
                         ShowSibling(h, SW_SHOWMINNOACTIVE, deadline)))
                hiddenFrames.push_back({h, pid, tid});
        }
        return true;
    }
    const bool restoring = !group.empty();
    if (!restoring)
        for (HWND h : mine) if (!IsIconic(h)) group.push_back(h);
    if (group.empty()) group.push_back(mine.front());
    // Restore back to front without taking focus for every sibling. Only
    // the original front window should consume the click and animate.
    for (auto it = group.rbegin(); it != group.rend() - 1; ++it) {
        if (restoring && !ShowSibling(*it, SW_SHOWNOACTIVATE, deadline)) continue;
        SetWindowPos(*it, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
    BringForward(group.front(), animateActivation);
    return true;
}

bool CloseProgram(const std::string& executable, const std::string& appId, MatchScope scope) {
    const auto windows = Windows();
    const WindowMatch matches(windows, executable, appId, scope);
    bool closed = false;
    for (const auto& window : windows)
        if (matches(window)) closed = PostMessageW(window.handle, WM_CLOSE, 0, 0) != FALSE || closed;
    return closed;
}

bool IsRecycleBin(const std::string& path) {
    const auto wide = OrganizerWide(path);
    if (wide == RecycleBinLocation) return true;
    PIDLIST_ABSOLUTE recycle = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &recycle)) || !recycle) return false;
    PIDLIST_ABSOLUTE target = nullptr;
    if (EndsWithLnk(wide)) {
        IShellLinkW* link = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
            IPersistFile* file = nullptr;
            if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
                if (SUCCEEDED(file->Load(wide.c_str(), STGM_READ))) link->GetIDList(&target);
                file->Release();
            }
            link->Release();
        }
    }
    const bool same = target && ILIsEqual(target, recycle);
    CoTaskMemFree(target);
    CoTaskMemFree(recycle);
    return same;
}

bool CanRecycle(const std::string& path) {
    const auto normalized = organizer::NormalizeLocalPath(path);
    if (!normalized || *normalized != path || path.size() <= 3) return false;
    const auto wide = OrganizerWide(path);
    if (wide.empty() || wide.find_first_of(L"<>\"|?*") != std::wstring::npos) return false;
    for (std::size_t at = 3; at < wide.size();) {
        const auto slash = wide.find(L'\\', at);
        const auto stop = slash == std::wstring::npos ? wide.size() : slash;
        if (wide[stop - 1] == L'.' || wide[stop - 1] == L' ') return false;
        at = stop + 1;
    }
    const wchar_t root[]{wide[0], L':', L'\\', L'\0'};
    const auto drive = GetDriveTypeW(root);
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE) return false;
    const auto attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_SYSTEM) || IsWindowsSettings(path))
        return false;
    return !EndsWithLnk(wide) || (!IsManagedShellLocationShortcut(path) && !IsRecycleBin(path) &&
        !DockShellLocation(OrganizerWide(ShortcutTarget(path))));
}

std::vector<std::string> Recycle(HWND /*owner*/, const std::vector<std::string>& paths) {
    using Microsoft::WRL::ComPtr;
    std::vector<std::string> recycled;
    ComPtr<IShellItem> bin;
    if (paths.empty() || FAILED(SHGetKnownFolderItem(FOLDERID_RecycleBinFolder, KF_FLAG_DEFAULT, nullptr,
                                                    IID_PPV_ARGS(&bin)))) return recycled;
    std::set<std::string> seen;
    for (const auto& path : paths) {
        if (!CanRecycle(path) || !seen.insert(PathKey(path)).second) continue;
        ComPtr<IShellItem> source, parent, destination;
        ComPtr<ITransferSource> transfer;
        SFGAOF attributes = 0;
        if (FAILED(SHCreateItemFromParsingName(OrganizerWide(path).c_str(), nullptr, IID_PPV_ARGS(&source))) ||
            FAILED(source->GetAttributes(SFGAO_FILESYSTEM, &attributes)) || !(attributes & SFGAO_FILESYSTEM) ||
            FAILED(source->GetParent(&parent)) ||
            FAILED(parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&transfer)))) continue;
        // This operation only recycles. A storage provider that cannot recycle
        // must leave the source in place; do not retry through a delete API.
        if (SUCCEEDED(transfer->RecycleItem(source.Get(), bin.Get(), TSF_NORMAL, &destination)) && destination)
            recycled.push_back(path);
    }
    return recycled;
}

ULONG WatchDesktop(HWND window, UINT message) {
    PIDLIST_ABSOLUTE user = nullptr, common = nullptr;
    SHGetKnownFolderIDList(FOLDERID_Desktop, 0, nullptr, &user);
    SHGetKnownFolderIDList(FOLDERID_PublicDesktop, 0, nullptr, &common);
    SHChangeNotifyEntry entries[2]{{user, FALSE}, {common, FALSE}};
    const int count = user && common ? 2 : 1;
    if (!user) entries[0] = entries[1];
    ULONG registration = 0;
    if (user || common)
        registration = SHChangeNotifyRegister(window, SHCNRF_ShellLevel | SHCNRF_InterruptLevel,
            SHCNE_CREATE | SHCNE_DELETE | SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER |
                SHCNE_UPDATEDIR | SHCNE_UPDATEITEM | SHCNE_UPDATEIMAGE | SHCNE_ATTRIBUTES, message, count, entries);
    CoTaskMemFree(user);
    CoTaskMemFree(common);
    return registration;
}

void StopWatching(ULONG registration) {
    if (registration) SHChangeNotifyDeregister(registration);
}
}  // namespace lume::platform::windows::dock_sources
