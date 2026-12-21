#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_animation_targets.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_icon_client.h"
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
std::wstring HostedUwpImage(HWND frame, DWORD hostPid) {
    // A minimized Settings frame retains its AppUserModelID even when Windows
    // detaches the CoreWindow and suspends the app.
    if (!WindowsSettingsImage().empty()) {
        Microsoft::WRL::ComPtr<IPropertyStore> properties;
        if (SUCCEEDED(SHGetPropertyStoreForWindow(frame, IID_PPV_ARGS(&properties)))) {
            PROPVARIANT id{};
            const bool settings = SUCCEEDED(properties->GetValue(PKEY_AppUserModel_ID, &id)) &&
                id.vt == VT_LPWSTR && id.pwszVal && _wcsicmp(id.pwszVal, WindowsSettingsAppId) == 0;
            PropVariantClear(&id);
            if (settings) return WindowsSettingsImage();
        }
    }
    struct Search { DWORD host; std::wstring image; } search{hostPid, {}};
    EnumChildWindows(frame, [](HWND child, LPARAM data) -> BOOL {
        auto& result = *reinterpret_cast<Search*>(data);
        DWORD pid = 0;
        GetWindowThreadProcessId(child, &pid);
        if (!pid || pid == result.host) return TRUE;
        const auto path = ImagePath(pid);
        if (path.empty()) return TRUE;
        if (!WindowsSettingsImage().empty() && _wcsicmp(path.c_str(), WindowsSettingsImage().c_str()) == 0) {
            result.image = WindowsSettingsImage();
            return FALSE;
        }
        wchar_t cls[64]{};
        if (result.image.empty() && GetClassNameW(child, cls, ARRAYSIZE(cls)) &&
            wcscmp(cls, L"Windows.UI.Core.CoreWindow") == 0) {
            result.image = path;
        }
        return TRUE;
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
struct Window { HWND handle; std::string key, target, name; bool explorer; };

void ResolveExplorerLocations(std::vector<Window>& windows) {
    // Cache resolved special Shell locations per Explorer HWND + window title
    // so the Dock's periodic 3-second refresh avoids repeated cross-process
    // COM round-trips into Explorer (which previously stalled the UI thread
    // whenever Explorer was busy or restarting).
    struct CachedLocation {
        std::wstring title;
        const wchar_t* system = nullptr;
        std::string name;
    };
    static std::map<HWND, CachedLocation> cache;

    std::map<HWND, Window*> explorer;
    std::map<HWND, std::wstring> currentTitles;
    bool needComQuery = false;
    for (auto& window : windows) {
        if (!window.explorer) continue;
        // Skip hung Explorer frames so cross-process COM cannot stall Lume's UI thread.
        DWORD_PTR probe = 0;
        if (!SendMessageTimeoutW(window.handle, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 60, &probe))
            continue;
        wchar_t titleBuf[256]{};
        GetWindowTextW(window.handle, titleBuf, ARRAYSIZE(titleBuf));
        std::wstring title(titleBuf);
        explorer.emplace(window.handle, &window);
        currentTitles.emplace(window.handle, title);
        const auto cached = cache.find(window.handle);
        if (cached != cache.end() && cached->second.title == title) {
            if (cached->second.system && !cached->second.name.empty()) {
                window.target = OrganizerUtf8(cached->second.system);
                window.key = PathKey(window.target);
                window.name = cached->second.name;
            }
        } else {
            needComQuery = true;
        }
    }
    for (auto it = cache.begin(); it != cache.end();) {
        if (!explorer.count(it->first)) it = cache.erase(it);
        else ++it;
    }
    if (explorer.empty() || !needComQuery) return;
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
    for (const auto& [frame, windowPtr] : explorer) {
        CachedLocation entry;
        entry.title = currentTitles[frame];
        if (const auto loc = locations.find(frame); loc != locations.end() && loc->second.first && !loc->second.second.empty()) {
            entry.system = loc->second.first;
            entry.name = loc->second.second;
            windowPtr->target = OrganizerUtf8(entry.system);
            windowPtr->key = PathKey(windowPtr->target);
            windowPtr->name = entry.name;
        }
        cache[frame] = std::move(entry);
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
        const auto image = hosted ? HostedUwpImage(window, pid) : process;
        if (image.empty()) return TRUE;
        const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(image));
        if (!normalized) return TRUE;
        const bool explorer = _wcsicmp(std::filesystem::path(image).filename().c_str(), L"explorer.exe") == 0;
        wchar_t name[64]{};
        if (explorer) GetClassNameW(window, name, ARRAYSIZE(name));
        state.first->push_back({window, PathKey(*normalized), *normalized, {},
                                explorer && (wcscmp(name, L"CabinetWClass") == 0 || wcscmp(name, L"ExploreWClass") == 0)});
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
struct CachedShortcut {
    std::uint64_t size = 0;
    std::uint64_t mtime = 0;
    std::string target;
};
bool ShortcutStamp(const std::wstring& wide, std::uint64_t& size, std::uint64_t& mtime) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) return false;
    size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    mtime = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return true;
}
std::string ResolveOneShortcut(const std::string& path, const std::wstring& wide,
                               IShellLinkW* link, IPersistFile* file) {
    std::string result = path;
    wchar_t target[MAX_PATH * 4]{};
    const bool loaded = SUCCEEDED(file->Load(wide.c_str(), STGM_READ));
    if (loaded && SUCCEEDED(link->GetPath(target, ARRAYSIZE(target), nullptr, 0)) && target[0]) {
        if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(target))) result = *normalized;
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
    return result;
}
std::map<std::string, CachedShortcut>& ShortcutCache() {
    static thread_local std::map<std::string, CachedShortcut> cache;
    return cache;
}
}  // namespace

