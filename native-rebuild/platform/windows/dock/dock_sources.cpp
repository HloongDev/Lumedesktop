#include "platform/windows/dock/dock_sources.h"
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
std::wstring StringProperty(IPropertyStore& store, REFPROPERTYKEY key) {
    PROPVARIANT value{};
    std::wstring result;
    if (SUCCEEDED(store.GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
        result = value.pwszVal;
    PropVariantClear(&value);
    return result;
}
std::string AppIdKey(std::wstring_view appId) {
    // Unlike paths, application IDs are opaque. Preserve spelling and case.
    return OrganizerUtf8(appId);
}
std::wstring HostedSettings(HWND frame, DWORD hostPid, const std::wstring& appId) {
    if (WindowsSettingsImage().empty()) return {};
    // A minimized Settings frame still carries its ID when its CoreWindow detaches.
    if (_wcsicmp(appId.c_str(), WindowsSettingsAppId) == 0) return WindowsSettingsImage();
    struct Search { DWORD host; bool found = false; } search{hostPid};
    EnumChildWindows(frame, [](HWND child, LPARAM data) -> BOOL {
        auto& result = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (!pid || pid == result.host || _wcsicmp(ImagePath(pid).c_str(), WindowsSettingsImage().c_str()) != 0) return TRUE;
        result.found = true;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found ? WindowsSettingsImage() : std::wstring{};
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
bool TaskbarWindow(HWND window) {
    if (!IsWindowVisible(window)) return false;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (GetWindow(window, GW_OWNER) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_TOOLWINDOW) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_NOACTIVATE) && !(extended & WS_EX_APPWINDOW)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) {
        // Keep the same Dock item while its real window is hidden behind
        // the Genie surface. Shell cloaks (e.g. another desktop) still win.
        if (cloaked != DWM_CLOAKED_APP || !GetPropW(window,window_ids::AnimationOwnerProperty)) return false;
    }
    if (!GetWindowTextLengthW(window)) return false;
    wchar_t name[64]{};
    GetClassNameW(window, name, 64);
    for (const auto* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(name, shell)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid && pid != GetCurrentProcessId();
}
using Microsoft::WRL::ComPtr;
struct Window {
    HWND handle;
    std::string key, target, name, appId, iconPath;
    bool explorer;
};
std::string RelaunchName(IPropertyStore& store) {
    const auto name = StringProperty(store, PKEY_AppUserModel_RelaunchDisplayNameResource);
    // Chromium publishes literal names. Indirect resource strings are not labels.
    return name.empty() || name.front() == L'@' ? std::string{} : OrganizerUtf8(name);
}
std::string RelaunchIcon(IPropertyStore& store) {
    auto icon = StringProperty(store, PKEY_AppUserModel_RelaunchIconResource);
    // The icon host accepts files, not resource-index strings. Browser PWAs
    // advertise a per-app .ico at index zero.
    if (icon.compare(0, 1, L"@") == 0) icon.erase(0, 1);
    if (icon.size() > 2 && icon.compare(icon.size() - 2, 2, L",0") == 0) icon.resize(icon.size() - 2);
    if (icon.size() > 1 && icon.front() == L'"' && icon.back() == L'"') icon = icon.substr(1, icon.size() - 2);
    if (_wcsicmp(std::filesystem::path(icon).extension().c_str(), L".ico") != 0) return {};
    const auto local = organizer::NormalizeLocalPath(OrganizerUtf8(icon));
    if (!local) return {};
    const wchar_t root[]{icon[0], L':', L'\\', L'\0'};
    return GetDriveTypeW(root) == DRIVE_FIXED ? *local : std::string{};
}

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
        window.name = std::move(location.second);
    }
}

std::vector<Window> Windows() {
    std::vector<Window> windows;
    std::map<DWORD, std::wstring> images;
    std::pair<std::vector<Window>*, std::map<DWORD, std::wstring>*> context{&windows, &images};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& state = *reinterpret_cast<std::pair<std::vector<Window>*, std::map<DWORD, std::wstring>*>*>(data);
        if (!TaskbarWindow(window)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        auto found = state.second->find(pid);
        if (found == state.second->end()) found = state.second->emplace(pid, ImagePath(pid)).first;
        const auto& process = found->second;
        const bool hosted = _wcsicmp(std::filesystem::path(process).filename().c_str(), L"ApplicationFrameHost.exe") == 0;
        ComPtr<IPropertyStore> properties;
        SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&properties));
        const auto rawId = properties ? StringProperty(*properties.Get(), PKEY_AppUserModel_ID) : std::wstring{};
        const auto image = hosted ? HostedSettings(window, pid, rawId) : process;
        if (image.empty()) return TRUE;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(image));
        if (!normalized) return TRUE;
        const bool explorer = _wcsicmp(std::filesystem::path(image).filename().c_str(), L"explorer.exe") == 0;
        wchar_t name[64]{};
        if (explorer) GetClassNameW(window, name, ARRAYSIZE(name));
        const bool folder = explorer && (wcscmp(name, L"CabinetWClass") == 0 || wcscmp(name, L"ExploreWClass") == 0);
        // Explorer already groups its special locations by their canonical
        // Shell target. Settings retains its existing ms-settings: launch path.
        auto appId = hosted || folder ? std::string{} : AppIdKey(rawId);
        auto label = !appId.empty() ? RelaunchName(*properties.Get()) : std::string{};
        auto iconPath = !appId.empty() ? RelaunchIcon(*properties.Get()) : std::string{};
        state.first->push_back({window, dock::ProgramKey(*normalized, appId, PathKey), *normalized,
                                std::move(label), std::move(appId), std::move(iconPath), folder});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    ResolveExplorerLocations(windows);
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

namespace {
ComPtr<IShellLinkW> LoadShortcut(const std::wstring& path) {
    if (!EndsWithLnk(path)) return {};
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ))) return {};
    return link;
}

