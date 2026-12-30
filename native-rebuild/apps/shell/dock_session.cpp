#include <winsock2.h>
#include <iptypes.h>
#include "apps/shell/dock_session.h"
#include "apps/shell/dock_tray_requests.h"
#include "platform/windows/control_center/control_center_window.h"
#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_target_repair.h"
#include "platform/windows/dock/dock_summon_edge.h"
#include "platform/windows/dock/dock_menu_anchor.h"
#include "platform/windows/dock/dock_text.h"
#include "platform/windows/shell_location.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/organizer/organizer_icon_client.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/organizer/item_rename_dialog.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "vendor/nlohmann/json.hpp"
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <future>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace lume::shell {
using namespace platform::windows;
namespace {
thread_local bool renameMenuKey = false;
LRESULT CALLBACK RenameMenuFilter(int code, WPARAM w, LPARAM l) {
    if (code == MSGF_MENU) {
        const auto* message = reinterpret_cast<const MSG*>(l);
        if (message->message == WM_KEYDOWN && message->wParam == VK_F2) {
            renameMenuKey = true;
            EndMenu();
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
constexpr UINT IconsUpdated = WM_APP + 0x7b1, RecycleDropped = WM_APP + 0x7b5, SummonedDockDismissed = WM_APP + 0x7b6;
constexpr UINT EdgeSummonRequested = WM_APP + 0x7b7;
constexpr UINT_PTR SettleTimer = 0x7b2, PollTimer = 0x7b3, PrepareTimer = 0x7b4;
constexpr UINT_PTR EdgeSummonTimer = 0x7b8;
constexpr UINT_PTR MotionTimer = 0x7b9;
constexpr UINT_PTR StartMenuTimer = 0x7ba;
constexpr ULONGLONG MotionHealthMs = 10000, MotionBackoffMs = 30000;
constexpr UINT EdgeSummonDwellMs = 150;
constexpr UINT StartMenuProbeMs = 15, StartMenuWaitMs = 150;
constexpr int SummonHotkeyId = 0x7b6;
// LumeWidgetMenu command codes for the Dock menus.
enum Command : UINT {
    Close = 1, CloseWindow = 24, NoMaterial = 7, Liquid = 8, Frosted = 9, Settings = 11,
    Pin = 20, Unpin = 21, Reveal = 22, RemoveAdded = 23, AddFiles = 30, AddFolders = 31,
    NewCollectionCommand = 40, RenameCollectionCommand = 40, DeleteCollectionCommand = 41,
    RemoveFromCollectionCommand = 42
};
const char* MaterialStatus(WidgetMaterialState state) {
    switch (state) {
    case WidgetMaterialState::Ready: return "native-ready";
    case WidgetMaterialState::Starting: return "native-starting";
    case WidgetMaterialState::TransparentFallback: return "transparent-fallback";
    default: return "inactive";
    }
}
std::shared_ptr<const WidgetBitmap> ReadDockArtwork(const std::filesystem::path& file) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converted;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) || width != 256 || height != 256 ||
        FAILED(factory->CreateFormatConverter(&converted)) ||
        FAILED(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = width;
    bitmap->height = height;
    bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
    if (FAILED(converted->CopyPixels(nullptr, width * 4, width * height * 4,
                                     reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    if (std::none_of(bitmap->pixels.begin(), bitmap->pixels.end(), [](auto pixel) { return pixel >> 24; })) return {};
    return bitmap;
}
// The shared widget menu draws with GDI+; it is started only around a menu.
template<class Show> UINT Menu(Show show) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 0;
    const UINT result = show();
    Gdiplus::GdiplusShutdown(token);
    return result;
}
void RevealPath(const std::string& path) {
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(OrganizerWide(path).c_str());
    if (!item) return;
    SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
}
std::vector<std::string> Choose(HWND owner, bool folders) {
    std::vector<std::string> paths;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return paths;
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | (folders ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    dialog->SetOptions(options);
    dialog->SetTitle(folders ?
        dock_ui::Text(L"添加文件夹到启动台", L"加入資料夾至啟動台", L"Add folders to the launchpad") :
        dock_ui::Text(L"添加文件到启动台", L"加入檔案至啟動台", L"Add files to the launchpad"));
    IShellItemArray* results = nullptr;
    if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&results))) {
        DWORD count = 0;
        results->GetCount(&count);
        for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            PWSTR name = nullptr;
            if (SUCCEEDED(results->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name)) && name) {
                if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(name))) paths.push_back(*normalized);
            }
            CoTaskMemFree(name);
            if (item) item->Release();
        }
        results->Release();
    }
    dialog->Release();
    return paths;
}
bool SameItems(const std::vector<dock::Item>& a, const std::vector<dock::Item>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const auto& x, const auto& y) {
        return x.kind == y.kind && x.path == y.path && x.name == y.name && x.running == y.running &&
               x.target == y.target && x.runningProgram == y.runningProgram && x.appId == y.appId &&
               x.orderIndex == y.orderIndex && x.previewPaths == y.previewPaths && x.window == y.window &&
               x.animationWindows == y.animationWindows && x.collectionPrograms == y.collectionPrograms;
    });
}
bool CurrentDesktopAcceptsInput() {
    const HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return false;
    const HDESK thread = GetThreadDesktop(GetCurrentThreadId());
    wchar_t inputName[256]{}, threadName[256]{};
    DWORD bytes = 0;
    const bool active = thread && GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), &bytes) &&
        GetUserObjectInformationW(thread, UOI_NAME, threadName, sizeof(threadName), &bytes) && _wcsicmp(inputName, threadName) == 0;
    CloseDesktop(input);
    return active;
}
bool ExplorerTaskbarAt(POINT point) {
    const HWND hit = WindowFromPoint(point);
    const HWND tray = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    if (!tray) return false;
    wchar_t name[32]{};
    if (!GetClassNameW(tray, name, 32) ||
        (wcscmp(name, L"Shell_TrayWnd") && wcscmp(name, L"Shell_SecondaryTrayWnd"))) return false;
    DWORD shellPid = 0, trayPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    GetWindowThreadProcessId(tray, &trayPid);
    return shellPid && trayPid == shellPid;
}
}  // namespace