std::string ShortcutTarget(const std::string& path) {
    const auto wide = OrganizerWide(path);
    if (!EndsWithLnk(wide)) return path;
    std::uint64_t size = 0, mtime = 0;
    const bool hasStamp = ShortcutStamp(wide, size, mtime);
    auto& cache = ShortcutCache();
    if (hasStamp) {
        if (const auto it = cache.find(path); it != cache.end() && it->second.size == size && it->second.mtime == mtime)
            return it->second.target;
    }
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    std::string result = path;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link.As(&file))) {
        result = ResolveOneShortcut(path, wide, link.Get(), file.Get());
    }
    if (hasStamp) {
        if (cache.size() > 512) cache.clear();
        cache[path] = {size, mtime, result};
    }
    return result;
}

std::vector<std::string> ShortcutTargets(const std::vector<std::string>& paths) {
    std::vector<std::string> results;
    results.reserve(paths.size());
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    auto& cache = ShortcutCache();
    for (const auto& path : paths) {
        const auto wide = OrganizerWide(path);
        if (!EndsWithLnk(wide)) {
            results.push_back(path);
            continue;
        }
        std::uint64_t size = 0, mtime = 0;
        const bool hasStamp = ShortcutStamp(wide, size, mtime);
        if (hasStamp) {
            if (const auto it = cache.find(path); it != cache.end() && it->second.size == size && it->second.mtime == mtime) {
                results.push_back(it->second.target);
                continue;
            }
        }
        if (!link) {
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
                FAILED(link.As(&file))) {
                link.Reset();
                file.Reset();
            }
        }
        std::string resolved = (link && file) ? ResolveOneShortcut(path, wide, link.Get(), file.Get()) : path;
        if (hasStamp) {
            if (cache.size() > 512) cache.clear();
            cache[path] = {size, mtime, resolved};
        }
        results.push_back(std::move(resolved));
    }
    return results;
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
            ordered.push_back({sequence->second, {window.target, window.name, false, frontWindow, {frontWindow}}});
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
        dock::RunningApp app{window.target, name.empty() ? dock::EntryName(window.target) : OrganizerUtf8(name), false, frontWindow, {frontWindow}};
        ordered.push_back({sequence->second, std::move(app)});
    }
    std::stable_sort(ordered.begin(), ordered.end(),
        [](const auto& left, const auto& right) { return left.first < right.first; });
    std::vector<dock::RunningApp> apps;
    apps.reserve(ordered.size());
    for (auto& entry : ordered) apps.push_back(std::move(entry.second));
    return apps;
}