std::string ShortcutAppId(IShellLinkW& link) {
    ComPtr<IPropertyStore> store;
    return SUCCEEDED(link.QueryInterface(IID_PPV_ARGS(&store))) ?
        AppIdKey(StringProperty(*store.Get(), PKEY_AppUserModel_ID)) : std::string{};
}

// Read only registered Start-menu and desktop shortcuts, and keep the lookup
// bounded. Abort rather than inferring uniqueness from an incomplete list.
template<class Visitor>
bool VisitInstalledShortcuts(Visitor visit) {
    unsigned visited = 0;
    bool complete = true;
    for (const auto& folder : {KnownFolder(FOLDERID_Programs), KnownFolder(FOLDERID_CommonPrograms)}) {
        if (folder.empty()) continue;
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (visited++ == 4096) return false;
            const auto path = it->path().wstring();
            if (EndsWithLnk(path) && !visit(path)) return false;
        }
        if (ec) complete = false;
    }
    for (const auto& path : DesktopPaths()) {
        if (visited++ == 4096) return false;
        const auto wide = OrganizerWide(path);
        if (EndsWithLnk(wide) && !visit(wide)) return false;
    }
    return complete;
}
}  // namespace

dock::ProgramIdentity ShortcutIdentity(const std::string& path) {
    dock::ProgramIdentity result{path, {}};
    const auto link = LoadShortcut(OrganizerWide(path));
    if (!link) return result;
    result.appId = ShortcutAppId(*link.Get());
    wchar_t target[MAX_PATH * 4]{};
    if (SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0]) {
        if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(target))) result.path = *normalized;
    } else {
        PIDLIST_ABSOLUTE id = nullptr;
        if (SUCCEEDED(link->GetIDList(&id)) && id) {
            PWSTR parsing = nullptr;
            if (SUCCEEDED(SHGetNameFromIDList(id, SIGDN_DESKTOPABSOLUTEPARSING, &parsing)) && parsing)
                if (const auto* location = DockShellLocation(parsing)) result.path = OrganizerUtf8(location);
            CoTaskMemFree(parsing);
        }
        CoTaskMemFree(id);
    }
    return result;
}

std::string ShortcutTarget(const std::string& path) {
    return ShortcutIdentity(path).path;
}

std::optional<std::string> InstalledAppShortcut(std::string_view appId) {
    if (appId.empty()) return {};
    // Resolve only when pinning. Reuse the actual installed link (including
    // its arguments/profile and icon), rather than launching a browser host.
    std::optional<std::string> match;
    VisitInstalledShortcuts([&](const std::wstring& path) {
        const auto link = LoadShortcut(path);
        if (link && ShortcutAppId(*link.Get()) == appId)
            match = organizer::NormalizeLocalPath(OrganizerUtf8(path));
        return !match.has_value();
    });
    return match;
}