struct DockSession::Impl {
    HINSTANCE instance;
    DockSessionOptions options;
    MinimizeAnimationRuntime animation{[this] {
        auto scope = options.animationScope;
        if (options.verification && !scope.threadId) {
            scope.threadId = GetCurrentThreadId();
            scope.processId = GetCurrentProcessId();
            scope.requireBothArchitectures = false;
        }
        return scope;
    }()};
    Notify notify;
    std::function<void()> openManager, openSettings;
    std::function<bool()> managerVisible;
    MaterialSelectionHandler materialSelection;
    std::function<bool(const std::string&, const std::string&)> itemRenamed;
    LocalSettingsFileStore local;
    settings::IFileStore& files;
    dock::TextKey pathKey = dock_sources::PathKey, searchKey = dock_sources::SearchKey;
    dock::Preferences prefs;
    std::vector<std::string> targets;
    std::vector<std::string> pinIds;
    dock_sources::DockShortcutCache shortcutCache;
    std::map<std::string, std::vector<std::string>> collectionTargets;
    std::vector<dock::Item> items;
    std::string load = "fresh", error;
    std::string lumePath;
    std::string collectionId;
    std::string popupId;
    bool stopped = false, applying = false, ready = false, gameIdle = false;
    struct PendingMenu {
        UINT_PTR token;
        HWND owner;
        POINT point;
        dock::Item item;
        DockShellMenuOptions options;
        std::string collection;
        bool FromLaunchpad() const {
            return (options.actions & DockShellMenuBit(DockShellMenuAction::RemoveFromLaunchpad)) != 0;
        }
    };
    std::optional<PendingMenu> pendingMenu;
    static inline thread_local UINT_PTR nextMenuToken = 0;
    // Restoration can fail before the helper exists. Its retry must outlive
    // teardown of a partially constructed Dock, but never the session.
    static inline thread_local std::map<UINT_PTR, Impl*> restoreTimers;
    UINT_PTR restoreTimer = 0;
    unsigned restoreAttempts = 0, motionAttempts = 0;
    ULONGLONG motionCheckAt = 0;
    ULONGLONG startMenuWaitUntil = 0;
    std::future<bool> motionStart;
    std::vector<std::string> launchpadDesktop;
    using DesktopStamp = std::array<std::uint64_t,3>;
    std::map<std::string,DesktopStamp> launchpadDesktopStamps;
    HWND helper = nullptr;
    HWINEVENTHOOK hook = nullptr, minimizeHook = nullptr;
    HHOOK summonMouseHook = nullptr;
    bool summonCapturing = false, summoned = false, summonHotkeyRegistered = false;
    DockSummonEdge summonEdge;
    std::optional<std::size_t> pendingEdgeSummon;
    ULONGLONG edgeSummonAt = 0;
    // Cover of the music playing elsewhere, polled at most once a second.
    std::optional<NowPlaying> playing;
    ULONGLONG playingCheckedAt = 0;
    DockSystemTrayStatus trayStatus;
    DockTrayRequests trayRequests;
    using Strip = control_center::StatusStrip;
    std::vector<std::unique_ptr<Strip>> statusStrips;
    lume::platform::windows::ControlCenterWindow controlCenter;
    lume::platform::windows::ControlCenterWindow::Material ControlCenterLook() const {
        using M = lume::platform::windows::ControlCenterWindow::Material;
        return prefs.transparent ? M::None : prefs.acrylic ? M::Acrylic : prefs.frosted ? M::Frosted : M::Liquid;
    }
    unsigned iconPixels = 0;
    OrganizerIconCache icons;
    std::vector<std::wstring> requestedIconPaths;
    enum class Artwork { RecycleBin, Count };
    struct ArtworkSlot { std::shared_ptr<const WidgetBitmap> bitmap; bool attempted = false; };
    std::array<ArtworkSlot, static_cast<std::size_t>(Artwork::Count)> artwork;
    std::filesystem::path artworkDirectory;
    std::shared_ptr<std::atomic_bool> iconNotificationPending=std::make_shared<std::atomic_bool>(false);
    std::vector<std::unique_ptr<DockWindow>> docks;
    std::vector<DisplayMonitor> screens, projected;
    ULONGLONG checkedScreens = 0;
    std::size_t activeSlot = 0, summonedSlot = 0;
    std::optional<std::size_t> launchpadSlot;
    DockWindow& ActiveDock() const { return *docks[activeSlot]; }
    DockWindowPorts Ports(std::size_t slot) {
        return DockWindowPorts{[this](const dock::Item& item) { return Icon(item); },
            [this,slot](std::size_t index, HWND candidate) {
                activeSlot=slot;
                Activate(ResolveDockItem(index), {candidate, GetForegroundWindow()});
            },
            [this,slot](std::size_t index, POINT point) { activeSlot=slot; DockMenu(ResolveDockItem(index), point); },
            [this,slot](std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
                activeSlot=slot; Place(ResolveDockItem(index), pinnedSlot, lumePosition);
            },
            [this](const std::vector<std::string>& paths, std::size_t slot) { return DropPaths(paths, slot); },
            [this](const std::string& path, const std::string& key) {
                if (!dock::IsCollectionKey(key)) return false;
                return DropIntoCollection({path}, key.substr(11));
            },
            [this](const std::vector<std::string>& paths, const std::string& key) {
                return dock::IsCollectionKey(key) && DropIntoCollection(paths, key.substr(11));
            },
            [this](const dock::Item& item) { return RecycleBinItem(item.path); },
            [this,slot](const std::vector<std::string>& paths, const dock::Item& bin) {
                return QueueRecycle(slot, paths, bin.path);
            },
            [this](const dock::Item& item) { Discard(item); },
            [this](const dock::Item& item) { return Cover(item); }, {},
            [this](const dock::Item& item) {
                const auto& target = !item.runningProgram.empty() ? item.runningProgram :
                                     !item.target.empty() ? item.target : item.path;
                if (IsLumePath(target) && options.managerWindow) {
                    const HWND window = options.managerWindow();
                    std::vector<dock::ProgramWindow> result;
                    if (window && IsWindowVisible(window))
                        result.push_back({target, "Lume", reinterpret_cast<std::uint64_t>(window), IsIconic(window) != FALSE});
                    return result;
                }
                return dock_sources::ProgramWindowsFor(target, item.appId, item.kind == dock::Kind::Running ?
                    dock_sources::MatchScope::Running : dock_sources::MatchScope::Pin);
            },
            [this](std::uint64_t handle) {
                EndSummon();
                dock_sources::FocusWindow(handle);
            },
            [this] { return trayStatus; }, slot == 0,
            [this,slot](const dock::Item& item, const dock::Item& bin) {
                // Running entries represent windows; only explicit pins are
                // real references the user can drag to the Recycle Bin.
                return item.kind == dock::Kind::Pinned && QueueRecycle(slot, {item.path}, bin.path);
            }};
    }
    std::vector<DisplayMonitor> ReadScreens() const {
        return options.monitors ? options.monitors() : ConnectedDisplayMonitors();
    }
    static int Primary(const std::vector<DisplayMonitor>& inventory) {
        const auto found = std::find_if(inventory.begin(), inventory.end(), [](const auto& monitor) { return monitor.primary; });
        return found == inventory.end() ? 1 : static_cast<int>(found - inventory.begin()) + 1;
    }
    static std::string ScreenIdentity(const std::vector<DisplayMonitor>& inventory, int screen) {
        if (screen <= 0 || screen > static_cast<int>(inventory.size())) return {};
        return OrganizerUtf8(DisplayMonitorIdentity(inventory[screen - 1]));
    }
    void BindLegacyScreen() {
        if (prefs.screen > 0 && prefs.screenIdentity.empty())
            prefs.screenIdentity = ScreenIdentity(screens, prefs.screen);
    }
    int SelectedScreen(const std::vector<DisplayMonitor>& inventory) const {
        return DisplayMonitorSelection(inventory, prefs.screen, OrganizerWide(prefs.screenIdentity));
    }
    std::vector<DisplayMonitor> Targets() const {
        if (screens.empty()) return {};
        const auto primary = Primary(screens);
        if (prefs.screen != 0) {
            const int selected = SelectedScreen(screens);
            return {screens[(selected ? selected : primary) - 1]};
        }
        auto result = screens;
        std::swap(result.front(), result[primary - 1]);
        return result;
    }
    void StopDocks() {
        trayRequests.Cancel();
        EndSummon();
        launchpadSlot.reset();
        controlCenter.Close();
        statusStrips.clear();
        for (auto& window : docks) window->Stop();
        projected.clear();
        activeSlot = 0;
    }
    bool DragHover(POINT point) {
        for (std::size_t slot = 0; slot < projected.size(); ++slot) {
            if (!docks[slot]->DragHover(point)) continue;
            if (slot != activeSlot) ActiveDock().DragLeave();
            activeSlot = slot;
            return true;
        }
        ActiveDock().DragLeave();
        return false;
    }
    LaunchpadWindow launchpad;
    LaunchpadWindow collectionPopup;
    static inline Impl* current = nullptr;
    Impl(HINSTANCE i, DockSessionOptions o, Notify n, std::function<void()> manager, std::function<void()> settings,
         std::function<bool()> visible, settings::IFileStore* f)
        : instance(i), options(std::move(o)), notify(std::move(n)), openManager(std::move(manager)),
          openSettings(std::move(settings)), managerVisible(std::move(visible)), files(f ? *f : local),
          launchpad(i, LaunchpadPorts{
              [this] {
                  if (!collectionId.empty()) {
                      if (const auto* collection = dock::FindCollection(prefs, collectionId))
                          return dock::CollectionItems(*collection, pathKey);
                      return std::vector<dock::Entry>{};
                  }
                  auto desktop = dock_sources::DesktopPaths();
                  std::map<std::string,DesktopStamp> stamps;
                  std::vector<std::wstring> modified;
                  for (const auto& path : desktop) {
                      const auto key = pathKey(path);
                      if (key.empty() || stamps.count(key)) continue;
                      WIN32_FILE_ATTRIBUTE_DATA info{};
                      if (!GetFileAttributesExW(OrganizerWide(path).c_str(), GetFileExInfoStandard, &info)) continue;
                      const DesktopStamp stamp{
                          (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                          (static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                              info.ftLastWriteTime.dwLowDateTime,
                          info.dwFileAttributes};
                      stamps.emplace(key,stamp);
                      const auto previous = launchpadDesktopStamps.find(key);
                      if (previous != launchpadDesktopStamps.end() && previous->second != stamp)
                          modified.push_back(OrganizerWide(path));
                  }
                  launchpadDesktopStamps = std::move(stamps);
                  if (desktop != launchpadDesktop || !modified.empty()) {
                      launchpadDesktop = std::move(desktop);
                      icons.Invalidate(modified);
                      // Shell changes refresh the open grid without another
                      // visibility callback. Include new paths in the async
                      // icon request before painting the refreshed entries.
                      UpdateIcons();
                  }
                  return dock::LaunchpadItems(launchpadDesktop, prefs.added, prefs.order, pathKey,
                                              searchKey, prefs.collections, prefs.removed);
              },
              [this](const std::vector<dock::Entry>& all, const std::string& query) { return dock::Filter(all, query, searchKey); },
              [this](const std::string& path) { return icons.Find(OrganizerWide(path)); },
              [this](const dock::Entry& entry) { OpenEntry(entry); },
              [this](const dock::Entry& entry, POINT point) { EntryMenu(entry, point); },
              [this](POINT point) { AddMenu(point); },
              [this] {
                  if (!launchpad.Visible() && pendingMenu && pendingMenu->FromLaunchpad()) pendingMenu.reset();
                  SyncLaunchpadDock();
                  UpdateIcons();
              },
              [this] { BackCollection(); },
              [this](const std::string& id, const std::string& title) { RenameCollectionEntry(id, title); },
              [this](const std::vector<std::string>& paths, const std::string& id) { return DropIntoCollection(paths, id); },
              [this](const std::vector<std::string>& paths) { return DropPathsToLaunchpad(paths); },
              [this](const dock::Entry& entry, const std::string& id) { return MoveIntoCollection(entry, id); },
              [this](const dock::Entry& entry) { return RemoveCollectionMember(entry); },
              [this](std::vector<std::string> order) { ArrangeLaunchpad(std::move(order)); },
              [this](POINT screen) { return DragHover(screen); },
              [this](const dock::Entry& entry, POINT screen) {
                  if (!DragHover(screen)) return false;
                  const bool accepted = ActiveDock().DropPathsAt({entry.path}, screen);
                  ActiveDock().DragLeave();
                  return accepted;
              },
              [this] { ActiveDock().DragLeave(); },
              {},
              [this](bool maximized) {
                  // The window already started its transition. Reapplying the
                  // whole desktop here would relayout every Dock mid-frame.
                  if (stopped || applying || !ready) {
                      launchpad.SetMaximized(prefs.launchpadMaximized);
                      return;
                  }
                  auto next = prefs;
                  next.launchpadMaximized = maximized;
                  const bool saved = Save(next);
                  if (saved) {
                      prefs.launchpadMaximized = maximized;
                      load = "loaded";
                      error.clear();
                  } else {
                      error = launchpad.SetMaximized(prefs.launchpadMaximized) ? "save" : "rollback";
                  }
                  Changed(saved);
              },
              [this] {
                  // An explicit Shell image-cache change can affect targets
                  // whose shortcut file itself was not rewritten.
                  icons.Invalidate(requestedIconPaths);
              },
              [this] { UpdateIcons(); },
              [this] { return pendingMenu && pendingMenu->FromLaunchpad(); },
              [this](BYTE opacity) {
                  if (launchpadSlot && *launchpadSlot < projected.size() && ready && !stopped && prefs.enabled)
                      docks[*launchpadSlot]->SetLaunchpadReturnOpacity(opacity);
              }}),
          collectionPopup(i, PopupPorts(), LaunchpadWindow::Presentation::CollectionPopup) {
        std::wstring module(32768, L'\0');
        const auto moduleLength = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
        if (moduleLength && moduleLength < module.size()) {
            module.resize(moduleLength);
            artworkDirectory = std::filesystem::path(module).parent_path() / L"ui/assets/dock";
        } else module.clear();
        if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(module))) lumePath = *normalized;
        docks.push_back(std::make_unique<DockWindow>(instance, Ports(0)));
        screens = ReadScreens();
        Load();
        BindLegacyScreen();
    }
    LaunchpadPorts PopupPorts() {
        LaunchpadPorts p;
        p.entries = [this] {
            const auto* collection = dock::FindCollection(prefs, popupId);
            return collection ? dock::CollectionItems(*collection, pathKey) : std::vector<dock::Entry>{};
        };
        p.icon = [this](const std::string& path) { return icons.Find(OrganizerWide(path)); };
        p.open = [this](const dock::Entry& entry) {
            if (prefs.animation) {
                const auto key = dock::CollectionKey(popupId);
                const auto group = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.path == key; });
                if (group != items.end()) ActiveDock().RecordAppClick(group - items.begin(), dock_sources::ShortcutTarget(entry.path));
            }
            OpenOrganizerTarget(OrganizerWide(entry.path));
        };
        p.context = [this](const dock::Entry& entry, POINT point) { PopupEntryMenu(entry, point); };
        p.backgroundContext = [this](POINT point) { PopupMenu(point); };
        p.back = [this] { collectionPopup.Hide(); };
        p.rename = [this](const std::string& id, const std::string& title) { RenameCollectionEntry(id, title); };
        p.dropIntoCollection = [this](const std::vector<std::string>& paths, const std::string& id) { return DropIntoCollection(paths, id); };
        p.dropPaths = [this](const std::vector<std::string>& paths) { return DropIntoCollection(paths, popupId); };
        p.arrange = [this](std::vector<std::string> paths) {
            auto next = prefs;
            if (dock::ArrangeCollection(next, popupId, std::move(paths), pathKey) == dock::Change::Changed) Update(next);
        };
        p.dragOutside = [this](POINT point) { return DragHover(point); };
        p.dropOutside = [this](const dock::Entry& entry, POINT point) { return DropFromPopup(entry, point); };
        p.leaveOutside = [this] { ActiveDock().DragLeave(); };
        return p;
    }
    bool OnDock(const std::string& id) const {
        return std::find(prefs.dockCollections.begin(), prefs.dockCollections.end(), id) != prefs.dockCollections.end();
    }
    void ShowCollection(const std::string& id) {
        const auto* collection = dock::FindCollection(prefs, id);
        if (!collection) return;
        if (collectionPopup.Visible() && popupId == id) { collectionPopup.Hide(); return; }
        launchpad.Hide();
        popupId = id;
        collectionPopup.SetCollection(id, collection->title);
        RECT anchor = ActiveDock().ScreenBounds();
        for (std::size_t n = 0; n < items.size(); ++n)
            if (items[n].kind == dock::Kind::Collection && items[n].path == dock::CollectionKey(id)) { anchor = ActiveDock().IconBounds(n); break; }
        if (!collectionPopup.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic)) { error = "collection-popup"; Changed(false); }
    }
    void SyncPopup() {
        if (!collectionPopup.Visible()) return;
        const auto* collection = dock::FindCollection(prefs, popupId);
        if (!collection || !OnDock(popupId)) { collectionPopup.Hide(); return; }
        collectionPopup.SetCollection(popupId, collection->title);
        collectionPopup.SetMaterial(prefs.frosted, prefs.transparent, prefs.acrylic);
    }
    void CollectionMenu(const std::string& id, HWND owner, POINT point) {
        const auto* found = dock::FindCollection(prefs, id);
        if (!found) return;
        const auto title = found->title;
        const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(owner, point); });
        if (stopped || !ready) return;
        if (command == RenameCollectionCommand) {
            if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
            collectionPopup.BeginRename(id, title);
        } else if (command == DeleteCollectionCommand) DeleteCollection(id);
    }
    void PopupMenu(POINT point) { const auto id = popupId; CollectionMenu(id, collectionPopup.Handle(), point); }
    bool DropFromPopup(const dock::Entry& entry, POINT point) {
        if (!DragHover(point)) { ActiveDock().DragLeave(); return false; }
        const auto target = ActiveDock().CollectionTarget();
        const auto slot = ActiveDock().DragSlot();
        if (!target.empty() && RecycleBinItem(target)) {
            const bool accepted = ActiveDock().DropPathsAt({entry.path}, point);
            ActiveDock().DragLeave();
            return accepted;
        }
        ActiveDock().DragLeave();
        if (dock::IsCollectionKey(target)) return DropIntoCollection({entry.path}, target.substr(11));
        if (slot == DockWindow::None) return false;
        auto next = prefs;
        const bool isLume = !lumePath.empty() && pathKey(entry.path) == pathKey(lumePath);
        const auto change = isLume
            ? dock::RemoveFromCollection(next, popupId, entry.path, pathKey)
            : dock::MoveFromDockCollection(next, popupId, entry.path, slot, pathKey);
        if (change != dock::Change::Changed) { error = "limit"; Changed(false); return false; }
        if (isLume) {
            next.lumeVisible = true;
            next.lumePosition = static_cast<int>(std::min(slot, next.pinned.size()));
        }
        const bool ok = Apply(std::move(next)); Changed(ok); return ok;
    }
    void PopupEntryMenu(const dock::Entry& entry, POINT point) {
        const auto path = entry.path;
        const auto id = popupId;
        const auto command = Menu([&] { return LumeWidgetMenu::ShowDockItem(collectionPopup.Handle(), point, false, false, true,
            false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(path)); });
        if (stopped || !ready) return;
        if (command == Reveal) { collectionPopup.Hide(); RevealPath(path); return; }
        if (command != Pin && command != RemoveFromCollectionCommand) return;
        auto next = prefs;
        if (dock::MoveFromDockCollection(next, id, path, 0, pathKey) == dock::Change::Changed) Update(next);
    }
    ~Impl() { Shutdown(); }
    // Preferences: backup-protected atomic replacement, as the radial menu does.
    void Load() {
        prefs.animation = options.defaultAnimation;
        if (options.preferencesPath.empty()) { load = "failed"; return; }
        std::string text;
        for (const auto& path : {options.preferencesPath, options.preferencesPath + ".bak"}) {
            if (!files.Exists(path)) continue;
            if (files.ReadBounded(path, dock::MaxPreferencesBytes, text) &&
                dock::Decode(text, prefs, pathKey, options.defaultAnimation)) {
                load = path == options.preferencesPath ? "loaded" : "recovered";
                if (!options.preserveEdgeSummon && prefs.summonMode == dock::SummonMode::Edge) {
                    prefs.summonMode = dock::SummonMode::Shortcut;
                    Save(prefs);
                }
                return;
            }
            load = "failed";
        }
    }
    bool Save(const dock::Preferences& value) {
        const auto& path = options.preferencesPath;
        std::string text;
        if (path.empty() || !dock::Encode(value, text)) return false;
        std::string original;
        bool valid = false;
        if (files.Exists(path)) {
            dock::Preferences old;
            valid = files.ReadBounded(path, dock::MaxPreferencesBytes, original) && dock::Decode(original, old, pathKey);
            if (!valid) {
                bool isolated = false;
                for (unsigned i = 0; i < 1024; ++i) {
                    const auto destination = path + ".corrupt" + (i ? "." + std::to_string(i) : "");
                    if (!files.Exists(destination)) { isolated = files.Rename(path, destination); break; }
                }
                if (!isolated) return false;
            }
        }
        const auto temporary = path + ".tmp", backup = path + ".bak.tmp";
        const auto failed = [&] { files.Remove(temporary); files.Remove(backup); return false; };
        if (!files.Write(temporary, text)) return failed();
        if (valid && (!files.Write(backup, original) || !files.Rename(backup, path + ".bak"))) return failed();
        if (!files.Rename(temporary, path)) return failed();
        return true;
    }
    static DockAppearance Look(const dock::Preferences& value) {
        DockAppearance look;
        look.frosted = value.frosted;
        look.transparent = value.transparent;
        look.acrylic = value.acrylic;
        look.animation = value.animation;
        look.reflection = value.reflection;
        look.reflectionRatio = value.reflectionRatio;
        look.reflectionTransparency = value.reflectionTransparency;
        look.iconScale = value.iconScale;
        look.position = value.position;
        look.positionMode = value.positionMode;
        look.positionOffset = value.positionOffset;
        look.bottomOffset = value.bottomOffset;
        look.edge = value.edge;
        look.iconSpacing = value.iconSpacing;
        return look;
    }
    void ResetLook(dock::Preferences& value) const {
        value.frosted = value.transparent = value.acrylic = value.reflection = false;
        value.reflectionRatio = dock::DefaultReflectionRatio;
        value.reflectionTransparency = dock::DefaultReflectionTransparency;
        value.showRunning = true;
        value.animation = options.defaultAnimation;
        value.animateRestore = value.animateLaunch = value.animateClose = true;
        value.animationDuration = dock::DefaultAnimationDurationMs;
        value.showStartMenu = true;
        value.launchpadEnabled = true;
        value.edge = dock::Edge::Bottom;
        value.screen = -1;
        value.screenIdentity.clear();
        value.iconScale = dock::DefaultIconScale;
        value.position = dock::DefaultPosition;
        value.positionMode = dock::PositionCenter;
        value.positionOffset = dock::DefaultPositionOffset;
        value.bottomOffset = dock::DefaultBottomOffset;
        value.iconSpacing = dock::DefaultIconSpacing;
        value.launchpadScale=dock::DefaultLaunchpadScale;
        value.launchpadIconScale=dock::DefaultLaunchpadIconScale;
        value.launchpadMaximized = false;
        value.lumeVisible = true;
        value.lumePosition = 0;
    }
    bool Running() const { return ready && ActiveDock().Visible(); }
    std::wstring State(bool applied = false, bool saved = false) const {
        std::size_t missingIcons=0;
        for(const auto& item:items)
            if(item.kind!=dock::Kind::Launchpad&&item.kind!=dock::Kind::Separator&&item.kind!=dock::Kind::Collection&&
               item.kind!=dock::Kind::SystemTray&&item.kind!=dock::Kind::StartMenu&&item.kind!=dock::Kind::NotificationArea&&
               !icons.Find(OrganizerWide(item.kind==dock::Kind::Lume?lumePath:item.path)))++missingIcons;
        const auto& inventory = screens;
        int selected = prefs.screen < 0 ? Primary(inventory) : SelectedScreen(inventory);
        if (prefs.screen > 0 && !selected)
            selected = std::min(64, std::max(prefs.screen, static_cast<int>(inventory.size()) + 1));
        std::vector<std::string> names;
        for (const auto& screen : inventory) names.push_back(OrganizerUtf8(screen.friendlyName));
        const auto text = nlohmann::json{{"version", 1}, {"screen", selected}, {"screenNames", names},
            {"screenCount", inventory.size()}, {"type", "dock-state"}, {"enabled", prefs.enabled},
            {"running", Running()}, {"visibleItems", items.size()}, {"layersVisible", ActiveDock().LayersVisible()},
            {"missingIcons",missingIcons}, {"iconCachePaths",icons.CachedPaths()},
            {"material", prefs.transparent ? "none" : prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"reflection", prefs.reflection}, {"showRunning", prefs.showRunning}, {"runningPreview", prefs.runningPreview},
            {"animation",prefs.animation},{"animateRestore",prefs.animateRestore},{"animateLaunch",prefs.animateLaunch},
            {"animateClose",prefs.animateClose},{"animationDuration",prefs.animationDuration}, {"iconScale", prefs.iconScale},
            {"reflectionRatio", prefs.reflectionRatio}, {"reflectionTransparency", prefs.reflectionTransparency},
            {"systemTray", dock::SystemTrayAvailable && prefs.controlCenter},
            {"showNotificationArea", prefs.showNotificationArea},
            {"summonEnabled",prefs.summonEnabled}, {"summonShortcutCode",prefs.summonShortcutCode},
            {"summonMode",dock::SummonModeName(prefs.summonMode)},
            {"summonHotkeyRegistered",summonHotkeyRegistered},
            {"launchpadScale",prefs.launchpadScale},{"launchpadIconScale",prefs.launchpadIconScale},
            {"launchpadMaximized",prefs.launchpadMaximized},{"launchpadRemoved",prefs.removed.size()},
            {"position", prefs.position},
            {"positionMode",prefs.positionMode==dock::PositionLeft?"left":prefs.positionMode==dock::PositionRight?"right":"center"},
            {"positionOffset",prefs.positionOffset}, {"bottomOffset", prefs.bottomOffset}, {"iconSpacing", prefs.iconSpacing},
            {"edge", dock::EdgeName(prefs.edge)}, {"showStartMenu", prefs.showStartMenu}, {"launchpadEnabled", prefs.launchpadEnabled},
            {"pinned", prefs.pinned.size()}, {"added", prefs.added.size()},
            {"materialStatus", MaterialStatus(ActiveDock().MaterialState())}, {"loadStatus", load}, {"error", error},
            {"result", applied ? "applied" : "snapshot"}, {"saved", saved}}.dump();
        return OrganizerWide(text);
    }
    std::shared_ptr<const WidgetBitmap> DockArtwork(Artwork id) {
        static constexpr std::array names{L"recycle-bin.png"};
        const auto index = static_cast<std::size_t>(id);
        auto& cached = artwork[index];
        if (!cached.attempted && !artworkDirectory.empty()) {
            cached.attempted = true;
            cached.bitmap = ReadDockArtwork(artworkDirectory / names[index]);
        }
        return cached.bitmap;
    }
    std::shared_ptr<const WidgetBitmap> Icon(const dock::Item& item) {
        switch (item.kind) {
        case dock::Kind::Launchpad:
        case dock::Kind::SystemTray:
        case dock::Kind::NotificationArea:
            return {};
        case dock::Kind::Running:
        case dock::Kind::Window:
            // Explorer locations arrive as canonical shell targets, not shortcuts.
            if (item.path.compare(0, 2, "::") != 0) break;
            [[fallthrough]];
        case dock::Kind::Pinned:
            if (!item.path.empty() && RecycleBinItem(item.path))
                if (const auto bitmap = DockArtwork(Artwork::RecycleBin)) return bitmap;
            break;
        default: break;
        }
        const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
        return path.empty() ? nullptr : icons.Find(OrganizerWide(path));
    }
    void UpdateIcons() {
        if (!helper) return;
        std::vector<std::wstring> paths;
        for (const auto& item : items) {
            if (item.kind == dock::Kind::Collection) {
                for (const auto& member : item.previewPaths) paths.push_back(OrganizerWide(member));
            } else {
                const auto& path = item.kind == dock::Kind::Lume ? lumePath : item.path;
                if (!path.empty()) paths.push_back(OrganizerWide(path));
            }
        }
        // Keep the visible page ahead of background inventory so every page
        // can load its real icons while the cache remains bounded.
        if (launchpad.Visible())
            for (const auto& entry : launchpad.IconEntries()) {
                if (entry.collection) {
                    for (const auto& member : entry.previewPaths) paths.push_back(OrganizerWide(member));
                } else paths.push_back(OrganizerWide(entry.path));
            }
        if (!lumePath.empty()) paths.push_back(OrganizerWide(lumePath));
        // Keep collection previews warm before the rest of a large launchpad.
        for (const auto& collection : prefs.collections) {
            const auto members = dock::CollectionItems(collection, pathKey);
            for (std::size_t i = 0; i < std::min<std::size_t>(4, members.size()); ++i)
                paths.push_back(OrganizerWide(members[i].path));
        }
        // Prepare/Show inventories the desktop. Do not enumerate both desktop
        // folders on the first frame or on every running-window change.
        for (const auto& entry : dock::LaunchpadItems(launchpadDesktop, prefs.added, prefs.order, pathKey, searchKey,
                                                      {}, prefs.removed))
                paths.push_back(OrganizerWide(entry.path));
        unsigned dpi = 96;
        for (std::size_t slot = 0; slot < projected.size(); ++slot)
            dpi = std::max(dpi, GetDpiForWindow(docks[slot]->Handle()));
        if (launchpad.Visible()) dpi = std::max(dpi, GetDpiForWindow(launchpad.Handle()));
        if (!dpi) dpi = 96;
        // Large enough for a fully magnified icon, so hovering never enlarges a small bitmap.
        iconPixels = std::min(256u, static_cast<unsigned>(std::ceil(DockWindow::IconSize * DockWindow::MaxScale * dpi / 96 * prefs.iconScale / 100)));
        const float launchpadIconSide=LaunchpadWindow::FullScreenOnly||
            (LaunchpadWindow::MaximizeAvailable&&prefs.launchpadMaximized)?88.f:52.f;
        iconPixels=std::max(iconPixels,std::min(256u,static_cast<unsigned>(std::ceil(launchpadIconSide*dpi/96*prefs.launchpadIconScale/100))));
        // Keep the Dock's own icons first when the launchpad pushes the unique
        // path count past the cache bound. The cache validates before mutating,
        // so a rejected update still retains the previous visible icons.
        std::set<std::wstring> seen;
        std::vector<std::wstring> unique;
        unique.reserve(std::min(paths.size(), MaxIconPaths));
        for (auto& path : paths) {
            if (!seen.insert(path).second) continue;
            if (unique.size() >= MaxIconPaths) break;
            unique.push_back(std::move(path));
        }
        const HWND target = helper;
        if (!icons.SetPaths(unique, [target,pending=iconNotificationPending] {
                if(!pending->exchange(true)&&!PostMessageW(target,IconsUpdated,0,0))pending->store(false);
            }, iconPixels))
            OutputDebugStringW(L"Lume Dock icon cache update rejected\n");
        else requestedIconPaths = std::move(unique);
    }
    void ResolveTargets() {
        targets.clear();
        pinIds.clear();
        shortcutCache.Refresh(prefs.pinned);
        for (const auto& path : prefs.pinned) {
            std::string id;
            const auto original = dock_sources::ShortcutTarget(path, &id);
            targets.push_back(dock_sources::RepairDockTarget(original));
            pinIds.push_back(std::move(id));
        }
        collectionTargets.clear();
        if (!prefs.animation) return;
        for (const auto& id : prefs.dockCollections) {
            const auto* group = dock::FindCollection(prefs, id);
            if (!group) continue;
            auto& programs = collectionTargets[id];
            for (const auto& path : group->paths) {
                auto target = dock_sources::ShortcutTarget(path);
                const auto key = pathKey(target);
                if ((key.size() >= 4 && key.compare(key.size() - 4, 4, ".exe") == 0) || DockShellLocation(OrganizerWide(target)))
                    programs.push_back(std::move(target));
            }
        }
    }
    std::size_t ResolveDockItem(std::size_t index) const {
        const auto displayed = ActiveDock().ItemAt(index);
        if (!displayed) return DockWindow::None;
        const auto key = dock::MotionKey(*displayed);
        for (std::size_t i = 0; i < items.size(); ++i)
            if (dock::MotionKey(items[i]) == key) return i;
        return DockWindow::None;
    }
    bool Refresh(bool force = false) {
        if (!ready) return false;
        if (gameIdle && !force && !summoned) return true;
        bool inventoryChanged = false;
        const auto now = GetTickCount64();
        if (!force && motionCheckAt && now >= motionCheckAt) PollMotion();
        if (force || now - checkedScreens >= 1000) {
            checkedScreens = now;
            auto inventory = ReadScreens();
            if (!inventory.empty() && inventory != screens) {
                inventoryChanged = true;
                screens = std::move(inventory);
                BindLegacyScreen();
            }
        }
        auto desired = Targets();
        if (desired.empty()) { diag::Log("dock", "restore: no display available"); return false; }
        const bool moved = desired != projected;
        if (!force && !moved)
            for (const auto& strip : statusStrips) strip->Refresh();
        auto running = dock_sources::RunningApps();
        // The right side represents open apps independently of pinned shortcuts
        // and collections on the left.
        const bool managerOpen = managerVisible && managerVisible();
        if (managerOpen && options.managerWindow && !lumePath.empty())
            running.push_back({lumePath, "Lume", false, reinterpret_cast<std::uint64_t>(options.managerWindow())});
        auto next = dock::DockItemsFor(prefs, targets, running, pathKey, lumePath, managerOpen, collectionTargets, pinIds);
        for (auto& item : next)
            if (item.kind == dock::Kind::Lume) item.running = managerOpen;
        // Explorer can hide one of the two layered Dock windows while
        // restarting its desktop host. Keep refreshing in that state so the
        // Dock re-shows and restacks instead of waiting for a process restart.
        if (!force && !moved && SameItems(next, items) && std::all_of(docks.begin(), docks.begin() + projected.size(),
                [](const auto& window) { return window->LayersVisible(); })) {
            for (std::size_t slot = 0; slot < projected.size(); ++slot) docks[slot]->RefreshPreview();
            if (inventoryChanged && notify) notify(State(), false);
            return true;
        }
        items = std::move(next);
        if (moved) {
            // Temporarily revealing an auto-hidden taskbar can change rcWork
            // during the request without changing the destination display.
            if (desired.size() != projected.size() ||
                !std::equal(desired.begin(), desired.end(), projected.begin(), [](const auto& a, const auto& b) {
                    return a.device == b.device && a.identity == b.identity && EqualRect(&a.bounds, &b.bounds);
                })) trayRequests.Cancel();
            EndSummon();
            controlCenter.Close(); collectionPopup.Hide(); launchpad.Hide();
            activeSlot = 0;
        }
        while (docks.size() < desired.size()) docks.push_back(std::make_unique<DockWindow>(instance, Ports(docks.size())));
        for (std::size_t slot = desired.size(); slot < projected.size(); ++slot) docks[slot]->Stop();
        projected = std::move(desired);
        if (moved) ResetSummonEdge();
        auto look = Look(prefs);
        for (std::size_t slot = 0; slot < projected.size(); ++slot) {
            look.monitor = projected[slot];
            if (!docks[slot]->Show(items, look)) {
                diag::Log("dock", "window show or paint failed, slot=" + std::to_string(slot));
                error = "runtime"; return false;
            }
        }
        UpdateIcons();
        SyncLaunchpadDock();
        if (!prefs.statusIcons || gameIdle) statusStrips.clear();
        else if (force || moved || statusStrips.size()!=projected.size()) {
            statusStrips.resize(projected.size());
            for (std::size_t slot=0; slot<projected.size(); ++slot) {
                auto& strip=statusStrips[slot];
                if (!strip) strip=std::make_unique<Strip>();
                auto work=projected[slot].work;
                const auto bar=docks[slot]->ScreenBounds();
                if (prefs.edge==dock::Edge::Top) work.top=std::max(work.top,bar.bottom);
                if (prefs.edge==dock::Edge::Right) work.right=std::min(work.right,bar.left);
                if (!strip->Show(instance,work,[this,slot](Strip::Icon icon,RECT anchor,bool right) {
                    ActivateStatus(slot,icon,anchor,right);
                })) {
                    diag::Log("dock","status icons unavailable");
                    statusStrips.clear();
                    return false;
                }
            }
        }
        if (prefs.controlCenter && !controlCenter.IsOpen())
            controlCenter.Prewarm(instance, ActiveDock().Handle(), ControlCenterLook());
        if (inventoryChanged && !applying && notify) notify(State(), false);
        return true;
    }
    bool WantsEdgeSummon() const {
        return ready && helper && !stopped && !gameIdle && !summonCapturing && prefs.enabled && prefs.summonEnabled &&
            prefs.summonMode == dock::SummonMode::Edge;
    }
    bool EnsureSummonMouseHook() {
        if (!summonMouseHook)
            summonMouseHook = SetWindowsHookExW(WH_MOUSE_LL, SummonMouse, GetModuleHandleW(nullptr), 0);
        return summonMouseHook != nullptr;
    }
    void ReleaseSummonMouseHook() {
        if (summonMouseHook) { UnhookWindowsHookEx(summonMouseHook); summonMouseHook = nullptr; }
    }
    void CancelEdgeSummon() {
        if (edgeSummonAt && helper) KillTimer(helper, EdgeSummonTimer);
        edgeSummonAt = 0;
        pendingEdgeSummon.reset();
    }
    void ResetSummonEdge() {
        CancelEdgeSummon();
        if (!WantsEdgeSummon()) return;
        POINT cursor{};
        summonEdge.Reset(GetCursorPos(&cursor) ? std::optional<POINT>{cursor} : std::nullopt, projected, prefs.edge);
    }
    void UpdateSummonTriggers(bool resetEdge = false) {
        if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
        summonHotkeyRegistered = false;
        const auto code = prefs.summonShortcutCode;
        if (!prefs.enabled || !prefs.summonEnabled || (prefs.summonMode == dock::SummonMode::Shortcut && !code)) EndSummon();
        if (WantsEdgeSummon()) {
            if (resetEdge || !summonMouseHook) ResetSummonEdge();
            EnsureSummonMouseHook();
            return;
        }
        CancelEdgeSummon();
        if (!summoned) ReleaseSummonMouseHook();
        if (!helper || !ready || !prefs.enabled || !prefs.summonEnabled || !code || summonCapturing ||
            prefs.summonMode != dock::SummonMode::Shortcut) return;
        const unsigned encoded = code / 256;
        UINT modifiers = MOD_NOREPEAT;
        if (encoded & 1) modifiers |= MOD_ALT;
        if (encoded & 2) modifiers |= MOD_CONTROL;
        if (encoded & 4) modifiers |= MOD_SHIFT;
        if (encoded & 8) modifiers |= MOD_WIN;
        summonHotkeyRegistered = RegisterHotKey(helper, SummonHotkeyId, modifiers, code % 256) != FALSE;
    }
    void EndSummon() {
        CancelEdgeSummon();
        const bool wasSummoned = summoned;
        summoned = false;
        if (!WantsEdgeSummon()) ReleaseSummonMouseHook();
        if (wasSummoned) docks[summonedSlot]->RestoreDesktopLayer();
    }
    void SyncLaunchpadDock() {
        if (!launchpadSlot) return;
        const auto slot = *launchpadSlot;
        // Keep the originating Dock under launchpad control through the fade.
        // A drag can change activeSlot without moving the launchpad.
        const bool open = launchpad.Visible();
        const bool coversScreen = launchpad.CoversScreen();
        if (!open && !coversScreen) launchpadSlot.reset();
        if (slot < projected.size() && ready && !stopped && prefs.enabled)
            docks[slot]->SetLaunchpadCover(coversScreen, coversScreen && !open);
    }
    void RaiseDock(std::size_t slot, bool allowFullscreen) {
        if (slot >= projected.size() || !docks[slot]->SummonTemporarily(allowFullscreen)) return;
        if (!EnsureSummonMouseHook()) { docks[slot]->RestoreDesktopLayer(); return; }
        activeSlot = summonedSlot = slot;
        summoned = true;
    }
    void BeginShortcutSummon() {
        if (stopped || summonCapturing || !prefs.enabled || !prefs.summonEnabled ||
            prefs.summonMode != dock::SummonMode::Shortcut || !prefs.summonShortcutCode || !summonHotkeyRegistered) return;
        if (summoned) {
            EndSummon();
            return;
        }
        POINT cursor{};
        if (GetCursorPos(&cursor)) for (std::size_t slot = 0; slot < projected.size(); ++slot)
            if (PtInRect(&projected[slot].bounds, cursor)) { activeSlot = slot; break; }
        if (gameIdle) Refresh(true);
        RaiseDock(activeSlot, true);
    }
    void BeginEdgeSummon(bool dwellElapsed) {
        if (!pendingEdgeSummon) return;
        if (dwellElapsed && (!edgeSummonAt || GetTickCount64() < edgeSummonAt)) return;
        if (!dwellElapsed && edgeSummonAt) return;
        const auto slot = *pendingEdgeSummon;
        POINT cursor{};
        if (!WantsEdgeSummon() || slot >= projected.size() ||
            !GetCursorPos(&cursor) || !DockSummonEdge::AtEdge(cursor, projected[slot], prefs.edge) ||
            !CurrentDesktopAcceptsInput() || ExplorerTaskbarAt(cursor) ||
            (summoned && docks[summonedSlot]->IsTemporarilySummoned())) {
            CancelEdgeSummon();
            return;
        }
        for (const auto button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
            if (GetAsyncKeyState(button) < 0) { CancelEdgeSummon(); return; }
        }
        if (!dwellElapsed && DockSummonEdge::Occupied(projected[slot], prefs.edge)) {
            edgeSummonAt = GetTickCount64() + EdgeSummonDwellMs;
            if (!SetTimer(helper, EdgeSummonTimer, EdgeSummonDwellMs, nullptr)) CancelEdgeSummon();
            return;
        }
        CancelEdgeSummon();
        summoned = false;
        RaiseDock(slot, false);
    }
    bool HitSummonedDock(POINT point) const {
        // The icon window includes transparent room for enlarged icons. Use
        // the actual hit so a click through this area dismisses the Dock.
        const HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
        return hit && (docks[summonedSlot]->OwnsInputWindow(hit) ||
                       hit == launchpad.Handle() || hit == launchpad.SearchHandle() ||
                       hit == collectionPopup.Handle() || hit == controlCenter.Handle());
    }
    static LRESULT CALLBACK SummonMouse(int code, WPARAM message, LPARAM data) {
        auto* self = current;
        const bool click = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
                           message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN;
        if (code == HC_ACTION && self && self->helper) {
            const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
            if (message == WM_MOUSEMOVE && self->WantsEdgeSummon()) {
                if (const auto slot = self->pendingEdgeSummon;
                    slot && (*slot >= self->projected.size() ||
                        !DockSummonEdge::AtEdge(mouse.pt, self->projected[*slot], self->prefs.edge)))
                    self->CancelEdgeSummon();
                const auto slot = self->summonEdge.Move(mouse.pt, self->projected, self->prefs.edge);
                if (slot && !self->pendingEdgeSummon &&
                    (!self->summoned || !self->docks[self->summonedSlot]->IsTemporarilySummoned()) &&
                    PostMessageW(self->helper, EdgeSummonRequested, 0, 0)) self->pendingEdgeSummon = slot;
            } else if (click && self->summoned && !self->HitSummonedDock(mouse.pt)) {
                PostMessageW(self->helper, SummonedDockDismissed, 0, 0);
            } else if (click && self->pendingEdgeSummon) {
                self->CancelEdgeSummon();
            }
        }
        return CallNextHookEx(self ? self->summonMouseHook : nullptr, code, message, data);
    }
    bool CreateHelper() {
        if (helper) return true;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = HelperProcedure;
        wc.lpszClassName = L"LumeDockSession";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        helper = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
        if (!helper) return false;
        current = this;
        hook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr, WindowEvent, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        // Minimized windows join and leave the Dock promptly.
        minimizeHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, WindowEvent, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!gameIdle) {
            SetTimer(helper, PollTimer, 3000, nullptr);
            SetTimer(helper, PrepareTimer, 2500, nullptr);
        }
        return true;
    }
    void DestroyHelper(bool keepIcons = false) {
        pendingMenu.reset();
        pendingRecycle.reset();
        if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
        summonHotkeyRegistered = false;
        EndSummon();
        ReleaseSummonMouseHook();
        CancelEdgeSummon();
        if (hook) { UnhookWinEvent(hook); hook = nullptr; }
        if (minimizeHook) { UnhookWinEvent(minimizeHook); minimizeHook = nullptr; }
        // Turning the Dock off must release workers, hooks and windows, but
        // completed icons remain useful for its next first paint. A full
        // shutdown still clears the cache.
        if (keepIcons) icons.Suspend();
        else icons.Stop();
        launchpadDesktop.clear();
        launchpadDesktopStamps.clear();
        requestedIconPaths.clear();
        iconNotificationPending=std::make_shared<std::atomic_bool>(false);
        if (helper) { DestroyWindow(helper); helper = nullptr; }
        if (current == this) current = nullptr;
    }
    static void CALLBACK WindowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD time) {
        if (!current || current->gameIdle || !current->helper || object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
        if (event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_DESTROY) current->trayRequests.Hidden(window, time);
        if (GetAncestor(window, GA_PARENT) != GetDesktopWindow()) return;
        const bool minimize = event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_SYSTEM_MINIMIZEEND;
        SetTimer(current->helper, SettleTimer, minimize ? 40 : 250, nullptr);
    }
    std::shared_ptr<const WidgetBitmap> Cover(const dock::Item& item) {
        if (item.kind != dock::Kind::Window || !options.nowPlaying) return nullptr;
        const auto now = GetTickCount64();
        if (!playingCheckedAt || now - playingCheckedAt >= 1000) { playingCheckedAt = now; playing = options.nowPlaying(); }
        if (!playing || !playing->cover || playing->app.empty()) return nullptr;
        // Desktop players publish their exe name or path ("QQMusic.exe"), Store
        // apps "Family!App": compare whole names, so QQ never takes QQMusic's cover.
        const auto lower = [](std::string text) {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        };
        const auto stem = lower(std::filesystem::u8path(item.path).stem().u8string());
        auto app = lower(playing->app);
        if (const auto slash = app.find_last_of("\\/"); slash != std::string::npos) app.erase(0, slash + 1);
        if (app.size() > 4 && app.compare(app.size() - 4, 4, ".exe") == 0) app.resize(app.size() - 4);
        const auto bang = app.find('!');
        const auto family = app.substr(0, std::min(app.find('_'), bang));
        const bool same = !stem.empty() && (app == stem || (bang != std::string::npos && (family == stem || app.substr(bang + 1) == stem)));
        return same ? playing->cover : nullptr;
    }
    static LRESULT CALLBACK HelperProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == WM_HOTKEY && w == SummonHotkeyId) { self->BeginShortcutSummon(); return 0; }
        if (self && message == EdgeSummonRequested) { self->BeginEdgeSummon(false); return 0; }
        if (self && message == WM_TIMER && w == EdgeSummonTimer) { self->BeginEdgeSummon(true); return 0; }
        if (self && message == SummonedDockDismissed) { self->EndSummon(); return 0; }
        if (self && message == DockShellMenuResultMessage) {
            if (l >= 0 && l <= static_cast<LPARAM>(DockShellMenuAction::Last))
                self->FinishDockShellMenu(w, static_cast<DockShellMenuAction>(l));
            return 0;
        }
        if (self && message == RecycleDropped) {
            self->CompleteRecycleRequest();
            return 0;
        }
        if (self && message == IconsUpdated) {
            self->iconNotificationPending->store(false);
            for (std::size_t slot = 0; slot < self->projected.size(); ++slot) self->docks[slot]->RequestPaint();
            self->launchpad.Invalidate(); self->collectionPopup.Invalidate(); return 0;
        }
        if (self && message == WM_TIMER && w == PrepareTimer) {
            KillTimer(hwnd, PrepareTimer);
            if (!self->gameIdle && self->Running() && self->prefs.launchpadEnabled) {
                self->launchpad.Prepare(self->ActiveDock().ScreenBounds(), self->prefs.frosted, self->prefs.edge, self->prefs.transparent, self->prefs.acrylic);
                self->UpdateIcons();
            }
            return 0;
        }
        if (self && message == WM_TIMER && w == MotionTimer) {
            self->PollMotion();
            return 0;
        }
        if (self && message == WM_TIMER && w == StartMenuTimer) {
            self->PollStartMenu();
            return 0;
        }
        if (self && message == WM_TIMER && (w == SettleTimer || w == PollTimer)) {
            if (w == SettleTimer) KillTimer(hwnd, SettleTimer);
            if (self->gameIdle && !self->summoned) return 0;
            self->Refresh();
            if(self->ready&&!self->icons.RetryMissing())OutputDebugStringW(L"Lume Dock icon recovery rejected\n");
            return 0;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
    bool Runtime(const dock::Preferences& value, bool restoring = false) {
        FinishMotionStart();
        if (!value.enabled || !value.animation || gameIdle) motionCheckAt = 0;
        if (!value.enabled) {
            ready = false;
            launchpad.Stop();
            collectionPopup.Stop();
            StopDocks();
            DestroyHelper(true);
            items.clear();
            return animation.Stop();
        }
        if (!CreateHelper()) {
            diag::Log("dock", "helper creation failed, win32=" + std::to_string(GetLastError()));
            return false;
        }
        ready = true;
        if (!Refresh(true)) return false;
        if (value.launchpadEnabled) {
            launchpad.SetMaterial(value.frosted, value.transparent, value.acrylic);
            collectionPopup.SetMaterial(value.frosted, value.transparent, value.acrylic);
            if (!launchpad.SetAppearance(value.launchpadScale, value.launchpadIconScale)) {
                diag::Log("dock", "launchpad appearance failed");
                return false;
            }
            if (!launchpad.SetMaximized(value.launchpadMaximized)) return false;
        } else {
            launchpad.Stop();
        }
        SyncLaunchpadDock();
        if (!ActiveDock().Visible()) return false;
        // An unavailable optional animation host must not prevent a visible
        // Dock from opening or saving changes. Reuse the sign-in retry path.
        if (value.animation && !gameIdle &&
            (restoring || (options.deferAnimationStartup && !animation.Snapshot().running))) {
            // A change to the bar's appearance should not bypass a busy
            // owner's backoff. The next attempt reads the latest settings.
            if (!restoring && motionAttempts && motionCheckAt > GetTickCount64()) return true;
            motionAttempts = 0;
            BeginMotionStart();
            return true;
        }
        const auto motion = MotionSettings(value);
        const bool configured = animation.Configure(motion);
        if (configured && motion.enabled) {
            motionAttempts = 0;
            motionCheckAt = GetTickCount64() + MotionHealthMs;
        }
        return configured;
    }
    minimize_animation::Preferences MotionSettings(const dock::Preferences& value) const {
        minimize_animation::Preferences motion;
        motion.enabled = value.enabled && value.animation && !gameIdle;
        motion.dockOnly = true;
        motion.durationMs = value.animationDuration;
        motion.restore = value.animateRestore;
        motion.launch = value.animateLaunch;
        motion.close = value.animateClose;
        motion.unhideTaskbar = false;
        return motion;
    }
    // Host startup can wait seconds for each architecture at sign-in. Keep
    // window creation and icon delivery on the UI thread independent of it.
    // Only the worker touches animation until its future has been collected.
    void BeginMotionStart() {
        if (!Running() || !prefs.animation || gameIdle || stopped || !helper || motionStart.valid()) return;
        motionCheckAt = 0;
        ++motionAttempts;
        try {
            motionStart = std::async(std::launch::async, [this, motion = MotionSettings(prefs)] {
                return animation.Configure(motion);
            });
        } catch (...) {
            diag::Log("dock", "animation worker unavailable");
            motionCheckAt = GetTickCount64() + MotionBackoffMs;
            return;
        }
        if (!SetTimer(helper, MotionTimer, 150, nullptr)) motionCheckAt = GetTickCount64() + 150;
    }
    bool FinishMotionStart() {
        if (helper) KillTimer(helper, MotionTimer);
        if (!motionStart.valid()) return true;
        try { return motionStart.get(); }
        catch (...) { diag::Log("dock", "animation startup exception"); return false; }
    }
    void PollMotion() {
        if (applying || stopped || !helper || gameIdle || !prefs.animation || !Running()) return;
        if (!motionStart.valid()) {
            KillTimer(helper, MotionTimer);
            const auto now = GetTickCount64();
            if (!motionCheckAt || now < motionCheckAt) return;
            // Reuse the normal Dock refresh after sign-in. Only the runtime
            // can decide whether the previous owner has released both hosts.
            if (animation.Snapshot().running) {
                motionCheckAt = now + MotionHealthMs;
                return;
            }
            BeginMotionStart();
            return;
        }
        if (motionStart.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        if (FinishMotionStart()) {
            motionAttempts = 0;
            motionCheckAt = GetTickCount64() + MotionHealthMs;
            return;
        }
        const auto state = animation.Snapshot();
        diag::Log("dock", std::string("animation unavailable: ") + MinimizeAnimationErrorName(state.error) +
                  " win32=" + std::to_string(state.systemError) + " attempt=" + std::to_string(motionAttempts));
        motionCheckAt = 0;
        if (state.error == MinimizeAnimationError::UnsupportedArchitecture ||
            state.error == MinimizeAnimationError::MissingHost || state.error == MinimizeAnimationError::InvalidSettings)
            return;
        const UINT delay = motionAttempts == 1 ? 3000 : 10000;
        motionCheckAt = GetTickCount64() + (motionAttempts <= 3 ? delay : MotionBackoffMs);
        if (motionAttempts < 3) SetTimer(helper, MotionTimer, delay, nullptr);
    }
    void SetGameIdle(bool idle) {
        if (gameIdle==idle) return;
        gameIdle=idle;
        if (idle) trayRequests.Cancel();
        if (!idle && !ready && prefs.enabled && !stopped && restoreAttempts && !restoreTimer) ScheduleRestore();
        if (!helper || !ready || stopped) return;
        FinishMotionStart();
        motionCheckAt = 0;
        for (std::size_t i=0;i<projected.size();++i) docks[i]->RefreshDesktopLayer();
        if (idle) {
            statusStrips.clear();
            controlCenter.Close();
            if (prefs.summonMode == dock::SummonMode::Edge) EndSummon();
            KillTimer(helper,PollTimer);
            KillTimer(helper,SettleTimer);
            KillTimer(helper,PrepareTimer);
            KillTimer(helper,StartMenuTimer);
            startMenuWaitUntil = 0;
            launchpad.Hide();
            collectionPopup.Hide();
            playing.reset(); playingCheckedAt=0;
        } else {
            SetTimer(helper,PollTimer,3000,nullptr);
            SetTimer(helper,PrepareTimer,2500,nullptr);
            Refresh(true);
        }
        if (prefs.summonMode == dock::SummonMode::Edge) UpdateSummonTriggers(true);
        if (!idle && prefs.animation) { motionAttempts = 0; BeginMotionStart(); }
        else animation.Configure(MotionSettings(prefs));
    }
    void CancelRestore() {
        if (!restoreTimer) return;
        KillTimer(nullptr, restoreTimer);
        restoreTimers.erase(restoreTimer);
        restoreTimer = 0;
    }
    static void CALLBACK RetryRestore(HWND, UINT, UINT_PTR timer, DWORD) {
        const auto it = restoreTimers.find(timer);
        if (it == restoreTimers.end()) return;
        auto* self = it->second;
        if (self->applying) return;
        self->CancelRestore();
        if (self->stopped || self->gameIdle || !self->prefs.enabled) return;
        const bool recovered = self->Restore(true);
        if (self->notify && (recovered || !self->restoreTimer))
            self->notify(self->State(), !recovered);
    }
    void ScheduleRestore() {
        static constexpr UINT delays[] = {750, 1500, 3000, 6000, 12000};
        if (restoreTimer || stopped || !prefs.enabled || restoreAttempts >= ARRAYSIZE(delays)) return;
        restoreTimer = SetTimer(nullptr, 0, delays[restoreAttempts++], RetryRestore);
        if (restoreTimer) restoreTimers.emplace(restoreTimer, this);
        else diag::Log("dock", "could not schedule recovery");
    }
    bool Restore(bool retry = false) {
        if (stopped || applying) return false;
        CancelRestore();
        if (!retry) restoreAttempts = 0;
        applying = true;
        ResolveTargets();
        const bool ok = Runtime(prefs, true);
        if (!ok) {
            Runtime({});
            error = "runtime";
            ScheduleRestore();
            diag::Log("dock", restoreTimer ? "restore failed, retry pending" : "restore failed, no retries left");
        } else {
            UpdateSummonTriggers(true);
            error.clear();
            if (retry) diag::Log("dock", "restored after retry " + std::to_string(restoreAttempts));
            restoreAttempts = 0;
        }
        applying = false;
        return ok;
    }
    bool Apply(dock::Preferences next, const std::function<bool()>& afterSave = {}) {
        if (stopped || applying || !dock::Valid(next, pathKey)) return false;
        applying = true;
        const auto previous = prefs;
        if (next.edge != prefs.edge || next.statusIcons != prefs.statusIcons ||
            next.showNotificationArea != prefs.showNotificationArea) trayRequests.Cancel();
        if (next.edge != prefs.edge || next.statusIcons != prefs.statusIcons || next.controlCenter != prefs.controlCenter) {
            collectionPopup.Hide();
            launchpad.Hide();
            controlCenter.Close();
        }
        prefs = next;
        ResolveTargets();
        const bool ok = Runtime(next);
        const bool saved = ok && Save(prefs);
        const bool synchronized = saved && (!afterSave || afterSave());
        if (!synchronized) {
            prefs = previous;
            const bool restored = !saved || Save(previous);
            ResolveTargets();
            const bool rollback = Runtime(previous, true);
            if (rollback) CancelRestore();
            else if (previous.enabled) ScheduleRestore();
            UpdateSummonTriggers(true);
            error = rollback && restored ? (ok ? "save" : "runtime") : "rollback";
            applying = false;
            return false;
        }
        CancelRestore();
        restoreAttempts = 0;
        const bool summonEdgeChanged = next.summonMode != previous.summonMode || next.edge != previous.edge ||
            next.summonEnabled != previous.summonEnabled;
        if (summonEdgeChanged && (next.summonMode == dock::SummonMode::Edge || previous.summonMode == dock::SummonMode::Edge)) EndSummon();
        UpdateSummonTriggers(summonEdgeChanged);
        load = "loaded";
        error.clear();
        applying = false;
        SyncPopup();
        return true;
    }
    void Changed(bool saved) { if (notify) notify(State(saved, saved), !saved); }
    void Update(dock::Preferences next) { const bool saved = Apply(std::move(next)); Changed(saved); }
    bool AddPath(const std::string& path, bool toLaunchpad) {
        if(stopped||applying)return false;
        auto next=prefs;
        const auto change=toLaunchpad?dock::Add(next,{path},pathKey):dock::Pin(next,path,pathKey);
        if(change==dock::Change::Unchanged)return true;
        if(change!=dock::Change::Changed){
            error=change==dock::Change::Limit?"limit":"invalid";Changed(false);return false;
        }
        const bool saved=Apply(std::move(next));
        Changed(saved);
        return saved;
    }
    bool RemapItemPaths(const std::string& from, const std::string& to, bool moveFile = false) {
        if (stopped || applying) return false;
        auto next = prefs;
        const auto change = dock::RenameItemPaths(next, from, to, pathKey);
        if (change != dock::Change::Changed && change != dock::Change::Unchanged) { error = "invalid"; return false; }
        if (change == dock::Change::Unchanged && !moveFile) return true;
        const auto original = OrganizerWide(from), target = OrganizerWide(to);
        if (moveFile && !RenameFileNoReplace(original, target)) { error = "target"; return false; }
        const bool saved = Apply(std::move(next), [&] { return !moveFile || !itemRenamed || itemRenamed(from, to); });
        if (!saved && moveFile && !RenameFileNoReplace(target, original)) error = "rollback";
        // A rollback must refresh after the file has regained its original name.
        ResolveTargets();
        Refresh(true);
        Changed(saved);
        return saved;
    }
    bool ToggleLaunchpad() {
        if (launchpad.Visible()) { launchpad.Hide(); return true; }
        return OpenLaunchpad(nullptr);
    }
    bool OpenLaunchpad(HMONITOR monitor) {
        if (!prefs.launchpadEnabled || !Running() || stopped) return false;
        std::optional<std::size_t> slot = activeSlot;
        RECT anchor = ActiveDock().ScreenBounds();
        if (monitor) {
            MONITORINFO info{sizeof(info)};
            if (!GetMonitorInfoW(monitor, &info)) return false;
            anchor = info.rcMonitor;
            // A menu bar may be present on more displays than the Dock.
            // A launchpad on such a display must not hide another screen's Dock.
            slot.reset();
            for (std::size_t i = 0; i < projected.size(); ++i) {
                if (MonitorFromRect(&projected[i].bounds, MONITOR_DEFAULTTONULL) != monitor) continue;
                slot = i;
                break;
            }
        }
        collectionPopup.Hide();
        if (launchpad.Visible()) {
            if (!monitor || MonitorFromWindow(launchpad.Handle(), MONITOR_DEFAULTTONULL) == monitor) return true;
            launchpad.Hide();
        }
        // Never resume the previous display's timeline, DPI or backing surface
        // on a different monitor. Release its coverage before assigning a slot.
        if (launchpad.CoversScreen() && MonitorFromWindow(launchpad.Handle(), MONITOR_DEFAULTTONULL) !=
            MonitorFromRect(&anchor, MONITOR_DEFAULTTOPRIMARY)) launchpad.Stop();
        // Reopening on another display can interrupt the previous close.
        if (launchpadSlot && launchpadSlot != slot && *launchpadSlot < projected.size())
            docks[*launchpadSlot]->SetLaunchpadCover(false);
        if (slot) activeSlot = *slot;
        launchpadSlot = slot;
        if (launchpad.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic)) return true;
        SyncLaunchpadDock();
        error = "launchpad"; Changed(false);
        return false;
    }
    void OpenWindowsStart(bool quickLinks) { OpenWindowsShortcut(quickLinks ? 'X' : 0); }
    void OpenWindowsShortcut(WORD key) {
        launchpad.Hide();
        controlCenter.Close();
        EndSummon();
        if (GetAsyncKeyState(VK_LWIN) < 0 || GetAsyncKeyState(VK_RWIN) < 0 ||
            GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_MENU) < 0 ||
            GetAsyncKeyState(VK_SHIFT) < 0 || (key && GetAsyncKeyState(key) < 0)) return;
        // Use Explorer's own Start, search and notification surfaces.
        INPUT input[4]{};
        const UINT count = key ? 4u : 2u;
        for (UINT i = 0; i < count; ++i) {
            const bool win = i == 0 || i == count - 1;
            input[i].type = INPUT_KEYBOARD;
            input[i].ki.wVk = win ? VK_LWIN : key;
            input[i].ki.dwFlags = (win ? KEYEVENTF_EXTENDEDKEY : 0) | (i >= count / 2 ? KEYEVENTF_KEYUP : 0);
        }
        const auto send = [&](UINT n, INPUT* keys) {
            return options.sendStartInput ? options.sendStartInput(n, keys, sizeof(INPUT)) : SendInput(n, keys, sizeof(INPUT));
        };
        const UINT sent = send(count, input);
        if (sent && sent < count) {
            // A short write must only release keys that this request pressed.
            const UINT releases = key && sent == 2 ? 2u : 1u;
            send(releases, input + count - releases);
        }
        // Win 键可能被键盘锁或系统策略静默吞掉；只有左键打开开始菜单才等一小会儿看是否打开。
        KillTimer(helper, StartMenuTimer);
        startMenuWaitUntil = 0;
        if (key || sent != count) return;
        startMenuWaitUntil = GetTickCount64() + StartMenuWaitMs;
        SetTimer(helper, StartMenuTimer, StartMenuProbeMs, nullptr);
    }
    // 开始菜单宿主进程是否已经在前台；只认这几个进程，通知弹窗之类抢前台不会被当成已打开。
    static bool StartMenuForeground() {
        const HWND window = GetForegroundWindow();
        if (!window) return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pid) return false;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return false;
        wchar_t path[MAX_PATH]{};
        DWORD length = ARRAYSIZE(path);
        const bool ok = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
        CloseHandle(process);
        if (!ok) return false;
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        return _wcsicmp(name, L"StartMenuExperienceHost.exe") == 0 || _wcsicmp(name, L"SearchApp.exe") == 0 ||
               _wcsicmp(name, L"SearchHost.exe") == 0;
    }
    void PollStartMenu() {
        KillTimer(helper, StartMenuTimer);
        if (!startMenuWaitUntil) return;
        const bool opened = options.startMenuVisible ? options.startMenuVisible() : StartMenuForeground();
        if (opened) { startMenuWaitUntil = 0; return; }
        if (GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_ESCAPE) < 0) { startMenuWaitUntil = 0; return; }
        if (GetTickCount64() < startMenuWaitUntil) { SetTimer(helper, StartMenuTimer, StartMenuProbeMs, nullptr); return; }
        // Ctrl+Esc 是 Windows 自带的开始菜单备用快捷键，只在 Win 键没有打开时补发。
        startMenuWaitUntil = 0;
        INPUT fallback[4]{};
        const WORD keys[4] = {VK_CONTROL, VK_ESCAPE, VK_ESCAPE, VK_CONTROL};
        for (UINT i = 0; i < 4; ++i) {
            fallback[i].type = INPUT_KEYBOARD;
            fallback[i].ki.wVk = keys[i];
            fallback[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
        }
        const auto send = [&](UINT n, INPUT* inputs) {
            return options.sendStartInput ? options.sendStartInput(n, inputs, sizeof(INPUT)) : SendInput(n, inputs, sizeof(INPUT));
        };
        const UINT sent = send(4u, fallback);
        if (sent && sent < 4u) {
            // A short write must only release keys that this request pressed.
            const UINT releases = sent == 2u ? 2u : 1u;
            send(releases, fallback + 4u - releases);
        }
    }
    void ActivateStatus(std::size_t slot,Strip::Icon icon,RECT anchor,bool right) {
        if (!ready || stopped || slot>=statusStrips.size() || slot>=projected.size()) return;
        using Icon=Strip::Icon;
        using Page=ControlCenterWindow::Page;
        const HWND owner=docks[slot]->Handle();
        if (icon != Icon::Tray) trayRequests.Cancel();
        collectionPopup.Hide();
        launchpad.Hide();
        const auto settings=[&](const wchar_t* uri) {
            controlCenter.Close();
            if (!options.verification && reinterpret_cast<INT_PTR>(
                ShellExecuteW(owner,L"open",uri,nullptr,nullptr,SW_SHOWNORMAL))<=32)
                ShellExecuteW(owner,L"open",L"ms-settings:",nullptr,nullptr,SW_SHOWNORMAL);
        };
        Page page=Page::Home;
        switch (icon) {
        case Icon::Center: break;
        case Icon::Focus: page=Page::Focus; break;
        case Icon::Wifi:
            if (right) return settings(L"ms-settings:network-status");
            page=Page::Wifi; break;
        case Icon::Bluetooth:
            if (right) return settings(L"ms-settings:bluetooth");
            page=Page::Bluetooth; break;
        case Icon::Sound: page=Page::Sound; break;
        case Icon::Battery:
            if (right) return settings(L"ms-settings:powersleep");
            page=Page::Battery; break;
        case Icon::Tray:
            controlCenter.Close();
            return OpenTrayAt(owner, true, anchor,
                {(anchor.left+anchor.right)/2,anchor.bottom+MulDiv(6,GetDpiForWindow(owner),96)},
                control_center::TrayPlacement::Below);
        case Icon::Input:
            controlCenter.Close();
            return Strip::InputMenu(owner,anchor);
        case Icon::Search: case Icon::Clock:
            controlCenter.Close();
            if (icon==Icon::Clock && right) return Strip::ClockMenu(owner,anchor);
            if (!options.verification || options.sendStartInput) OpenWindowsShortcut(icon==Icon::Search?'S':'N');
            return;
        }
        controlCenter.Toggle(instance,owner,anchor,ControlCenterLook(),dock::Edge::Top,page);
    }
    void OpenNotificationArea(std::size_t index) {
        launchpad.Hide();
        controlCenter.Close();
        const auto icon = ActiveDock().IconBounds(index);
        if (IsRectEmpty(&icon)) return;
        const auto bounds = ActiveDock().ScreenBounds();
        const int gap = MulDiv(6, GetDpiForWindow(ActiveDock().Handle()), 96);
        POINT anchor{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
        using Placement = control_center::TrayPlacement;
        auto placement = Placement::Above;
        switch (prefs.edge) {
        case dock::Edge::Bottom: anchor.y = bounds.top - gap; break;
        case dock::Edge::Top: anchor.y = bounds.bottom + gap; placement = Placement::Below; break;
        case dock::Edge::Left: anchor.x = bounds.right + gap; placement = Placement::Right; break;
        case dock::Edge::Right: anchor.x = bounds.left - gap; placement = Placement::Left; break;
        }
        OpenTrayAt(ActiveDock().Handle(), false, icon, anchor, placement);
    }
    void OpenTrayAt(HWND owner, bool strip, RECT icon, POINT anchor, control_center::TrayPlacement placement) {
        if (options.verification) {
            if (options.openNotificationAreaForTest) options.openNotificationAreaForTest(anchor);
            return;
        }
        trayRequests.Toggle(owner, strip, icon, anchor, placement, options.beforeNotificationArea);
    }
    void Activate(std::size_t index, dock_sources::Activation click) {
        if (index >= items.size()) return;
        const auto item = items[index];
        if (item.kind != dock::Kind::NotificationArea) trayRequests.Cancel();
        if (item.kind != dock::Kind::Collection) collectionPopup.Hide();
        switch (item.kind) {
        case dock::Kind::Collection: ShowCollection(item.path.substr(11)); return;
        case dock::Kind::NotificationArea: OpenNotificationArea(index); return;
        case dock::Kind::SystemTray: {
            launchpad.Hide();
            auto anchor = ActiveDock().IconBounds(index);
            const auto bounds = ActiveDock().ScreenBounds();
            if (dock::Vertical(prefs.edge)) { anchor.left = bounds.left; anchor.right = bounds.right; }
            else { anchor.top = bounds.top; anchor.bottom = bounds.bottom; }
            controlCenter.Toggle(instance, ActiveDock().Handle(), anchor, ControlCenterLook(), prefs.edge);
            return;
        }
        case dock::Kind::Launchpad: ToggleLaunchpad(); return;
        case dock::Kind::StartMenu: OpenWindowsStart(false); return;
        case dock::Kind::Lume:
            launchpad.Hide();
            ActiveDock().RecordAppClick(index, lumePath);
            if (openManager) openManager();
            return;
        case dock::Kind::Pinned: {
            launchpad.Hide();
            const auto resolved = item.orderIndex < targets.size() ? targets[item.orderIndex] : item.path;
            const auto launch = dock_sources::RepairDockTarget(item.path);
            const auto target = !item.runningProgram.empty() ? item.runningProgram :
                launch != item.path ? launch : resolved;
            ActiveDock().RecordAppClick(index, target);
            if (dock_sources::ActivateProgram(target, prefs.animation, click, item.appId)) {
                // Only persist a repaired executable after seeing its actual window.
                if (launch != item.path && pathKey(launch) == pathKey(target)) RemapItemPaths(item.path, launch);
            } else if (dock_sources::IsWindowsSettings(target)) {
                OpenOrganizerTarget(L"ms-settings:");
            } else {
                const auto dispatch = shortcutCache.LaunchPath(launch);
                if (!dispatch.empty()) OpenDesktopApplication(OrganizerWide(dispatch));
            }
            SetTimer(helper, SettleTimer, 600, nullptr);
            return;
        }
        case dock::Kind::Running:
            launchpad.Hide();
            ActiveDock().RecordAppClick(index, item.path);
            // A running entry only switches windows. A stale entry or a focus
            // refusal must never start another instance.
            if (IsLumePath(item.path)) { if (openManager) openManager(); }
            else dock_sources::ActivateProgram(item.path, prefs.animation, click, item.appId, dock_sources::MatchScope::Running);
            SetTimer(helper, SettleTimer, 600, nullptr);
            return;
        case dock::Kind::Window:
            launchpad.Hide();
            ActiveDock().RecordAppClick(index, item.path);
            dock_sources::ActivateWindow(item.window, prefs.animation, click);
            SetTimer(helper, SettleTimer, 40, nullptr);
            return;
        case dock::Kind::Separator: return;
        }
    }
    // A Dock icon dropped on the Recycle Bin leaves the Dock, like Unpin.
    void Discard(const dock::Item& item) {
        if (stopped || !ready) return;
        auto next = prefs;
        if (item.kind == dock::Kind::StartMenu) { next.showStartMenu = false; Update(next); }
        else if (item.kind == dock::Kind::Lume) { next.lumeVisible = false; Update(next); }
        else if (item.kind == dock::Kind::Pinned && !item.path.empty() &&
                 dock::Unpin(next, item.path, pathKey) == dock::Change::Changed) Update(next);
        else if (item.kind == dock::Kind::Running && !item.path.empty() && !IsLumePath(item.path))
            dock_sources::CloseProgram(item.path, item.appId);
    }
    // Answered on every drag movement, so the shortcut lookup is cached per path.
    bool RecycleBinItem(const std::string& path) {
        const auto found = recycleBins.find(path);
        if (found != recycleBins.end()) return found->second;
        if (recycleBins.size() > 64) recycleBins.clear();
        return recycleBins[path] = dock_sources::IsRecycleBin(path);
    }
    std::map<std::string, bool> recycleBins;
    bool IsLumePath(std::string_view path) const {
        return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
    }
    struct PendingRecycle {
        HWND owner;
        std::string bin;
        std::vector<std::string> paths;
    };
    std::optional<PendingRecycle> pendingRecycle;
    bool recycling = false;
    bool QueueRecycle(std::size_t slot, const std::vector<std::string>& paths, const std::string& bin) {
        if (stopped || !ready || !helper || recycling || pendingRecycle || slot >= projected.size()) return false;
        const auto owner = docks[slot]->Handle();
        if (!owner) return false;
        std::vector<std::string> candidates;
        std::set<std::string> seen;
        for (const auto& path : paths) {
            if (!IsLumePath(path) && dock_sources::CanRecycle(path) && seen.insert(pathKey(path)).second)
                candidates.push_back(path);
        }
        if (candidates.empty()) return false;
        // Finish Explorer's OLE drag loop before showing any shell UI.
        pendingRecycle = PendingRecycle{owner, bin, std::move(candidates)};
        if (PostMessageW(helper, RecycleDropped, 0, 0)) return true;
        pendingRecycle.reset();
        return false;
    }
    void CompleteRecycleRequest() {
        if (!pendingRecycle || stopped || !ready) return;
        const auto request = std::move(*pendingRecycle);
        pendingRecycle.reset();
        recycling = true;
        const auto recycled = dock_sources::Recycle(request.owner, request.paths);
        recycling = false;
        if (stopped || !ready) return;
        const auto owner = std::find_if(docks.begin(), docks.end(), [&](const auto& dock) { return dock->Handle() == request.owner; });
        if (owner != docks.end()) (*owner)->CompleteRecycle(request.bin, !recycled.empty());
        if (recycled.empty()) return;
        auto next = prefs;
        const auto desktop = dock_sources::DesktopPaths();
        bool changed = false;
        for (const auto& path : recycled) {
            changed |= dock::Unpin(next, path, pathKey) == dock::Change::Changed;
            for (auto& collection : next.collections)
                changed |= dock::RemoveFromCollection(next, collection.id, path, pathKey) == dock::Change::Changed;
            changed |= dock::RemoveFromLaunchpad(next, path, desktop, pathKey) == dock::Change::Changed;
        }
        if (changed) Update(std::move(next));
        else Refresh(true);
    }
    // Running Explorer locations do not have a filesystem path of their own.
    // Store the same shortcut type used for direct drops.
    std::optional<std::string> PinPath(const std::string& path) {
        const auto* location = DockShellLocation(OrganizerWide(path));
        if (!location) return path;
        const auto key = pathKey(path);
        for (std::size_t slot = 0; slot < targets.size(); ++slot)
            if (pathKey(targets[slot]) == key) return prefs.pinned[slot];
        return ShellLocationShortcut(location);
    }
    bool RequestMenuMaterial(UINT command) {
        const auto request = materialSelection;
        if (!request || (command != Liquid && command != Frosted && command != NoMaterial && command != LumeWidgetMenu::AcrylicCommand)) return false;
        request(command == Liquid ? ui::PageCommand::DockLiquidGlass : command == Frosted ?
            ui::PageCommand::DockFrostedGlass : command == LumeWidgetMenu::AcrylicCommand ? ui::PageCommand::DockAcrylic : ui::PageCommand::DockNoMaterial, ActiveDock().Handle());
        return true;
    }
    using MenuAction = DockShellMenuAction;
    std::wstring ContextPath(const dock::Item& item) const {
        using K = dock::Kind;
        if (item.kind != K::Pinned && item.kind != K::Running && item.kind != K::Window) return {};
        const auto original = OrganizerWide(item.path);
        if (const auto* location = DockShellLocation(original)) return location;
        // System locations have no file. Send the namespace item itself,
        // not the private shortcut Lume stores to keep it on the Dock.
        if (item.kind == K::Pinned && IsManagedShellLocationShortcut(item.path)) {
            const auto target = OrganizerWide(item.target.empty() ? dock_sources::ShortcutTarget(item.path) : item.target);
            if (const auto* location = DockShellLocation(target)) return location;
            PIDLIST_ABSOLUTE pidl = nullptr;
            Microsoft::WRL::ComPtr<IShellLinkW> link;
            Microsoft::WRL::ComPtr<IPersistFile> file;
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
                SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Load(original.c_str(), STGM_READ)) &&
                SUCCEEDED(link->GetIDList(&pidl)) && pidl) {
                PWSTR raw = nullptr;
                if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &raw)) && raw) {
                    std::wstring parsing(raw);
                    CoTaskMemFree(raw);
                    CoTaskMemFree(pidl);
                    return parsing;
                }
                CoTaskMemFree(raw);
            }
            CoTaskMemFree(pidl);
            return {};
        }
        // A real shortcut's Explorer verbs belong to the shortcut itself.
        return organizer::NormalizeLocalPath(item.path) ? original : std::wstring{};
    }
    DockShellMenuOptions IconMenuOptions(const dock::Item& item, bool shellItem) const {
        using K = dock::Kind;
        using A = MenuAction;
        DockShellMenuOptions menu;
        menu.english = dock_ui::English();
        menu.traditional = dock_ui::Language() == "zh-TW";
        const auto add = [&](A action) { menu.actions |= DockShellMenuBit(action); };
        if (item.kind == K::Collection) {
            add(A::Open); add(A::RenameCollection); add(A::DeleteCollection);
            return menu;
        }
        menu.actions = DockShellMenuMaterialBits;
        menu.material = prefs.transparent ? A::NoneMaterial : prefs.acrylic ? A::Acrylic :
                        prefs.frosted ? A::Frosted : A::Liquid;
        add(A::Settings); add(A::NewCollection); add(A::CloseDock);
        if (!prefs.showStartMenu) add(A::AddStartMenu);
        if (!shellItem) add(A::Open);
        const auto renamePath = ContextPath(item);
        if (!renamePath.empty() && organizer::NormalizeLocalPath(OrganizerUtf8(renamePath)) &&
            GetFileAttributesW(renamePath.c_str()) != INVALID_FILE_ATTRIBUTES)
            add(A::RenameItem);
        const bool pinned = item.kind == K::Pinned || item.kind == K::Lume;
        if (pinned) add(A::Unpin);
        else if (item.kind == K::Running && !item.path.empty()) {
            add(A::Pin);
            if (!IsLumePath(item.path)) add(A::CloseWindow);
        }
        return menu;
    }
    bool UseMenuOwner(HWND owner) {
        if (owner && owner == launchpad.Handle()) return launchpad.Visible();
        const auto found = std::find_if(docks.begin(), docks.begin() + projected.size(), [&](const auto& dock) {
            return dock->Handle() == owner && dock->Visible();
        });
        if (found == docks.begin() + projected.size()) return false;
        activeSlot = static_cast<std::size_t>(found - docks.begin());
        return true;
    }
    void ExecuteIconMenu(const PendingMenu& menu, MenuAction action) {
        using A = MenuAction;
        if (stopped || !ready || !(menu.options.actions & DockShellMenuBit(action)) || !UseMenuOwner(menu.owner)) return;
        const auto& item = menu.item;
        if (menu.FromLaunchpad() && action != A::RenameItem) {
            if (action == A::Open) {
                launchpad.Hide();
                OpenOrganizerTarget(OrganizerWide(item.path));
                return;
            }
            const UINT command = action == A::Pin ? Pin : action == A::Unpin ? Unpin :
                action == A::RemoveFromLaunchpad ? RemoveAdded :
                action == A::RemoveFromCollection ? RemoveFromCollectionCommand : Reveal;
            ApplyEntryMenu(command, item.path, menu.collection);
            return;
        }
        if (action == A::Open) {
            const auto key = dock::MotionKey(item);
            const auto found = std::find_if(items.begin(), items.end(), [&](const auto& entry) { return dock::MotionKey(entry) == key; });
            if (found != items.end())
                Activate(static_cast<std::size_t>(found - items.begin()), {nullptr, GetForegroundWindow()});
            return;
        }
        if (action == A::RenameItem) {
            const auto source = ContextPath(item);
            if (source.empty() || !organizer::NormalizeLocalPath(OrganizerUtf8(source))) return;
            ItemRenameDialog::Show(menu.owner, source, dock_ui::English(), [this, source](const std::wstring& edited) {
                if (stopped || !ready) return false;
                const auto attributes = GetFileAttributesW(source.c_str());
                const bool shortcut = attributes != INVALID_FILE_ATTRIBUTES &&
                    !(attributes & FILE_ATTRIBUTE_DIRECTORY) && LnkPath(std::filesystem::path(source));
                const auto target = ItemRenameTarget(source, edited, shortcut);
                if (!target) { error = "invalid"; return false; }
                return *target == source || RemapItemPaths(OrganizerUtf8(source), OrganizerUtf8(*target), true);
            }, dock_ui::Language() == "zh-TW");
            if (menu.FromLaunchpad()) launchpad.Refresh();
            return;
        }
        if (item.kind == dock::Kind::Collection && dock::IsCollectionKey(item.path)) {
            const auto id = item.path.substr(11);
            if (const auto* group = dock::FindCollection(prefs, id)) {
                if (action == A::RenameCollection) {
                    const auto title = group->title;
                    if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
                    collectionPopup.BeginRename(id, title);
                } else if (action == A::DeleteCollection) DeleteCollection(id);
            }
            return;
        }
        UINT command = 0;
        switch (action) {
        case A::Pin: command = Pin; break;
        case A::Unpin: command = Unpin; break;
        case A::CloseWindow: command = CloseWindow; break;
        case A::Settings: command = Settings; break;
        case A::NewCollection: command = NewCollectionCommand; break;
        case A::CloseDock: command = Close; break;
        case A::NoneMaterial: command = NoMaterial; break;
        case A::Liquid: command = Liquid; break;
        case A::Frosted: command = Frosted; break;
        case A::Acrylic: command = LumeWidgetMenu::AcrylicCommand; break;
        case A::AddStartMenu: command = LumeWidgetMenu::AddStartMenu; break;
        case A::Reveal: RevealPath(item.path); return;
        default: return;
        }
        ApplyDockMenuCommand(command, item, menu.point);
    }
    void LocalIconMenu(PendingMenu menu) {
        if (stopped || !ready || !UseMenuOwner(menu.owner)) return;
        const auto root = CreatePopupMenu();
        if (!root) return;
        constexpr UINT base = 0x8100;
        UINT command = 0;
        const bool rename = (menu.options.actions & DockShellMenuBit(MenuAction::RenameItem)) != 0;
        if (rename) AppendMenuW(root, MF_STRING, base + static_cast<UINT>(MenuAction::RenameItem),
                              dock_ui::Text(L"重命名\tF2", L"重新命名\tF2", L"Rename\tF2"));
        if (AppendDockShellMenu(root, menu.options, base)) {
            SetForegroundWindow(menu.owner);
            renameMenuKey = false;
            const auto filter = rename ? SetWindowsHookExW(WH_MSGFILTER, RenameMenuFilter, nullptr, GetCurrentThreadId()) : nullptr;
            command = TrackPopupMenuEx(root, TPM_RETURNCMD | TPM_RIGHTBUTTON, menu.point.x, menu.point.y, menu.owner, nullptr);
            if (filter) UnhookWindowsHookEx(filter);
            if (renameMenuKey && rename) command = base + static_cast<UINT>(MenuAction::RenameItem);
            if (IsWindow(menu.owner)) PostMessageW(menu.owner, WM_NULL, 0, 0);
        }
        DestroyMenu(root);
        if (command >= base && command <= base + static_cast<UINT>(MenuAction::Last))
            ExecuteIconMenu(menu, static_cast<MenuAction>(command - base));
    }
    void FinishDockShellMenu(UINT_PTR token, MenuAction action) {
        if (!pendingMenu || pendingMenu->token != token) return;
        auto menu = std::move(*pendingMenu);
        pendingMenu.reset();
        if (action == MenuAction::Unavailable) {
            menu.options.actions |= DockShellMenuBit(MenuAction::Open);
            LocalIconMenu(std::move(menu));
        } else {
            ExecuteIconMenu(menu, action);
        }
    }
    void SubmitIconMenu(HWND owner, POINT point, const std::wstring& path, const dock::Item& item,
                        DockShellMenuOptions commands, const std::string& collection = {}) {
        if (++nextMenuToken == 0) ++nextMenuToken;
        PendingMenu menu{nextMenuToken, owner, point, item, commands, collection};
        if (!path.empty() && helper) {
            pendingMenu = menu;
            const auto submit = options.shellContextMenu ? options.shellContextMenu : ShowDockShellContextMenu;
            if (submit(owner, point, path, menu.options, helper, menu.token)) return;
            FinishDockShellMenu(menu.token, MenuAction::Unavailable);
        } else {
            LocalIconMenu(std::move(menu));
        }
    }
    void DockMenu(std::size_t index, POINT point) {
        trayRequests.Cancel();
        if (stopped || !ready) return;
        const DockMenuAnchorScope anchor(ActiveDock().Handle(), ActiveDock().ScreenBounds(), prefs.edge);
        // The modal menu pumps timers/settings updates, which may replace items.
        // Keep the clicked item's value alive until its command is handled.
        const auto item = index < items.size() ? std::optional<dock::Item>{items[index]} : std::nullopt;
        pendingMenu.reset();
        if (item && item->kind == dock::Kind::SystemTray) controlCenter.Close();
        if (item && item->kind == dock::Kind::StartMenu) {
            collectionPopup.Hide();
            OpenWindowsStart(true);
            return;
        }
        if (!item || item->kind == dock::Kind::Separator || item->kind == dock::Kind::Launchpad ||
            item->kind == dock::Kind::SystemTray || item->kind == dock::Kind::NotificationArea) {
            const UINT command = Menu([&] {
                return LumeWidgetMenu::ShowDock(ActiveDock().Handle(), point, prefs.frosted, prefs.transparent,
                                                prefs.showStartMenu, true, prefs.acrylic);
            });
            ApplyDockMenuCommand(command, std::nullopt, point);
            return;
        }
        if (!options.verification || options.shellContextMenu) {
            const auto owner = ActiveDock().Handle();
            const auto path = ContextPath(*item);
            SubmitIconMenu(owner, point, path, *item, IconMenuOptions(*item, !path.empty()));
            return;
        }
        if (item->kind == dock::Kind::Collection) { CollectionMenu(item->path.substr(11), ActiveDock().Handle(), point); return; }
        const bool onDock = item->kind == dock::Kind::Pinned || item->kind == dock::Kind::Lume;
        const UINT command = Menu([&] {
            return LumeWidgetMenu::ShowDockItem(ActiveDock().Handle(), point, onDock, false, false,
                                                true, prefs.frosted, prefs.transparent,
                                                item->kind == dock::Kind::Running && !IsLumePath(item->path),
                                                prefs.showStartMenu, true, prefs.acrylic);
        });
        ApplyDockMenuCommand(command, item, point);
    }
    void ApplyDockMenuCommand(UINT command, const std::optional<dock::Item>& item, POINT point) {
        if (stopped || !ready) return;
        const DockMenuAnchorScope anchor(ActiveDock().Handle(), ActiveDock().ScreenBounds(), prefs.edge);
        if (command == LumeWidgetMenu::DockAppearanceCommand || command == LumeWidgetMenu::DockAnimationCommand) {
            const auto section = command == LumeWidgetMenu::DockAppearanceCommand ?
                DockSettingsSection::Appearance : DockSettingsSection::Animation;
            if (options.openSectionSettings) options.openSectionSettings(section, ActiveDock().Handle(), point);
            else if (openSettings) openSettings();
            return;
        }
        if (RequestMenuMaterial(command)) return;
        auto next = prefs;
        switch (command) {
        case NewCollectionCommand: CreateNewCollection(true); break;
        case LumeWidgetMenu::AddStartMenu:
            if (!next.showStartMenu) { next.showStartMenu = true; Update(next); }
            break;
        case Pin:
            if (item && IsLumePath(item->path)) { next.lumeVisible = true; Update(next); }
            else if (item && !item->path.empty()) {
                const auto path = PinPath(item->path);
                if (path && dock::Pin(next, *path, pathKey) == dock::Change::Changed) Update(next);
            }
            break;
        case Unpin:
            if (item && item->kind == dock::Kind::Lume) {
                next.lumeVisible = false;
                Update(next);
            } else if (item && !item->path.empty() &&
                       dock::Unpin(next, item->path, pathKey) == dock::Change::Changed) {
                Update(next);
            }
            break;
        case CloseWindow:
            if (item && item->kind == dock::Kind::Running && !IsLumePath(item->path))
                dock_sources::CloseProgram(item->path, item->appId);
            SetTimer(helper, SettleTimer, 600, nullptr);
            break;
        case Liquid: next.acrylic = false; next.frosted = false; next.transparent = false; Update(next); break;
        case Frosted: next.acrylic = false; next.frosted = true; next.transparent = false; Update(next); break;
        case LumeWidgetMenu::AcrylicCommand: next.acrylic = true; next.frosted = next.transparent = false; Update(next); break;
        case NoMaterial: next.acrylic = false; next.transparent = true; Update(next); break;
        case Settings: if (openSettings) openSettings(); break;
        case Close: next.enabled = false; Update(next); break;
        default: break;
        }
    }
    void EntryMenu(const dock::Entry& entry, POINT point) {
        if (stopped || !ready || !launchpad.Visible() || (pendingMenu && pendingMenu->FromLaunchpad())) return;
        if (entry.collection) {
            const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(launchpad.Handle(), point, true, OnDock(entry.collectionId)); });
            if (command == 44) { auto next = prefs; if (dock::PinCollection(next, entry.collectionId, pathKey) == dock::Change::Changed) Update(next); }
            else if (command == 45) {
                auto next = prefs;
                next.dockCollections.erase(std::remove(next.dockCollections.begin(), next.dockCollections.end(), entry.collectionId), next.dockCollections.end());
                Update(next);
            }
            if (command == RenameCollectionCommand) {
                launchpad.BeginRename(entry.collectionId, entry.name);
            } else if (command == DeleteCollectionCommand) {
                DeleteCollection(entry.collectionId);
            }
            return;
        }
        const bool pinned = dock::IsPinned(prefs, entry.path, pathKey);
        const auto group = collectionId;
        const bool inCollection = !group.empty();
        if (!options.verification || options.shellContextMenu) {
            // Resolve real shortcuts and managed namespace links exactly as
            // the Dock does, but offer only actions belonging to this grid.
            const dock::Item item{dock::Kind::Pinned, entry.path, entry.name};
            const auto path = ContextPath(item);
            if (!path.empty()) {
                using A = MenuAction;
                DockShellMenuOptions commands;
                commands.english = dock_ui::English();
                commands.traditional = dock_ui::Language() == "zh-TW";
                commands.actions = DockShellMenuBit(pinned ? A::Unpin : A::Pin) | DockShellMenuBit(A::RemoveFromLaunchpad);
                if (inCollection) commands.actions |= DockShellMenuBit(A::RemoveFromCollection);
                if (!IsManagedShellLocationShortcut(entry.path)) {
                    commands.actions |= DockShellMenuBit(A::Reveal);
                    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
                        commands.actions |= DockShellMenuBit(A::RenameItem);
                }
                SubmitIconMenu(launchpad.Handle(), point, path, item, commands, group);
                return;
            }
        }
        const UINT command = Menu([&] {
            // Every launchpad item can be removed: added items leave the list,
            // desktop items are hidden from the launchpad (the file stays).
            return LumeWidgetMenu::ShowDockItem(launchpad.Handle(), point, pinned, true, inCollection,
                false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(entry.path));
        });
        ApplyEntryMenu(command, entry.path, group);
    }
    void ApplyEntryMenu(UINT command, const std::string& path, const std::string& group) {
        if (stopped || !ready || !launchpad.Visible()) return;
        auto next = prefs;
        const auto change = command == Pin ? dock::Pin(next, path, pathKey)
                          : command == Unpin ? dock::Unpin(next, path, pathKey)
                          : command == RemoveAdded ? dock::RemoveFromLaunchpad(next, path, dock_sources::DesktopPaths(), pathKey)
                          : command == RemoveFromCollectionCommand
                              ? dock::RemoveFromCollection(next, group, path, pathKey)
                          : dock::Change::Unchanged;
        if (command == Reveal) { launchpad.Hide(); RevealPath(path); return; }
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        Update(next);
        launchpad.Refresh();
    }
    void OpenEntry(const dock::Entry& entry) {
        if (!entry.collection) {
            OpenOrganizerTarget(OrganizerWide(entry.path));
            return;
        }
        if (const auto* collection = dock::FindCollection(prefs, entry.collectionId)) {
            collectionId = entry.collectionId;
            launchpad.SetCollection(collectionId, collection->title);
        }
    }
    void BackCollection() {
        if (collectionId.empty()) return;
        collectionId.clear();
        launchpad.SetCollection("", "");
    }
    void CreateNewCollection(bool onDock = false) {
        static unsigned sequence = 0;
        const std::string id = "c" + std::to_string(GetTickCount64()) + "_" + std::to_string(++sequence);
        auto next = prefs;
        const auto change = dock::CreateCollection(next, id,
            OrganizerUtf8(dock_ui::Text(L"新建收纳", L"新增收納", L"New collection")));
        if (change != dock::Change::Changed) { error = "limit"; Changed(false); return; }
        // A new collection is the user's current organizing target; put it at
        // the front instead of sorting its title after every existing item.
        next.order.insert(next.order.begin(), dock::CollectionKey(id));
        if (onDock && dock::PinCollection(next, id, pathKey) != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        launchpad.Refresh();
    }
    void DeleteCollection(const std::string& id) {
        auto next = prefs;
        const auto* existing = dock::FindCollection(prefs, id);
        const auto members = existing ? existing->paths : std::vector<std::string>{};
        const bool wasDock = OnDock(id);
        const auto change = dock::DeleteCollection(next, id);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        if (wasDock) {
            std::size_t slot = 0;
            for (const auto& path : members) {
                if (dock::PinAt(next, path, slot, pathKey) == dock::Change::Limit) break;
                ++slot;
            }
        }
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        if (collectionId == id) {
            collectionId.clear();
            launchpad.SetCollection("", "");
        }
        launchpad.Refresh();
    }
    void RenameCollectionEntry(const std::string& id, const std::string& title) {
        if (id.empty() || title.empty()) return;
        auto next = prefs;
        if (dock::RenameCollection(next, id, title) != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        if (collectionId == id) {
            if (const auto* collection = dock::FindCollection(prefs, id))
                launchpad.SetCollection(id, collection->title);
        }
        launchpad.Refresh();
    }
    void ArrangeLaunchpad(std::vector<std::string> order) {
        auto next = prefs;
        const auto change = collectionId.empty()
            ? dock::Arrange(next, std::move(order), pathKey)
            : dock::ArrangeCollection(next, collectionId, std::move(order), pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        if (!Apply(std::move(next))) { Changed(false); return; }
        Changed(true);
        launchpad.Refresh();
    }
    bool MoveIntoCollection(const dock::Entry& entry, const std::string& id) {
        if (entry.collection || id.empty()) return false;
        return DropIntoCollection({entry.path}, id);
    }
    bool RemoveCollectionMember(const dock::Entry& entry) {
        if (collectionId.empty()) return false;
        auto next = prefs;
        if (dock::RemoveFromCollection(next, collectionId, entry.path, pathKey) != dock::Change::Changed) return false;
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        BackCollection();
        launchpad.Refresh();
        return true;
    }
    bool DropIntoCollection(const std::vector<std::string>& paths, const std::string& id) {
        auto next = prefs;
        const auto isLumePath = [this](const std::string& path) {
            return !lumePath.empty() && pathKey(path) == pathKey(lumePath);
        };
        const bool containsLume = std::any_of(paths.begin(), paths.end(), isLumePath);
        const auto change = OnDock(id) ? dock::MoveToDockCollection(next, id, paths, pathKey)
                                      : dock::AddToCollection(next, id, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        if (containsLume) {
            next.lumeVisible = false;
            next.added.erase(std::remove_if(next.added.begin(), next.added.end(), isLumePath), next.added.end());
        }
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        launchpad.Refresh();
        UpdateIcons();
        return true;
    }
    bool DropPathsToLaunchpad(const std::vector<std::string>& paths) {
        auto next = prefs;
        const auto change = dock::Add(next, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
        if (change != dock::Change::Changed) return false;
        if (!Apply(std::move(next))) { Changed(false); return false; }
        Changed(true);
        launchpad.Refresh();
        UpdateIcons();
        return true;
    }
    // A Lume, pinned, or running Dock icon dropped into the primary sequence.
    // DockWindow has already resolved both persisted slots from that preview.
    void Place(std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
        if (index >= items.size()) return;
        auto next = prefs;
        if (items[index].kind == dock::Kind::Lume) {
            if (lumePosition == DockWindow::None) { Refresh(true); return; }
            next.lumePosition = static_cast<int>(std::min(lumePosition, next.pinned.size()));
            if (next.lumePosition != prefs.lumePosition) Update(next);
            else Refresh(true);
            return;
        }
        if (items[index].kind != dock::Kind::Pinned && items[index].kind != dock::Kind::Running) {
            Refresh(true);
            return;
        }
        if (IsLumePath(items[index].path)) {
            next.lumeVisible = true;
            next.lumePosition = static_cast<int>(std::min(pinnedSlot, next.pinned.size()));
            if (!prefs.lumeVisible || next.lumePosition != prefs.lumePosition) Update(next);
            else Refresh(true);
            return;
        }
        auto path = items[index].path;
        if (items[index].kind == dock::Kind::Running) {
            const auto program = pathKey(path);
            const auto existing = std::find_if(items.begin(), items.end(), [&](const auto& item) {
                if (item.kind != dock::Kind::Pinned) return false;
                if (!item.appId.empty()) return item.appId == items[index].appId;
                return (pathKey(item.path) == program ||
                    (!item.target.empty() && pathKey(item.target) == program) ||
                    (!item.runningProgram.empty() && pathKey(item.runningProgram) == program));
            });
            if (existing != items.end()) {
                path = existing->path;
                if (existing->orderIndex < pinnedSlot) --pinnedSlot;
                if (lumePosition != DockWindow::None && existing->orderIndex < static_cast<std::size_t>(prefs.lumePosition)) --lumePosition;
            }
        }
        const auto pinnedPath = PinPath(path);
        if (!pinnedPath) { Refresh(true); return; }
        const auto change = dock::PinAt(next, *pinnedPath, pinnedSlot, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); Refresh(true); return; }
        if (change == dock::Change::Invalid) { Refresh(true); return; }
        if (prefs.lumeVisible && lumePosition != DockWindow::None)
            next.lumePosition = static_cast<int>(std::min(lumePosition, next.pinned.size()));
        if (change == dock::Change::Changed || next.lumePosition != prefs.lumePosition)
            Update(next);
        else
            Refresh(true);
    }
    // Files or folders dragged in from outside.
    bool DropPaths(const std::vector<std::string>& paths, std::size_t slot) {
        auto next = prefs;
        bool changed = false;
        for (std::size_t i = 0; i < paths.size(); ++i) {
            const auto change = dock::PinAt(next, paths[i], slot + i, pathKey);
            if (change == dock::Change::Limit) { error = "limit"; Changed(false); break; }
            changed |= change == dock::Change::Changed;
        }
        if (!changed) { Refresh(true); return false; }
        const bool saved = Apply(std::move(next));
        Changed(saved);
        return saved;
    }
    void Arrange(std::vector<std::string> order) {
        auto next = prefs;
        // An over-long arrangement keeps its first MaxOrder entries.
        if (dock::Arrange(next, std::move(order), pathKey) == dock::Change::Changed) Update(next);
    }
    void AddMenu(POINT point) {
        UINT command = LumeWidgetMenu::ShowLaunchpadAdd(launchpad.Handle(), point);
        if (command == NewCollectionCommand) { CreateNewCollection(); return; }
        if (command != AddFiles) return;
        command = LumeWidgetMenu::ShowLaunchpadAddKind(launchpad.Handle(), point);
        if (command != AddFiles && command != AddFolders) return;
        const auto paths = Choose(launchpad.Handle(), command == AddFolders);
        if (paths.empty()) return;
        auto next = prefs;
        const auto change = dock::Add(next, paths, pathKey);
        if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
        if (change != dock::Change::Changed) return;
        Update(next);
        launchpad.Refresh();
        UpdateIcons();
    }
    std::optional<std::wstring> HandlePage(ui::PageCommand command) {
        if (stopped || applying) return {};
        using ui::PageCommand;
        if (command == PageCommand::Ready) {
            if (!ready) {
                screens = ReadScreens();
                BindLegacyScreen();
            }
            return State();
        }
        if (command == PageCommand::DockSummonCaptureBegin || command == PageCommand::DockSummonCaptureEnd) {
            summonCapturing = command == PageCommand::DockSummonCaptureBegin;
            if (summonCapturing && prefs.summonMode == dock::SummonMode::Edge) EndSummon();
            UpdateSummonTriggers(true);
            return State();
        }
        auto next = prefs;
        const int numeric = static_cast<int>(command);
        if (command >= PageCommand::DockAnimationDurationFirst && command <= PageCommand::DockAnimationDurationLast) {
            next.animationDuration = 50 + numeric - static_cast<int>(PageCommand::DockAnimationDurationFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockScreenFirst && command <= PageCommand::DockScreenLast) {
            next.screen = numeric - static_cast<int>(PageCommand::DockScreenFirst);
            auto inventory = ReadScreens();
            next.screenIdentity = ScreenIdentity(inventory, next.screen);
            if (next.screen > static_cast<int>(inventory.size()) || next.screen > static_cast<int>(screens.size()) ||
                next.screenIdentity != ScreenIdentity(screens, next.screen)) {
                if (ready) Refresh(true);
                else screens = std::move(inventory);
                error = "screen";
                return State(true, false);
            }
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockSummonShortcutFirst && command <= PageCommand::DockSummonShortcutLast) {
            next.summonShortcutCode = static_cast<unsigned>(numeric - static_cast<int>(PageCommand::DockSummonShortcutFirst));
            const bool saved = Apply(next); return State(saved, saved);
        }
        if(command>=PageCommand::DockLaunchpadScaleFirst&&command<=PageCommand::DockLaunchpadScaleLast){
            next.launchpadScale=60+numeric-static_cast<int>(PageCommand::DockLaunchpadScaleFirst);
            const bool saved=Apply(next);return State(saved,saved);
        }
        if(command>=PageCommand::DockLaunchpadIconScaleFirst&&command<=PageCommand::DockLaunchpadIconScaleLast){
            next.launchpadIconScale=50+numeric-static_cast<int>(PageCommand::DockLaunchpadIconScaleFirst);
            const bool saved=Apply(next);return State(saved,saved);
        }
        if (command >= PageCommand::DockPositionOffsetFirst && command <= PageCommand::DockPositionOffsetLast) {
            next.positionOffset = numeric - static_cast<int>(PageCommand::DockPositionOffsetFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockReflectionRatioFirst && command <= PageCommand::DockReflectionRatioLast) {
            next.reflectionRatio = numeric - static_cast<int>(PageCommand::DockReflectionRatioFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        if (command >= PageCommand::DockReflectionTransparencyFirst && command <= PageCommand::DockReflectionTransparencyLast) {
            next.reflectionTransparency = numeric - static_cast<int>(PageCommand::DockReflectionTransparencyFirst);
            const bool saved = Apply(next); return State(saved, saved);
        }
        const bool isNumeric = (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockIconScaleLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockPositionLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast)) ||
                               (numeric >= static_cast<int>(PageCommand::DockIconSpacingFirst) &&
                                numeric <= static_cast<int>(PageCommand::DockIconSpacingLast));
        if (isNumeric) {
            if (numeric >= static_cast<int>(PageCommand::DockIconScaleFirst) &&
                numeric <= static_cast<int>(PageCommand::DockIconScaleLast))
                next.iconScale = 50 + numeric - static_cast<int>(PageCommand::DockIconScaleFirst);
            else if (numeric >= static_cast<int>(PageCommand::DockPositionFirst) &&
                     numeric <= static_cast<int>(PageCommand::DockPositionLast))
                next.position = numeric - static_cast<int>(PageCommand::DockPositionFirst);
            else if (numeric >= static_cast<int>(PageCommand::DockBottomOffsetFirst) &&
                     numeric <= static_cast<int>(PageCommand::DockBottomOffsetLast))
                next.bottomOffset = numeric - static_cast<int>(PageCommand::DockBottomOffsetFirst);
            else
                next.iconSpacing = 4 + numeric - static_cast<int>(PageCommand::DockIconSpacingFirst);
        } else {
            switch (command) {
            case PageCommand::DockEnable: next.enabled = true; break;
            case PageCommand::DockDisable: next.enabled = false; break;
            case PageCommand::DockLiquidGlass: next.acrylic = false; next.frosted = false; next.transparent = false; break;
            case PageCommand::DockFrostedGlass: next.acrylic = false; next.frosted = true; next.transparent = false; break;
            case PageCommand::DockAcrylic: next.acrylic = true; next.frosted = next.transparent = false; break;
            case PageCommand::DockNoMaterial: next.acrylic = false; next.transparent = true; break;
            case PageCommand::DockReflectionOn: next.reflection = true; break;
            case PageCommand::DockReflectionOff: next.reflection = false; break;
            case PageCommand::DockAnimationOn: next.animation = true; break;
            case PageCommand::DockAnimationOff: next.animation = false; break;
            case PageCommand::DockAnimateRestoreOn: next.animateRestore = true; break;
            case PageCommand::DockAnimateRestoreOff: next.animateRestore = false; break;
            case PageCommand::DockAnimateLaunchOn: next.animateLaunch = true; break;
            case PageCommand::DockAnimateLaunchOff: next.animateLaunch = false; break;
            case PageCommand::DockAnimateCloseOn: next.animateClose = true; break;
            case PageCommand::DockAnimateCloseOff: next.animateClose = false; break;
            case PageCommand::DockRunningIcons: next.runningPreview = false; break;
            case PageCommand::DockRunningPreviews: next.runningPreview = true; break;
            case PageCommand::DockShowRunningOn: next.showRunning = true; break;
            case PageCommand::DockShowRunningOff: next.showRunning = false; break;
            case PageCommand::DockSystemTrayOn:
                if constexpr (dock::SystemTrayAvailable) next.controlCenter = true;
                else return State(false, false);
                break;
            case PageCommand::DockSystemTrayOff: next.controlCenter = false; break;
            case PageCommand::DockNotificationAreaOn: next.showNotificationArea = true; break;
            case PageCommand::DockNotificationAreaOff: next.showNotificationArea = false; break;
            case PageCommand::DockSummonEnable: next.summonEnabled = true; break;
            case PageCommand::DockSummonDisable: next.summonEnabled = false; break;
            case PageCommand::DockSummonShortcutMode: next.summonMode = dock::SummonMode::Shortcut; break;
            case PageCommand::DockSummonEdgeMode: next.summonMode = dock::SummonMode::Edge; break;
            case PageCommand::DockPositionModeCenter: next.positionMode = dock::PositionCenter; break;
            case PageCommand::DockPositionModeLeft: next.positionMode = dock::PositionLeft; break;
            case PageCommand::DockPositionModeRight: next.positionMode = dock::PositionRight; break;
            case PageCommand::DockEdgeBottom: next.edge = dock::Edge::Bottom; break;
            case PageCommand::DockEdgeTop: next.edge = dock::Edge::Top; break;
            case PageCommand::DockEdgeLeft: next.edge = dock::Edge::Left; break;
            case PageCommand::DockEdgeRight: next.edge = dock::Edge::Right; break;
            case PageCommand::DockLaunchpadEnable: next.launchpadEnabled = true; break;
            case PageCommand::DockLaunchpadDisable: next.launchpadEnabled = false; break;
            case PageCommand::DockStartMenuOn: next.showStartMenu = true; break;
            case PageCommand::DockStartMenuOff: next.showStartMenu = false; break;
            case PageCommand::DockReset: ResetLook(next); break;
            default: return {};
            }
        }
        const bool saved = Apply(next);
        return State(saved, saved);
    }
    void Shutdown() {
        if (stopped) return;
        stopped = true;
        trayRequests.Cancel();
        CancelRestore();
        FinishMotionStart();
        animation.Stop();
        ready = false;
        launchpad.Stop();
        collectionPopup.Stop();
        StopDocks();
        DestroyHelper();
    }
};

DockSession::DockSession(HINSTANCE instance, DockSessionOptions options, Notify notify, std::function<void()> openManager,
                         std::function<void()> openSettings, std::function<bool()> managerVisible, settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(options), std::move(notify), std::move(openManager),
                                   std::move(openSettings), std::move(managerVisible), files)) {}
DockSession::~DockSession() = default;
bool DockSession::Restore() { return impl_->Restore(); }
bool DockSession::Apply(const dock::Preferences& preferences) { return impl_->Apply(preferences); }
bool DockSession::ResetAppearance() {
    auto next = impl_->prefs;
    impl_->ResetLook(next);
    return impl_->Apply(std::move(next));
}
void DockSession::SetSummonCapturing(bool capturing) {
    impl_->summonCapturing = capturing;
    if (capturing && impl_->prefs.summonMode == dock::SummonMode::Edge) impl_->EndSummon();
    impl_->UpdateSummonTriggers(true);
}
bool DockSession::SummonHotkeyRegistered() const { return impl_->summonHotkeyRegistered; }
const std::string& DockSession::Error() const { return impl_->error; }
const std::vector<DisplayMonitor>& DockSession::Monitors() const { return impl_->screens; }
void DockSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler) { impl_->materialSelection=std::move(handler); }
bool DockSession::RemapItemPaths(const std::string& from, const std::string& to) { return impl_->RemapItemPaths(from, to); }
bool DockSession::AddPath(const std::string& path, bool launchpad) { return impl_->AddPath(path, launchpad); }
void DockSession::SetItemRenamedHandler(std::function<bool(const std::string&, const std::string&)> handler) {
    impl_->itemRenamed = std::move(handler);
}
std::optional<std::wstring> DockSession::HandlePage(ui::PageCommand command) { return impl_->HandlePage(command); }
std::wstring DockSession::State() const { return impl_->State(); }
bool DockSession::Running() const { return impl_->Running(); }
HWND DockSession::Handle() const { return impl_->ActiveDock().Handle(); }
void DockSession::SetGameIdle(bool idle) { impl_->SetGameIdle(idle); }
void DockSession::Refresh() { impl_->Refresh(); }
void DockSession::RefreshLanguage() {
    ItemRenameDialog::RefreshLanguage(dock_ui::English(), dock_ui::Language() == "zh-TW");
    for (std::size_t slot = 0; slot < impl_->projected.size(); ++slot) impl_->docks[slot]->RefreshLanguage();
    impl_->launchpad.RefreshLanguage();
    impl_->collectionPopup.RefreshLanguage();
    impl_->controlCenter.RefreshLanguage();
    for (const auto& strip : impl_->statusStrips) strip->Refresh();
}
bool DockSession::ToggleLaunchpad() { return impl_->ToggleLaunchpad(); }
bool DockSession::OpenLaunchpad(HMONITOR monitor) { return impl_->OpenLaunchpad(monitor); }
const dock::Preferences& DockSession::Snapshot() const { return impl_->prefs; }
void DockSession::Shutdown() { impl_->Shutdown(); }
}  // namespace lume::shell