std::vector<dock::ProgramWindow> ProgramWindowsFor(const std::string& executable) {
    const auto key = PathKey(executable);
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
        if ((!executable.empty() && window.key != key) || ordered.size() >= 48) continue;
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
    // Never use synchronous ShowWindow on foreign threads: a busy app would
    // freeze Lume's UI thread.
    if (animate && PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0)) return true;
    return ShowWindowAsync(window, SW_MINIMIZE) != FALSE || PostMessageW(window, WM_SYSCOMMAND, SC_MINIMIZE, 0) != FALSE;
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
bool IsForegroundTarget(HWND window, HWND target) {
    const HWND fg = GetForegroundWindow();
    return fg == target || fg == window || (fg && GetAncestor(fg, GA_ROOTOWNER) == window);
}
// Brings a window forward, preferring the popup the program last used (a
// launcher's real UI is often an owned window). Non-blocking on foreign
// threads and resilient to WS_EX_NOACTIVATE Dock clicks, minimized Electron/
// MSIX apps, and elevated foreground windows.
bool BringForward(HWND window, bool animateActivation) {
    if (!IsWindow(window)) return false;
    HWND target = GetLastActivePopup(window);
    if (!target || !IsWindowVisible(target) || !IsWindowEnabled(target)) target = window;
    if (animateActivation && (IsIconic(window) || IsIconic(target) || !IsForegroundTarget(window, target))) {
        // Prepare both minimized and background windows before their native activation.
        SendMessageTimeoutW(window, dock_animation::ActivatedMessage(), 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, nullptr);
    }
    const auto restore = [animateActivation](HWND hwnd) {
        if (!IsIconic(hwnd)) return;
        // Let the app's own UI thread perform its restore when animating, with a bounded timeout.
        if (animateActivation) {
            SendMessageTimeoutW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 180, nullptr);
            if (!IsIconic(hwnd)) return;
        }
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        const int cmd = (GetWindowPlacement(hwnd, &placement) && (placement.flags & WPF_RESTORETOMAXIMIZED))
                            ? SW_SHOWMAXIMIZED : SW_RESTORE;
        ShowWindowAsync(hwnd, cmd);
        if (IsIconic(hwnd)) {
            PostMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
            SwitchToThisWindow(hwnd, TRUE);
        }
    };
    restore(window);
    if (target != window) restore(target);

    DWORD targetPid = 0;
    const DWORD targetThread = GetWindowThreadProcessId(target, &targetPid);
    if (targetPid) AllowSetForegroundWindow(targetPid);
    if (SetForegroundWindow(target) && IsForegroundTarget(window, target)) return true;

    // Dock windows use WS_EX_NOACTIVATE, so Lume is not the foreground process
    // on click. Also, if the current foreground is an elevated window (e.g.
    // Administrator PowerShell), attaching to the foreground thread fails due
    // to UIPI — so attach target and foreground independently, and fall back
    // to SwitchToThisWindow (Alt+Tab style) plus non-topmost Z-order promotion.
    const DWORD self = GetCurrentThreadId();
    const HWND fgWindow = GetForegroundWindow();
    const DWORD foreground = fgWindow && !IsHungAppWindow(fgWindow) ? GetWindowThreadProcessId(fgWindow, nullptr) : 0;
    const bool targetHung = IsHungAppWindow(target) != FALSE;
    const bool attachedFg = foreground && foreground != self && AttachThreadInput(self, foreground, TRUE) != FALSE;
    const bool attachedTarget = !targetHung && targetThread && targetThread != self && targetThread != foreground &&
                                AttachThreadInput(self, targetThread, TRUE) != FALSE;
    if (!targetHung) BringWindowToTop(target);
    SetForegroundWindow(target);
    if (attachedTarget) AttachThreadInput(self, targetThread, FALSE);
    if (attachedFg) AttachThreadInput(self, foreground, FALSE);
    if (IsForegroundTarget(window, target)) return true;

    // SwitchToThisWindow(TRUE) behaves like Alt+Tab: restores minimized windows
    // and activates background windows even when the caller is WS_EX_NOACTIVATE.
    if (!targetHung) SwitchToThisWindow(target, TRUE);
    if (IsForegroundTarget(window, target)) return true;

    // Last-resort Z-order raise for stubborn background windows (only if not
    // already topmost), followed by one more foreground request.
    const bool wasTopmost = (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (!wasTopmost && !targetHung) {
        SetWindowPos(target, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
        SetWindowPos(target, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
    }
    SetForegroundWindow(target);
    if (IsForegroundTarget(window, target)) return true;
    return IsWindowVisible(target) && !IsIconic(target) && !IsIconic(window);
}
}  // namespace

bool ActivateProgram(const std::string& executable, bool animateActivation) {
    const auto key = PathKey(executable);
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
    return BringForward(target, animateActivation);
}

bool FocusProgramForDrop(const std::string& executable) {
    const auto key = PathKey(executable);
    for (const auto& window : Windows()) {
        if (window.key != key) continue;
        if (!IsIconic(window.handle) && GetForegroundWindow() == window.handle) return true;
        return BringForward(window.handle, false);
    }
    return false;
}

bool CanOpenWithProgram(const std::string& path) {
    if (path.empty() || IsManagedShellLocationShortcut(path) || IsRecycleBin(path) || IsWindowsSettings(path))
        return false;
    return CanApplicationOpenPaths(OrganizerWide(path));
}

bool OpenPathsWithProgram(const std::string& appPath, const std::vector<std::string>& files) {
    if (appPath.empty() || files.empty()) return false;
    std::vector<std::wstring> wideFiles;
    wideFiles.reserve(files.size());
    for (const auto& f : files) {
        if (!f.empty()) wideFiles.push_back(OrganizerWide(f));
    }
    if (wideFiles.empty()) return false;
    return OpenPathsWithApplication(OrganizerWide(appPath), wideFiles);
}

bool CloseProgram(const std::string& executable) {
    const auto key = PathKey(executable);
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