std::map<std::string, std::string> DefaultInstalledAppIds(const std::set<std::string>& executableKeys) {
    // A no-argument pin of an executable can reuse that program's exact
    // registered launch identity. App/proxy shortcut arguments never qualify.
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initialized)) return {};
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    std::map<std::string, std::string> defaults;
    const bool complete = VisitInstalledShortcuts([&](const std::wstring& path) {
        const auto link = LoadShortcut(path);
        wchar_t image[MAX_PATH * 4]{}, expanded[MAX_PATH * 4]{};
        if (!link || link->GetPath(image, ARRAYSIZE(image), nullptr, SLGP_RAWPATH) != S_OK || !image[0]) return true;
        const auto size = ExpandEnvironmentStringsW(image, expanded, ARRAYSIZE(expanded));
        if (!size || size > ARRAYSIZE(expanded)) return true;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(expanded));
        if (!normalized) return true;
        const auto key = PathKey(*normalized);
        if (!executableKeys.count(key)) return true;
        ComPtr<IPropertyStore> store;
        if (FAILED(link.As(&store))) return true;
        PROPVARIANT args{};
        const bool noArgs = SUCCEEDED(store->GetValue(PKEY_Link_Arguments, &args)) &&
            (args.vt == VT_EMPTY || (args.vt == VT_LPWSTR && args.pwszVal && !*args.pwszVal));
        PropVariantClear(&args);
        if (!noArgs) return true;
        const auto appId = AppIdKey(StringProperty(*store.Get(), PKEY_AppUserModel_ID));
        if (appId.empty()) return true;
        const auto [found, inserted] = defaults.emplace(key, appId);
        if (!inserted && found->second != appId) found->second.clear();  // ambiguous
        return true;
    });
    return complete ? std::move(defaults) : std::map<std::string, std::string>{};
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
        const auto [entry, first] = seen.emplace(window.key, ordered.size());
        if (!first) {
            ordered[entry->second].second.windows.push_back(reinterpret_cast<std::uint64_t>(window.handle));
            continue;
        }
        auto sequence = firstSeen.find(window.key);
        if (sequence == firstSeen.end()) {
            if (firstSeen.size() > 512) {
                firstSeen.clear();
                nextSequence = 1;
            }
            sequence = firstSeen.emplace(window.key, nextSequence++).first;
        }
        const auto frontWindow = reinterpret_cast<std::uint64_t>(window.handle);
        if (!window.name.empty()) {
            ordered.push_back({sequence->second, {window.target, window.name, false, frontWindow, {frontWindow},
                                                  window.appId, window.iconPath}});
            continue;
        }
        // Version resources are file reads; the Dock refreshes every few seconds.
        static std::map<std::string, std::wstring> descriptions;
        auto cached = descriptions.find(window.target);
        if (cached == descriptions.end()) {
            if (descriptions.size() > 512) descriptions.clear();
            cached = descriptions.emplace(window.target, Description(OrganizerWide(window.target))).first;
        }
        const auto& name = cached->second;
        dock::RunningApp app{window.target, name.empty() ? dock::EntryName(window.target) : OrganizerUtf8(name), false, frontWindow, {frontWindow}, window.appId, window.iconPath};
        ordered.push_back({sequence->second, std::move(app)});
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const auto& left, const auto& right) { return left.first < right.first; });
    std::vector<dock::RunningApp> apps;
    apps.reserve(ordered.size());
    for (auto& entry : ordered) apps.push_back(std::move(entry.second));
    return apps;
}

std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable, std::string_view appId) {
    const auto key = dock::ProgramKey(executable, appId, PathKey);
    // Each window keeps the place it first appeared in while it exists, so
    // thumbnails do not reshuffle when windows are activated.
    static std::map<HWND, std::uint64_t> since;
    static std::uint64_t nextSequence = 1;
    std::vector<std::pair<std::uint64_t, dock::ProgramWindow>> ordered;
    std::map<HWND, std::uint64_t> still;
    for (const auto& window : Windows()) {
        const auto found = since.find(window.handle);
        const auto sequence = found != since.end() ? found->second : nextSequence++;
        still[window.handle] = sequence;
        if (((!executable.empty() || !appId.empty()) && window.key != key) || ordered.size() >= 48) continue;
        wchar_t title[256]{};
        GetWindowTextW(window.handle, title, 256);
        ordered.push_back({sequence, {window.target, OrganizerUtf8(title), reinterpret_cast<std::uint64_t>(window.handle),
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
bool BringForward(HWND window, bool animateActivation = false);
bool MinimizeFromDock(HWND window, bool animate) {
    // A foreign-thread ShowWindow can minimize without a transition on the window's GUI thread.
    if (animate && PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    ShowWindow(window, SW_MINIMIZE);
    return true;
}
}
bool FocusWindow(std::uint64_t handle) {
    const auto window = reinterpret_cast<HWND>(handle);
    return IsWindow(window) && BringForward(window);
}

bool ActivateWindow(std::uint64_t handle, bool animateActivation) {
    const auto window = reinterpret_cast<HWND>(handle);
    if (!IsWindow(window)) return false;
    if (!IsIconic(window) && GetForegroundWindow() == window) return MinimizeFromDock(window, animateActivation);
    return BringForward(window, animateActivation);
}

namespace {
// Brings a window forward, preferring the popup the program last used (a
// launcher's real UI is often an owned window). Returns whether the window
// is now on screen; false means it could not even be restored (for example
// an elevated program), so the caller may start the program instead.
bool BringForward(HWND window, bool animateActivation) {
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;
    if (animateActivation && (IsIconic(window) || IsIconic(target) || GetForegroundWindow() != target)) {
        // Prepare both minimized and background windows before their native activation.
        SendMessageTimeoutW(window, dock_animation::ActivatedMessage(), 0, 0, SMTO_ABORTIFHUNG, 200, nullptr);
    }
    const auto restore = [animateActivation](HWND hwnd) {
        if (!IsIconic(hwnd)) return;
        // Let the app's own UI thread perform its restore, as with a title-bar command.
        if (animateActivation) {
            SendMessageTimeoutW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG, 250, nullptr);
            if (!IsIconic(hwnd)) return;
        }
        ShowWindow(hwnd, SW_RESTORE);
    };
    restore(window);
    if (target != window) restore(target);
    if (SetForegroundWindow(target) || GetForegroundWindow() == target) return true;
    // The foreground lock can refuse a request that came from the Dock click;
    // join the input queue of the current foreground thread and retry once.
    const DWORD self = GetCurrentThreadId();
    const DWORD foreground = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const bool attached = foreground && foreground != self && AttachThreadInput(self, foreground, TRUE);
    BringWindowToTop(target);
    SetForegroundWindow(target);
    if (attached) AttachThreadInput(self, foreground, FALSE);
    if (GetForegroundWindow() == target || GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) == window) return true;
    return IsWindowVisible(target) && !IsIconic(target) && !IsIconic(window);
}
}  // namespace

bool ActivateProgram(const std::string& executable, bool animateActivation, std::string_view appId) {
    const auto key = dock::ProgramKey(executable, appId, PathKey);
    std::vector<HWND> mine;
    for (const auto& window : Windows())
        if (window.key == key) mine.push_back(window.handle);
    if (mine.empty()) return false;
    const HWND foreground = GetForegroundWindow();
    const auto current = std::find(mine.begin(), mine.end(), foreground);
    HWND target = mine.front();
    if (current != mine.end()) {
        if (mine.size() == 1) return MinimizeFromDock(foreground, animateActivation);
        // EnumWindows is top-down: the next window is the one behind the current.
        target = std::next(current) == mine.end() ? mine.front() : *std::next(current);
    }
    const bool focused = BringForward(target, animateActivation);
    // A focus refusal is not grounds to launch a second copy of an identified app.
    return focused || !appId.empty();
}

bool CloseProgram(const std::string& executable, std::string_view appId) {
    const auto key = dock::ProgramKey(executable, appId, PathKey);
    bool closed = false;
    for (const auto& window : Windows())
        if (window.key == key) closed = PostMessageW(window.handle, WM_CLOSE, 0, 0) != FALSE || closed;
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
                SHCNE_UPDATEDIR | SHCNE_ATTRIBUTES, message, count, entries);
    CoTaskMemFree(user);
    CoTaskMemFree(common);
    return registration;
}

void StopWatching(ULONG registration) {
    if (registration) SHChangeNotifyDeregister(registration);
}
}  // namespace lume::platform::windows::dock_sources
