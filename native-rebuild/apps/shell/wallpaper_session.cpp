#include "apps/shell/wallpaper_session.h"
#include "apps/shell/wallpaper_resource_monitor.h"
#include "platform/windows/text_util.h"
#include "platform/windows/shell_surface.h"
#include "core/wallpaper/library.h"
#include "core/wallpaper/favorites.h"
#include "core/wallpaper/playback_preferences.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/mpv_process_controller.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/wallpaper/download.h"
#include "platform/windows/wallpaper/media_server.h"
#include "platform/windows/wallpaper/static_image.h"
#include "platform/windows/wallpaper/system_wallpaper.h"
#include "vendor/nlohmann/json.hpp"
#include <shobjidl.h>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <optional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
namespace lume::shell {
bool detail::WallpaperDisplayCovered(const RECT& display,const std::vector<WallpaperCoverageWindow>& windows,
                                     bool desktopForeground) {
    if(desktopForeground)return false;
    for(const auto& window:windows) {
        if(window.shellOverlay)continue;
        const auto& bounds=window.bounds;
        if(bounds.left>display.left+2||bounds.top>display.top+2||
            bounds.right<display.right-2||bounds.bottom<display.bottom-2)continue;
        // A game may remain visible and unminimized behind Show Desktop. Once
        // the desktop above it is reached in Z order it cannot cover this screen.
        return !window.desktop;
    }
    return false;
}
bool detail::WallpaperDisplayGridCovered(const RECT& display,
    const std::vector<WallpaperCoverageWindow>& windows,bool desktopForeground) {
    if(desktopForeground)return false;
    const auto width=static_cast<std::int64_t>(display.right)-display.left;
    const auto height=static_cast<std::int64_t>(display.bottom)-display.top;
    if(width<=0||height<=0)return false;
    constexpr std::int64_t tileSize=50;
    constexpr std::int64_t coveragePercent=95;
    const auto columns=(width+tileSize-1)/tileSize;
    const auto rows=(height+tileSize-1)/tileSize;
    const auto total=rows*columns;
    std::vector<std::uint8_t> occupied(static_cast<std::size_t>(total));
    std::int64_t covered=0;
    for(const auto& window:windows) {
        if(window.shellOverlay)continue;
        if(window.desktop)break;
        const auto left=std::max<std::int64_t>(display.left,window.bounds.left);
        const auto top=std::max<std::int64_t>(display.top,window.bounds.top);
        const auto right=std::min<std::int64_t>(display.right,window.bounds.right);
        const auto bottom=std::min<std::int64_t>(display.bottom,window.bounds.bottom);
        if(left>=right||top>=bottom)continue;
        if(window.maximized)return true;
        const auto intersectionWidth=right-left;
        const auto intersectionHeight=bottom-top;
        if(intersectionWidth*intersectionHeight*100>=width*height*coveragePercent)return true;
        const auto firstColumn=(left-display.left)/tileSize;
        const auto lastColumn=(right-1-display.left)/tileSize;
        const auto firstRow=(top-display.top)/tileSize;
        const auto lastRow=(bottom-1-display.top)/tileSize;
        for(auto row=firstRow;row<=lastRow;++row) {
            for(auto column=firstColumn;column<=lastColumn;++column) {
                auto& tile=occupied[static_cast<std::size_t>(row*columns+column)];
                if(!tile) {
                    tile=1;
                    ++covered;
                    if(covered*100>=total*coveragePercent)return true;
                }
            }
        }
    }
    return false;
}
bool detail::WallpaperForegroundWindowIntersectsDisplay(const RECT& window,const RECT& display) {
    RECT overlap{};
    return IntersectRect(&overlap,&window,&display)!=FALSE;
}
namespace {
using Json=nlohmann::json;
using namespace platform::windows;
namespace net=platform::windows::wallpaper;
namespace fs=std::filesystem;
using Action=ui::WallpaperAction;
using PerformanceSettings=application_settings::Preferences::PerformanceSettings;
constexpr UINT NotifyMessage=WM_APP+111;
constexpr std::size_t MaxImportFiles=32;
constexpr std::size_t MaxQueuedDownloads=32;
constexpr char LegacyStorageError[]="WALLPAPER_LEGACY_STORAGE_UNAVAILABLE";
struct ImportPathLess {
    bool operator()(const std::wstring& left,const std::wstring& right)const {
        return CompareStringOrdinal(left.data(),static_cast<int>(left.size()),
            right.data(),static_cast<int>(right.size()),TRUE)==CSTR_LESS_THAN;
    }
};
constexpr auto SignInFrameGrace=std::chrono::minutes(2);
constexpr DWORD SignInFrameGraceMs=static_cast<DWORD>(
    std::chrono::duration_cast<std::chrono::milliseconds>(SignInFrameGrace).count());
bool IsSignInFrameName(std::wstring_view name) {
    constexpr std::wstring_view prefix=L"display-",suffix=L".jpg";
    if(name.size()<=prefix.size()+suffix.size()||name.substr(0,prefix.size())!=prefix||
        name.substr(name.size()-suffix.size())!=suffix)return false;
    name.remove_prefix(prefix.size());
    name.remove_suffix(suffix.size());
    const auto hyphen=name.find(L'-');
    const auto digits=[](std::wstring_view part){
        return !part.empty()&&part.size()<=20&&std::all_of(part.begin(),part.end(),
            [](wchar_t ch){return ch>=L'0'&&ch<=L'9';});
    };
    return hyphen!=name.npos&&digits(name.substr(0,hyphen))&&digits(name.substr(hyphen+1));
}
std::wstring ReferencedFileName(const fs::path& path) {
    // Keep references through Windows short paths as well as ordinary paths.
    const auto name=path.filename().wstring();
    if(name.find(L'~')==name.npos)return name;
    wchar_t expanded[MAX_PATH]{};
    const auto length=GetLongPathNameW(path.c_str(),expanded,MAX_PATH);
    return length&&length<MAX_PATH?fs::path(expanded).filename().wstring():name;
}
bool SafeFrameDirectory(const fs::path& directory) {
    const auto attributes=GetFileAttributesW(directory.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY)&&
        !(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
}
using lume::text::Wide;
using lume::text::Utf8;
std::string Kind(lume::wallpaper::MediaKind value) {
    return value==lume::wallpaper::MediaKind::Video?"video":"image";
}
std::string ChooseMedia(HWND owner) {
    IFileOpenDialog* dialog=nullptr;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return {};
    const COMDLG_FILTERSPEC filters[]={
        {L"壁纸视频和图片",L"*.mp4;*.webm;*.mkv;*.mov;*.avi;*.jpg;*.jpeg;*.png;*.webp;*.bmp"}
    };
    dialog->SetOptions(FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_FORCEFILESYSTEM|FOS_DONTADDTORECENT);
    dialog->SetFileTypes(1,filters);dialog->SetTitle(L"导入本地壁纸");
    std::string result;
    if(SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item=nullptr;
        if(SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path=nullptr;
            if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))){result=Utf8(path);CoTaskMemFree(path);}
            item->Release();
        }
    }
    dialog->Release();return result;
}
}
namespace {
struct DisplayWindowSnapshot {
    DWORD shellPid=0;
    std::vector<detail::WallpaperCoverageWindow> windows;
    bool desktopForeground=false;
};
DisplayWindowSnapshot ReadDisplayWindowSnapshot(const RECT& display) {
    DisplayWindowSnapshot result;
    const auto shell=GetShellWindow();
    if(shell)GetWindowThreadProcessId(shell,&result.shellPid);
    struct Context {DWORD shellPid;RECT display;std::vector<detail::WallpaperCoverageWindow>* windows;};
    Context context{result.shellPid,display,&result.windows};
    EnumWindows([](HWND window,LPARAM data)->BOOL {
        auto& context=*reinterpret_cast<Context*>(data);
        if(!IsWindowVisible(window)||IsIconic(window))return TRUE;
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        if(pid==GetCurrentProcessId())return TRUE;
        wchar_t name[128]{};GetClassNameW(window,name,128);
        const bool desktop=pid==context.shellPid&&(wcscmp(name,L"Progman")==0||wcscmp(name,L"WorkerW")==0);
        if(wcscmp(name,L"Shell_TrayWnd")==0||wcscmp(name,L"Shell_SecondaryTrayWnd")==0)return TRUE;
        const auto style=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if(!desktop&&((style&(WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT))||
            (GetWindow(window,GW_OWNER)&&!(style&WS_EX_APPWINDOW))))return TRUE;
        DWORD cloaked=0;DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));if(cloaked)return TRUE;
        RECT bounds{};if(!GetWindowRect(window,&bounds))return TRUE;
        // Query process identity only for windows that can cover this display.
        // Taskbar thumbnails, Start and search are transparent shell surfaces,
        // so they must not pause/recreate a video playing behind them.
        const auto& screen=context.display;
        const bool covers=bounds.left<=screen.left+2&&bounds.top<=screen.top+2&&
            bounds.right>=screen.right-2&&bounds.bottom>=screen.bottom-2;
        const bool overlay=!desktop&&covers&&platform::windows::shell_surface::ShellSurface(window);
        context.windows->push_back({bounds,desktop,overlay,IsZoomed(window)!=FALSE});
        return TRUE;
    },reinterpret_cast<LPARAM>(&context));
    // The Explorer desktop in front means the user has explicitly returned to
    // it, even when a borderless game leaves its WS_VISIBLE flag set behind it.
    const auto foreground=GetAncestor(GetForegroundWindow(),GA_ROOT);
    if(foreground) {
        DWORD pid=0;GetWindowThreadProcessId(foreground,&pid);
        wchar_t name[128]{};GetClassNameW(foreground,name,128);
        RECT bounds{};
        result.desktopForeground=pid==result.shellPid&&(wcscmp(name,L"Progman")==0||wcscmp(name,L"WorkerW")==0)&&
            GetWindowRect(foreground,&bounds)&&bounds.left<=display.left+2&&bounds.top<=display.top+2&&
            bounds.right>=display.right-2&&bounds.bottom>=display.bottom-2;
    }
    return result;
}
bool FullscreenBounds(const RECT& window,const RECT& display) {
    return window.left<=display.left+2&&window.top<=display.top+2&&
        window.right>=display.right-2&&window.bottom>=display.bottom-2;
}
bool IntersectsDisplay(const RECT& window,const RECT& display) {
    RECT intersection{};
    return IntersectRect(&intersection,&window,&display)!=FALSE;
}
}
bool detail::WallpaperDisplayCoveredNative(const RECT& display) {
    const auto snapshot=ReadDisplayWindowSnapshot(display);
    return WallpaperDisplayCovered(display,snapshot.windows,snapshot.desktopForeground);
}
bool detail::WallpaperDisplayGridCoveredNative(const RECT& display) {
    const auto snapshot=ReadDisplayWindowSnapshot(display);
    return WallpaperDisplayGridCovered(display,snapshot.windows,snapshot.desktopForeground);
}
bool detail::WallpaperFullscreenWindowNative(const RECT& display,bool foregroundOnly) {
    const auto snapshot=ReadDisplayWindowSnapshot(display);
    if(snapshot.desktopForeground)return false;
    if(foregroundOnly) {
        const HWND active=GetForegroundWindow();
        HWND window=active?GetAncestor(active,GA_ROOTOWNER):nullptr;
        if(!window)window=active;
        if(!window||!WallpaperExternalApplicationForegroundNative(active))return false;
        RECT bounds{};
        return GetWindowRect(window,&bounds)&&IntersectsDisplay(bounds,display)&&
            (IsZoomed(window)||FullscreenBounds(bounds,display));
    }
    for(const auto& window:snapshot.windows) {
        if(window.desktop||window.shellOverlay||!IntersectsDisplay(window.bounds,display))continue;
        if(window.maximized||FullscreenBounds(window.bounds,display))return true;
    }
    return false;
}
bool detail::WallpaperExternalApplicationForegroundNative(HWND active) {
    HWND window=active?GetAncestor(active,GA_ROOTOWNER):nullptr;
    if(!window)window=active;
    if(!window||!IsWindowVisible(window)||IsIconic(window))return false;
    DWORD pid=0,shellPid=0;
    GetWindowThreadProcessId(window,&pid);
    GetWindowThreadProcessId(GetShellWindow(),&shellPid);
    if(!pid||pid==GetCurrentProcessId())return false;
    wchar_t name[128]{};GetClassNameW(window,name,128);
    const bool shellSurface=(shellPid==pid&&(!wcscmp(name,L"Progman")||!wcscmp(name,L"WorkerW")))||
        !wcscmp(name,L"Shell_TrayWnd")||!wcscmp(name,L"Shell_SecondaryTrayWnd")||
        platform::windows::shell_surface::ShellSurface(window);
    const auto exStyle=GetWindowLongPtrW(window,GWL_EXSTYLE);
    return detail::WallpaperForegroundApplicationEligible(IsWindowVisible(window)!=FALSE,IsIconic(window)!=FALSE,
        pid==GetCurrentProcessId(),shellSurface,static_cast<DWORD>(exStyle));
}
bool detail::WallpaperForegroundApplicationEligible(bool visible,bool iconic,bool sameProcess,bool shellSurface,DWORD exStyle) {
    return visible&&!iconic&&!sameProcess&&!shellSurface&&!(exStyle&(WS_EX_TOOLWINDOW|WS_EX_LAYERED|WS_EX_TRANSPARENT));
}
struct WallpaperSession::Impl {
    HINSTANCE instance;WallpaperSessionOptions options;Notify notify;
    HWND window=nullptr;HANDLE wake=nullptr,actorFinished=nullptr;
    HPOWERNOTIFY power=nullptr,energySaverPower=nullptr;
    std::thread actor,network,catalogWorker;
    std::atomic<bool> stopping{false},cancel{false},work{false},locked{false},suspended{false},displayOff{false},
        energySaver{false},unlockedPending{false},rejected{false};
    std::atomic<bool> cancelCatalog{false};
    std::atomic<bool> playlistApplying{false};
    std::atomic<std::uint64_t> resumeGeneration{0};
    std::atomic<std::uint64_t> gpuRefreshGeneration{0};
    std::atomic<bool> initializing{false};
    std::atomic<unsigned> pendingCommands{0};
    std::atomic<std::uint64_t> operationCancellation{0};
    mutable std::mutex queueMutex,snapshotMutex;
    struct Job {std::uint64_t sequence;std::function<void()> run;};
    std::deque<Job> jobs,completions;
    struct PerformanceRequest {
        std::mutex mutex;
        std::condition_variable ready;
        enum class Status {Queued,Running,Done};
        Status status=Status::Queued;
        bool result=false;
        const PerformanceSettings settings;
        const std::chrono::steady_clock::time_point deadline=
            std::chrono::steady_clock::now()+std::chrono::seconds(2);
        explicit PerformanceRequest(PerformanceSettings settings):settings(std::move(settings)){}
        void CancelPending() {
            std::lock_guard<std::mutex> lock(mutex);
            if(status==Status::Queued){status=Status::Done;ready.notify_all();}
        }
    };
    std::vector<std::shared_ptr<PerformanceRequest>> performanceRequests;
    PerformanceSettings performanceSettings;
    bool acceptingPerformance=false,performanceConfirmed=false;
    std::uint64_t nextJob=0;
    std::atomic<std::uint64_t> downloadGeneration{0};
    Json snapshot=Json::object(),pendingSnapshot=Json::object();
    std::optional<std::vector<NativeWallpaperItem>> pendingItems;
    Json latestProgress;
    bool notifyPending=false,fullNotification=false;
    std::unique_ptr<MpvProcessController> controller;
    // Announce the exported still on the desktop's first fade tick, after
    // synchronous exports and preparation of the other monitors have finished.
    struct PendingStill { RECT bounds; fs::path path; bool cover; };
    std::map<std::uint64_t, PendingStill> pendingStills;
    WallpaperMediaServer media;
    LocalSettingsFileStore files;
    lume::wallpaper::PlaybackPreferencesStore preferencesStore{files};
    lume::wallpaper::PlaybackPreferences preferences;
    lume::wallpaper::Library library;
    // The old manifest, protected media and imports stay together. The only
    // writable library is the new one, even after a successful upgrade.
    std::optional<lume::wallpaper::Library> legacyLibrary;
    std::set<std::string> hiddenLegacy;
    bool legacyUnavailable=false;
    bool nativePageVisible=false,fetchingImages=false;
    enum class NativeFetch {Ensure,Refresh,More};
    struct NativeRequest {bool images;NativeFetch mode;};
    std::vector<NativeRequest> pendingCatalogs; // At most one per stream, in arrival order.
    lume::wallpaper::CatalogResult nativeVideos,nativeImages,nativeFavorites;
    lume::wallpaper::CatalogResult nativeFeatured;
    bool pendingFeatured=false,fetchingFeatured=false;
    ULONGLONG featuredChecked=0;
    std::string featuredError;
    unsigned nativeTopic=0;
    lume::wallpaper::CatalogResult nativeTopicItems;
    struct PanelFeed {
        unsigned tab=0, seed=0;
        std::size_t count=0;
        bool more=false;
        std::vector<lume::wallpaper::CatalogItem> items;
    } panel;
    std::vector<lume::wallpaper::CatalogItem> catalog;
    std::vector<MpvDisplay> displays;
    std::map<std::uint64_t,std::string> errors;
    std::map<std::uint64_t,unsigned> retries;
    std::map<std::uint64_t,ULONGLONG> retryAfter;
    std::map<std::uint64_t,ULONGLONG> healthySince;
    std::map<std::uint64_t,ULONGLONG> systemPausedSince;
    std::map<std::uint64_t,ULONGLONG> lastPlayerRebuildAt;
    std::map<std::uint64_t,std::uint64_t> lastPlayerGpuGeneration;
    std::set<std::uint64_t> pendingGpuRefresh;
    std::set<std::uint64_t> lockSuppressed;
    std::uint64_t observedResumeGeneration=0;
    // Right after sign-in Lume can start before Explorer has a desktop to
    // attach to. Until this tick that case is retried every DesktopRetryMs and
    // does not count as one of the three retries for a failing player.
    ULONGLONG desktopWaitUntil=0;
    bool wallpaperEngineConflict=false;
    static constexpr ULONGLONG DesktopRetryMs=500,DesktopWaitMs=60000;
    static constexpr ULONGLONG RecoveryRetryMs=5000,RecoveryCooldownMs=30000,RecoveryHealthyMs=60000,
        ResumeCoalesceMs=3000;
    static constexpr std::uint64_t MpvSoftMemoryLimit=1024ull<<20,MpvHardMemoryLimit=2048ull<<20;
    static constexpr ULONGLONG HeartbeatMs=10*60*1000;
    ULONGLONG lastHeartbeat=0;
    std::unique_ptr<WallpaperResourceMonitor> resourceMonitor;
    Json frames;
    bool framesLoaded=false,framesDirty=false;
    ULONGLONG frameSweepAt=0;
    std::map<std::uint64_t,std::uint64_t> lastPrivate;
    HWND foregroundCacheWindow=nullptr;
    DWORD foregroundCachePid=0;
    bool foregroundCacheIsApplication=false;
    ULONGLONG foregroundCacheAt=0;
    bool ForegroundApplicationActive(const MpvDisplay* display=nullptr) {
        if(options.verification){
            if(!options.verificationParent)return false;
            if(display&&options.verificationForegroundApplicationOnDisplay)
                return options.verificationForegroundApplicationOnDisplay(display->id);
            return options.verificationForegroundApplication&&options.verificationForegroundApplication();
        }
        const HWND active=GetForegroundWindow();
        HWND foregroundWindow=active?GetAncestor(active,GA_ROOTOWNER):nullptr;
        if(!foregroundWindow)foregroundWindow=active;
        DWORD pid=0;if(foregroundWindow)GetWindowThreadProcessId(foregroundWindow,&pid);
        const auto now=GetTickCount64();
        const bool cached=foregroundWindow==foregroundCacheWindow&&pid==foregroundCachePid&&now-foregroundCacheAt<1000;
        if(!cached){
            foregroundCacheWindow=foregroundWindow;foregroundCachePid=pid;foregroundCacheAt=now;
            foregroundCacheIsApplication=detail::WallpaperExternalApplicationForegroundNative(active);
        }
        if(!foregroundCacheIsApplication)return false;
        if(!display)return true;
        RECT bounds{};
        return GetWindowRect(foregroundWindow,&bounds)&&
            detail::WallpaperForegroundWindowIntersectsDisplay(bounds,display->bounds);
    }

    bool Inactive()const{return locked.load()||suspended.load()||displayOff.load();}
    ULONGLONG Interval(ULONGLONG normal)const{
        if(options.verification&&options.verificationParent&&options.verificationRecoveryMilliseconds)
            return std::max<ULONGLONG>(1,normal*std::max(100u,options.verificationRecoveryMilliseconds)/RecoveryCooldownMs);
        return normal;
    }
    bool GridCovered(const MpvDisplay& display)const{
        if(options.verification)return options.verificationParent&&options.verificationFullscreen?
            options.verificationFullscreen(display.id):false;
        return detail::WallpaperDisplayGridCoveredNative(display.bounds);
    }
    bool FullscreenApplication(const MpvDisplay& display,bool foregroundOnly)const{
        if(options.verification)return options.verificationParent&&options.verificationFullscreen?
            options.verificationFullscreen(display.id):false;
        return detail::WallpaperFullscreenWindowNative(display.bounds,foregroundOnly);
    }
    bool OnBatteryPower()const{
        if(options.verification)return false;
        SYSTEM_POWER_STATUS status{};
        return GetSystemPowerStatus(&status)&&status.ACLineStatus==0;
    }
    bool PowerSaverActive()const{
        if(options.verification)return false;
        SYSTEM_POWER_STATUS status{};
        return energySaver.load()||(GetSystemPowerStatus(&status)&&status.SystemStatusFlag!=0);
    }
    bool RemoteDesktopActive()const{
        return !options.verification&&GetSystemMetrics(SM_REMOTESESSION)!=0;
    }
    bool PolicyPauseForDisplay(const MpvDisplay& display){
        bool fullscreen=false;
        if(performanceSettings.fullscreenBehavior=="pause") {
            if(performanceSettings.algorithm=="foreground")fullscreen=FullscreenApplication(display,true);
            else if(performanceSettings.algorithm=="all")fullscreen=FullscreenApplication(display,false);
            else if(performanceSettings.algorithm=="grid")fullscreen=GridCovered(display);
        }
        const bool focus=performanceSettings.focusBehavior=="pause"&&ForegroundApplicationActive(&display);
        return fullscreen||focus;
    }
    bool ShouldPause(const MpvDisplay& display){
        if(lockSuppressed.count(display.id)||Inactive()||
            (performanceSettings.batteryBehavior=="pause"&&OnBatteryPower())||
            (performanceSettings.powerSaverBehavior=="pause"&&PowerSaverActive())||
            (performanceSettings.remoteDesktopBehavior=="pause"&&RemoteDesktopActive()))return true;
        if(performanceSettings.displayPausePolicy!="all")return PolicyPauseForDisplay(display);
        for(const auto& candidate:displays)
            if(PolicyPauseForDisplay(candidate))return true;
        return false;
    }
    void ResetRecovery(std::uint64_t id,ULONGLONG now){
        retries[id]=0;retryAfter[id]=now;healthySince.erase(id);
    }
    void RecoveryAttempt(std::uint64_t id,ULONGLONG now){
        auto& count=retries[id];if(count<3)++count;
        retryAfter[id]=now+Interval(count>=3?RecoveryCooldownMs:RecoveryRetryMs);
        healthySince.erase(id);
    }
    static constexpr const char* WallpaperEngineConflictError="WALLPAPER_CONFLICT_WALLPAPER_ENGINE";
    bool ConflictActive()const{
        if(options.verification)
            return options.verificationParent&&options.verificationWallpaperLayerOccupied?
                options.verificationWallpaperLayerOccupied():false;
        return lume::platform::windows::WallpaperLayerOccupied();
    }
    void EnterWallpaperEngineConflict(){
        if(wallpaperEngineConflict)return;
        wallpaperEngineConflict=true;
        for(const auto id:controller->ActiveDisplays())controller->Stop(id);
        automaticPause.clear();lockSuppressed.clear();pendingGpuRefresh.clear();healthySince.clear();
        retries.clear();retryAfter.clear();
        for(const auto& pref:preferences.displays)errors[pref.display]=WallpaperEngineConflictError;
        RestoreSystemWallpaper(std::nullopt,true);
        diag::Log("wallpaper","desktop wallpaper layer is occupied by another program; yielding the desktop");
    }
    void LeaveWallpaperEngineConflict(ULONGLONG now){
        if(!wallpaperEngineConflict)return;
        wallpaperEngineConflict=false;
        for(const auto& pref:preferences.displays){
            if(errors[pref.display]==WallpaperEngineConflictError)errors[pref.display].clear();
            ResetRecovery(pref.display,now);
        }
        desktopWaitUntil=now+DesktopWaitMs;
        diag::Log("wallpaper","desktop wallpaper layer is free again; resuming");
    }
    bool WaitingForDesktop()const{
        if(GetTickCount64()>=desktopWaitUntil)return false;
        for(const auto& [id,failure]:errors)if(failure=="MPV_DESKTOP_NOT_READY")return true;
        return false;
    }
    std::set<std::uint64_t> automaticPause;
    std::map<std::string,std::string> mediaUrls;
    std::vector<std::uint64_t> pendingApplyTargets;
    struct DownloadRequest {
        std::string id;
        std::vector<std::uint64_t> applyTargets;
        std::uint64_t cancellation;
        std::optional<lume::wallpaper::CatalogItem> indexedItem = {};
    };
    std::deque<DownloadRequest> downloadQueue;
    std::string previewId,loadStatus="fresh",error,catalogStatus="idle",catalogError;
    Json download={{"id",""},{"status","idle"},{"received",0},{"total",0},{"error",""}};
    bool writable=true,networkBusy=false,playerAvailable=false,catalogDirty=true,libraryDirty=true;
    bool imageCatalogKnown=false,videoCatalogKnown=false;
    std::vector<std::pair<std::string,std::string>> pendingDownloadRecords;
    struct Admission {
        lume::wallpaper::CatalogItem item;
        std::string source;
        std::uint64_t generation;
        std::uint64_t cancellation;
    };
    std::vector<Admission> pendingAdmissions;
    std::shared_ptr<bool> admissionAlive = std::make_shared<bool>(true); // UI-thread gate.
    std::uint64_t revision=0;
    Impl(HINSTANCE instance,WallpaperSessionOptions options,Notify notify)
        :instance(instance),options(std::move(options)),notify(std::move(notify)),
        performanceSettings(this->options.performanceSettings),
        library(this->options.root){}
    std::string SettingsPath()const{return (fs::u8path(options.root)/"preferences.json").u8string();}
    std::string HiddenLegacyPath()const{return (fs::u8path(options.root)/"hidden-legacy.json").u8string();}
    void LoadLegacyLibrary() {
        if(!options.nativeItems||!options.findLegacyLibrary)return;
        legacyUnavailable=true;
        const auto root=options.findLegacyLibrary();
        if(!root)return;
        if(!root->empty()) {
            lume::wallpaper::Library previous(*root);
            if(!previous.Load().ok)return;
            const auto hidden=lume::wallpaper::FavoritesStore(files).Load(HiddenLegacyPath());
            if(!hidden.writable)return;
            hiddenLegacy=std::set<std::string>(hidden.ids.begin(),hidden.ids.end());
            previous.SetProtectedResolver([this](const auto& entry){return ResolveProtected(entry,legacyLibrary->Root());});
            legacyLibrary=std::move(previous);
        }
        legacyUnavailable=false;
        if(error==LegacyStorageError)error.clear();
        libraryDirty=true;
    }
    bool SetLegacyHidden(const std::string& id,bool hide) {
        if(!legacyLibrary||!legacyLibrary->Find(id)||static_cast<bool>(hiddenLegacy.count(id))==hide)return true;
        auto next=hiddenLegacy;
        if(hide)next.insert(id);else next.erase(id);
        if(!lume::wallpaper::FavoritesStore(files).Save(HiddenLegacyPath(),{next.begin(),next.end()})) {
            error="WALLPAPER_SAVE_FAILED";return false;
        }
        hiddenLegacy=std::move(next);
        libraryDirty=true;
        return true;
    }
    static bool Present(const lume::wallpaper::LibraryEntry& entry) {
        std::error_code ec;
        return fs::is_regular_file(fs::u8path(entry.localPath),ec);
    }
    const lume::wallpaper::Library& MediaLibrary(const std::string& id)const {
        if(!legacyLibrary||hiddenLegacy.count(id))return library;
        const auto previous=legacyLibrary->Find(id);
        if(!previous)return library;
        const auto installed=library.Find(id);
        if(installed&&(Present(*installed)||!Present(*previous)))return library;
        return *legacyLibrary;
    }
    template<class Visit> void VisitLocalMedia(Visit visit)const {
        for(const auto& entry:library.Items())visit(entry,library);
        if(legacyLibrary)for(const auto& entry:legacyLibrary->Items())
            if(!hiddenLegacy.count(entry.item.id))visit(entry,*legacyLibrary);
    }
    void MigrateLegacyDisplayPreferences() {
        auto next = preferences;
        std::set<std::uint64_t> occupied;
        for (const auto& pref : next.displays) {
            if (std::any_of(displays.begin(), displays.end(), [&](const auto& display) {
                    return display.id == pref.display;
                })) occupied.insert(pref.display);
        }

        bool changed = false;
        for (auto& pref : next.displays) {
            if (occupied.count(pref.display)) continue;
            const MpvDisplay* match = nullptr;
            bool ambiguous = false;
            for (const auto& display : displays) {
                if (display.legacyId != pref.display) continue;
                if (match) {
                    ambiguous = true;
                    break;
                }
                match = &display;
            }
            if (!match || ambiguous || occupied.count(match->id)) continue;
            pref.display = match->id;
            occupied.insert(match->id);
            changed = true;
        }
        if (!changed) return;

        preferences = std::move(next);
        if (!writable || !preferencesStore.Save(SettingsPath(), preferences)) {
            error = "WALLPAPER_SAVE_FAILED";
            return;
        }
        loadStatus = "loaded";
    }
    static LRESULT CALLBACK WindowProc(HWND window,UINT message,WPARAM w,LPARAM l) {
        auto self=reinterpret_cast<Impl*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if(message==WM_NCCREATE) {
            self=static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(window,message,w,l);
        if(message==NotifyMessage) {
            std::wstring update;
            std::optional<std::vector<NativeWallpaperItem>> items;
            std::vector<std::pair<std::string,std::string>> records;
            std::vector<Admission> admissions;
            {
                std::lock_guard<std::mutex> lock(self->snapshotMutex);
                update=self->fullNotification?Wide(self->pendingSnapshot.dump()):Wide(Json{{"version",1},{"type","wallpaper-progress"},
                    {"download",self->latestProgress}}.dump());
                self->pendingSnapshot=Json::object();
                items.swap(self->pendingItems);
                self->notifyPending=false;self->fullNotification=false;
                records.swap(self->pendingDownloadRecords);
                admissions.swap(self->pendingAdmissions);
            }
            if(!self->stopping&&self->options.downloadCompleted)for(auto& record:records) {
                try {self->options.downloadCompleted(std::move(record.first),std::move(record.second));}
                catch (...) {}
            }
            if (!self->stopping) for (auto& request : admissions) {
                if(request.generation!=self->downloadGeneration)continue;
                const auto alive = self->admissionAlive;
                auto id = request.item.id;
                auto completed = [self, alive, item=std::move(request.item), generation=request.generation,
                                  cancellation=request.cancellation](std::string failure, std::string memberUrl) {
                    if (!*alive) return;
                    self->Complete([self, item, generation, cancellation, failure=std::move(failure),
                                    memberUrl=std::move(memberUrl)]() mutable {
                        if (generation!=self->downloadGeneration) return;
                        const bool cancelled=self->cancel||cancellation!=self->operationCancellation;
                        if (cancelled||!failure.empty()) {
                            self->networkBusy=false;
                            self->pendingApplyTargets.clear();
                            self->download["status"]=cancelled||failure=="WALLPAPER_CANCELLED" ? "cancelled" : "failed";
                            self->download["error"]=cancelled ? "WALLPAPER_CANCELLED" : failure;
                            self->PublishDownloadFinished();
                            return;
                        }
                        self->StartDownload(std::move(item),generation,std::move(memberUrl));
                    });
                };
                if(request.cancellation!=self->operationCancellation)completed("WALLPAPER_CANCELLED",{});
                else self->options.authorizeDownload(std::move(id),std::move(request.source),std::move(completed));
            }
            if(!self->stopping&&items)self->options.nativeItems(std::move(*items));
            if(!self->stopping&&self->notify)self->notify(update);
            return 0;
        }
        if(message==WM_WTSSESSION_CHANGE) {
            if(w==WTS_SESSION_LOCK)self->locked=true;
            if(w==WTS_SESSION_UNLOCK){
                const bool wasInactive=self->Inactive();
                self->locked=false;self->suspended=false;self->displayOff=false;
                self->unlockedPending=true;
                if(wasInactive)++self->gpuRefreshGeneration;
                ++self->resumeGeneration;
            }
            SetEvent(self->wake);return 0;
        }
        if(message==WM_POWERBROADCAST) {
            if(w==PBT_APMSUSPEND)self->suspended=true;
            if(w==PBT_APMRESUMEAUTOMATIC||w==PBT_APMRESUMESUSPEND){
                const bool wasSuspended=self->suspended.exchange(false);
                const bool wasDisplayOff=w==PBT_APMRESUMESUSPEND&&self->displayOff.exchange(false);
                if(wasSuspended||wasDisplayOff)++self->gpuRefreshGeneration;
                ++self->resumeGeneration;
            }
            if(w==PBT_POWERSETTINGCHANGE&&l) {
                const auto setting=reinterpret_cast<POWERBROADCAST_SETTING*>(l);
                if(setting->DataLength==sizeof(DWORD)&&IsEqualGUID(setting->PowerSetting,GUID_CONSOLE_DISPLAY_STATE)){
                    const bool off=*reinterpret_cast<const DWORD*>(setting->Data)==0;
                    if(self->displayOff.exchange(off)&&!off){++self->gpuRefreshGeneration;++self->resumeGeneration;}
                }else if(setting->DataLength==sizeof(DWORD)&&
                         IsEqualGUID(setting->PowerSetting,GUID_POWER_SAVING_STATUS)){
                    self->energySaver=*reinterpret_cast<const DWORD*>(setting->Data)!=0;
                }
            }
            SetEvent(self->wake);return TRUE;
        }
        if(message==WM_DISPLAYCHANGE){++self->gpuRefreshGeneration;++self->resumeGeneration;SetEvent(self->wake);return 0;}
        return DefWindowProcW(window,message,w,l);
    }
    bool Enqueue(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(queueMutex);
        if(stopping||!wake)return false;
        if(jobs.size()>=64){rejected=true;SetEvent(wake);return false;}
        jobs.push_back({++nextJob,std::move(job)});++pendingCommands;SetEvent(wake);return true;
    }
    void CancelPerformanceRequests() {
        // queueMutex also serializes admission with Restore/Shutdown.
        acceptingPerformance=false;
        for(const auto& request:performanceRequests)request->CancelPending();
    }
    void ConfirmUnchangedPerformanceRequests() {
        // queueMutex is held. Only the actor confirms a policy; startup file
        // I/O and first frames need not finish to acknowledge that same policy.
        if(stopping||!performanceConfirmed)return;
        for(const auto& request:performanceRequests) {
            std::lock_guard<std::mutex> lock(request->mutex);
            if(request->status==PerformanceRequest::Status::Done)continue;
            if(request->status!=PerformanceRequest::Status::Queued)break;
            if(std::chrono::steady_clock::now()<request->deadline) {
                // A later no-op cannot overtake an earlier actual mode change.
                if(request->settings!=performanceSettings)break;
                request->result=true;
            }
            request->status=PerformanceRequest::Status::Done;
            request->ready.notify_all();
        }
    }
    bool SetPerformanceSettings(const PerformanceSettings& settings) {
        if(!application_settings::IsValidPerformanceSettings(settings))return false;
        auto request=std::make_shared<PerformanceRequest>(settings);
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            if(stopping||!acceptingPerformance)return false;
            if(performanceConfirmed&&performanceSettings==settings&&
                std::all_of(performanceRequests.begin(),performanceRequests.end(),[](const auto& pending) {
                    std::lock_guard<std::mutex> lock(pending->mutex);
                    return pending->status==PerformanceRequest::Status::Done;
                }))return true;
            if(jobs.size()>=64)return false;
            jobs.push_back({++nextJob,[this,request,settings] {
                {
                    std::lock_guard<std::mutex> lock(request->mutex);
                    if(request->status!=PerformanceRequest::Status::Queued)return;
                    if(stopping||std::chrono::steady_clock::now()>=request->deadline) {
                        request->status=PerformanceRequest::Status::Done;request->ready.notify_all();return;
                    }
                    request->status=PerformanceRequest::Status::Running;
                    request->ready.notify_all();
                }
                {
                    std::lock_guard<std::mutex> queueLock(queueMutex);
                    performanceSettings=settings;
                    performanceConfirmed=true;
                    {
                        std::lock_guard<std::mutex> lock(request->mutex);
                        request->result=true;request->status=PerformanceRequest::Status::Done;
                    }
                    ConfirmUnchangedPerformanceRequests();
                }
                Poll();
                request->ready.notify_all();
            }});
            performanceRequests.push_back(request);
            ++pendingCommands;SetEvent(wake);
        }
        bool result=false;
        {
            std::unique_lock<std::mutex> lock(request->mutex);
            request->ready.wait_until(lock,request->deadline,[&]{
            return request->status!=PerformanceRequest::Status::Queued;
            });
        if(request->status==PerformanceRequest::Status::Queued)
            request->status=PerformanceRequest::Status::Done;
            // Once claimed by the actor, only its bounded transaction may
            // decide the result. A caller timeout cannot race a late commit.
            request->ready.wait(lock,[&]{return request->status==PerformanceRequest::Status::Done;});
            result=request->result;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            performanceRequests.erase(std::remove(performanceRequests.begin(),performanceRequests.end(),request),
                performanceRequests.end());
        }
        return result;
    }
    bool SetBalancedMode(bool enabled) {
        auto settings=performanceSettings;
        settings.fullscreenBehavior=enabled?"pause":"ignore";
        return SetPerformanceSettings(settings);
    }
    void Complete(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(queueMutex);
        if(stopping||!wake)return;
        // Worker completions have a separate queue so page commands cannot
        // prevent the catalog and media workers from retiring.
        completions.push_back({++nextJob,std::move(job)});++pendingCommands;SetEvent(wake);
    }
    std::wstring Snapshot()const {
        std::lock_guard<std::mutex> lock(snapshotMutex);
        return snapshot.empty()?std::wstring{}:Wide(snapshot.dump());
    }
    bool NotificationPending()const {
        std::lock_guard<std::mutex> lock(snapshotMutex);
        return notifyPending;
    }
    void PublishProgress() {
        bool post=false;
        {
            std::lock_guard<std::mutex> lock(snapshotMutex);
            latestProgress=download;
            snapshot["download"]=download;
            if(fullNotification)pendingSnapshot["download"]=download;
            if(!notifyPending){notifyPending=true;post=true;}
        }
        if(post&&window&&!stopping)PostMessageW(window,NotifyMessage,0,0);
    }
    std::string Url(const lume::wallpaper::LibraryEntry& entry)const {
        const auto found=mediaUrls.find(entry.item.id);
        if(found!=mediaUrls.end())return found->second;
        if(!entry.protectedMedia)return "https://lume-wallpaper.local/"+fs::u8path(entry.localPath).filename().u8string();
        return {};
    }
    lume::wallpaper::LibraryResult ResolveProtected(const lume::wallpaper::LibraryEntry& entry,const std::string& root) {
        if(const auto it=mediaUrls.find(entry.item.id);it!=mediaUrls.end())return {true,entry.item.id,it->second,{}};
        std::string failure;
        auto reader=net::EncryptedMediaReader::Open(root,entry.localPath,failure);
        if(!reader)return {false,entry.item.id,{},failure};
        WallpaperMediaSource source;source.bytes=reader->Size();
        source.extension=lume::wallpaper::MediaExtension(entry.item);
        if(!source.extension.empty()&&source.extension.front()=='.')source.extension.erase(0,1);
        if(source.extension=="jpg"||source.extension=="jpeg")source.contentType="image/jpeg";
        else if(source.extension=="png")source.contentType="image/png";
        else if(source.extension=="webp")source.contentType="image/webp";
        else if(source.extension=="bmp")source.contentType="image/bmp";
        else if(source.extension=="webm")source.contentType="video/webm";
        else if(source.extension=="mkv")source.contentType="video/x-matroska";
        else source.contentType="video/mp4";
        source.read=[reader](std::uint64_t offset,char* buffer,std::size_t capacity,std::size_t& read){
            return reader->Read(offset,buffer,capacity,read);
        };
        net::StaticImageSource staticSource{source.bytes,source.read};
        auto url=media.Register(entry.item.id,std::move(source));
        if(url.empty())return {false,entry.item.id,{},"WALLPAPER_MEDIA_SERVER"};
        if(entry.item.kind==lume::wallpaper::MediaKind::Image) {
            const auto slash=url.rfind('/');
            const auto prefix=slash==std::string::npos?std::string{}:url.substr(0,slash+1);
            if(!controller->AllowMediaUrlPrefix(prefix)||
                !controller->AllowStaticImageSource(url,std::move(staticSource))) {
                controller->RevokeMediaUrlPrefix(prefix);media.Remove(entry.item.id);
                return {false,entry.item.id,{},"WALLPAPER_MEDIA_CAPABILITY"};
            }
        }
        mediaUrls[entry.item.id]=url;
        if(!options.nativeItems){catalogDirty=true;libraryDirty=true;}
        return {true,entry.item.id,url,{}};
    }
    void ReleaseMedia() {
        std::set<std::string> retained;
        if(!previewId.empty())retained.insert(previewId);
        for(const auto& pref:preferences.displays)if(controller->IsRunning(pref.display))retained.insert(pref.wallpaperId);
        for(auto it=mediaUrls.begin();it!=mediaUrls.end();) {
            if(!retained.count(it->first)){
                const auto slash=it->second.rfind('/');
                if(slash!=std::string::npos)controller->RevokeMediaUrlPrefix(it->second.substr(0,slash+1));
                media.Remove(it->first);it=mediaUrls.erase(it);
                if(!options.nativeItems){catalogDirty=true;libraryDirty=true;}
            }
            else ++it;
        }
    }
    std::vector<NativeWallpaperItem> NativeItems()const {
        using namespace lume::wallpaper;
        // Keep the owner with the winning entry; a missing primary can fall back
        // to the previous library, whose encrypted file uses a different key.
        struct Stored { const LibraryEntry* entry; const Library* owner; };
        std::map<std::string_view,Stored> local;
        VisitLocalMedia([&](const auto& entry,const auto& owner){
            const auto [found,inserted]=local.emplace(entry.item.id,Stored{&entry,&owner});
            if(!inserted&&!Present(*found->second.entry)&&Present(entry))found->second={&entry,&owner};
        });
        std::set<std::string_view> favorites;
        for(const auto& item:nativeFavorites.items)favorites.insert(item.id);
        std::vector<NativeWallpaperItem> items;
        items.reserve(nativeVideos.items.size()+nativeImages.items.size()+nativeTopicItems.items.size()+
            local.size()+favorites.size()+panel.items.size());
        const auto append=[&](const CatalogItem& source,const Stored* stored,bool listed) {
            const auto* entry=stored ? stored->entry : nullptr;
            auto& item=items.emplace_back();
            item.id=source.id;item.title=Wide(source.title);
            item.category=source.category;
            item.video=source.kind==MediaKind::Video;
            item.createdAt=source.createdAt;
            item.width=source.width;item.height=source.height;item.bytes=source.sizeBytes;
            item.inCatalog=listed;item.inLibrary=entry!=nullptr;
            item.official=!entry||!entry->imported;
            if(entry) {
                item.missing=!Present(*entry);
                item.downloaded=!item.missing;
            }
            if(item.official) {
                item.thumbnail=source.thumbnailUrl;
                item.heroThumbnail=source.heroThumbnailUrl;
                if(entry&&item.downloaded&&!item.video&&entry->protectedMedia&&entry->item.kind==MediaKind::Image) {
                    item.originalKey=(stored->owner==&library ? "original|current|" : "original|legacy|")+
                        entry->item.id+"|"+entry->item.sha256;
                    item.openOriginal=[root=stored->owner->Root(),file=entry->localPath]() -> net::StaticImageSource {
                        std::string error;
                        auto reader=net::EncryptedMediaReader::Open(root,file,error);
                        if(!reader)return {};
                        return {reader->Size(),[reader](std::uint64_t offset,char* data,std::size_t size,std::size_t& read){
                            return reader->Read(offset,data,size,read);
                        }};
                    };
                }
            }else if(!entry->protectedMedia&&!item.missing) {
                item.thumbnail=entry->localPath;
                item.heroThumbnail=entry->localPath;
            }
        };
        for(const auto* list:{&nativeVideos,&nativeImages,&nativeTopicItems})for(const auto& item:list->items) {
            const auto found=local.find(item.id);
            append(item,found==local.end()?nullptr:&found->second,true);
            items.back().topicOnly=list==&nativeTopicItems;
            if(found!=local.end())local.erase(found);
            favorites.erase(item.id);
        }
        for(const auto& item:nativeFavorites.items)
            if(favorites.count(item.id)&&!local.count(item.id))append(item,nullptr,false);
        VisitLocalMedia([&](const auto& entry,const auto&){
            const auto it=local.find(entry.item.id);
            if(it!=local.end()&&it->second.entry==&entry)append(entry.item,&it->second,false);
        });
        if(!nativeFeatured.items.empty()) {
            std::map<std::string_view,unsigned> ranks;
            unsigned rank=0;
            for(const auto& row:nativeFeatured.items)ranks.emplace(row.id,++rank);
            for(auto& item:items) {
                const auto found=ranks.find(item.id);
                if(found!=ranks.end()&&item.official){item.featuredRank=found->second;ranks.erase(found);}
            }
            for(const auto& row:nativeFeatured.items) {
                const auto found=ranks.find(row.id);
                if(found==ranks.end())continue;
                append(row,nullptr,false);items.back().featuredRank=found->second;
                ranks.erase(found);
            }
        }
        if(!panel.items.empty()) {
            // Existing gallery, favorite and library rows keep their position
            // and flags. Only the panel interprets this independent ordering.
            std::map<std::string_view,unsigned> ranks;
            unsigned rank=0;
            for(const auto& row:panel.items)ranks.emplace(row.id,++rank);
            for(auto& item:items) {
                const auto found=ranks.find(item.id);
                if(found==ranks.end())continue;
                if(item.official&&!item.video)item.panelRank=found->second;
                ranks.erase(found);
            }
            for(const auto& row:panel.items) {
                const auto found=ranks.find(row.id);
                if(found==ranks.end())continue;
                append(row,nullptr,false);
                items.back().panelRank=found->second;
                ranks.erase(found);
            }
        }
        return items;
    }
    void ReleaseHiddenCatalog() {
        // Finish lookups for queued downloads and merge both parts of an
        // in-flight refresh before dropping the page-only list.
        if(!options.nativeItems||nativePageVisible||catalogStatus=="loading"||networkBusy||!downloadQueue.empty())return;
        nativeVideos={};nativeImages={};nativeFavorites={};
        nativeFeatured={};featuredChecked=0;featuredError.clear();
        nativeTopicItems={};nativeTopic=0;
        imageCatalogKnown=false;videoCatalogKnown=false;
        catalogStatus="idle";catalogError.clear();
    }
    void Publish(bool complete=false) {
        UpdateResourceMonitor();
        if(complete){catalogDirty=true;libraryDirty=true;}
        std::optional<std::vector<NativeWallpaperItem>> pageItems;
        if(options.nativeItems) {
            ReleaseHiddenCatalog();
            if(nativePageVisible&&(catalogDirty||libraryDirty))pageItems=NativeItems();
            catalogDirty=false;libraryDirty=false;
        }
        Json items=Json::array(),local=Json::array(),screens=Json::array();
        std::map<std::string,const lume::wallpaper::LibraryEntry*> storedById;
        if(catalogDirty)for(const auto& entry:library.Items())storedById.emplace(entry.item.id,&entry);
        if(catalogDirty)for(const auto& item:catalog) {
            const auto found=storedById.find(item.id);
            const auto* stored=found==storedById.end()?nullptr:found->second;
            // A video not downloaded yet previews from its short clip when the
            // catalog has one; the page only shows this URL, never downloads it.
            const auto& remote=item.previewUrl.empty()?item.mediaUrl:item.previewUrl;
            Json record={{"id",item.id},{"title",item.title},{"kind",Kind(item.kind)},{"thumbnail",item.thumbnailUrl},
                {"url",stored?Url(*stored):remote},{"width",item.width},{"height",item.height},{"bytes",item.sizeBytes},
                {"libraryId",stored?item.id:""}};
            if(!item.heroThumbnailUrl.empty())record["heroThumbnail"]=item.heroThumbnailUrl;
            if(item.homeOrder)record["homeOrder"]=*item.homeOrder;
            items.push_back(std::move(record));
        }
        if(libraryDirty)for(const auto& entry:library.Items()) {
            std::error_code ec;
            Json record={{"id",entry.item.id},{"title",entry.item.title},{"kind",Kind(entry.item.kind)},
                {"thumbnail",entry.item.thumbnailUrl},{"url",Url(entry)},{"bytes",entry.item.sizeBytes},
                {"official",!entry.imported},{"width",entry.item.width},{"height",entry.item.height},
                {"missing",!fs::is_regular_file(fs::u8path(entry.localPath),ec)}};
            if(!entry.item.heroThumbnailUrl.empty())record["heroThumbnail"]=entry.item.heroThumbnailUrl;
            if(entry.item.homeOrder)record["homeOrder"]=*entry.item.homeOrder;
            local.push_back(std::move(record));
        }
        for(const auto& display:displays) {
            const auto pref=std::find_if(preferences.displays.begin(),preferences.displays.end(),[&](const auto& p){return p.display==display.id;});
            const bool has=pref!=preferences.displays.end(),running=controller&&controller->IsRunning(display.id);
            const bool paused=has&&(pref->paused||automaticPause.count(display.id));
            screens.push_back({{"id",std::to_string(display.id)},{"name",Utf8(display.name)},
                {"width",display.bounds.right-display.bounds.left},{"height",display.bounds.bottom-display.bounds.top},
                {"primary",display.primary},{"wallpaperId",has?pref->wallpaperId:""},
                {"state",!errors[display.id].empty()?"failed":running?(paused?"paused":"playing"):"stopped"},
                {"autoPaused",automaticPause.count(display.id)!=0},{"fit",!has||pref->cover?"cover":"contain"},
                {"volume",has?pref->volume:0},{"error",errors[display.id]}});
        }
        // A temporarily disconnected or cooling-down display still needs the
        // actor to recover it later, even when no player process exists.
        const bool recoveryPending=!preferences.displays.empty();
        work=networkBusy||!downloadQueue.empty()||catalogStatus=="loading"||recoveryPending||
            (controller&&!controller->ActiveDisplays().empty());
        auto queued=Json::array();
        for(const auto& request:downloadQueue)queued.push_back(request.id);
        Json update={{"version",1},{"type","wallpaper-state"},{"revision",++revision},
            {"status",networkBusy?"busy":"idle"},{"error",error},{"loadStatus",loadStatus},
            {"playerAvailable",playerAvailable},{"catalogStatus",catalogStatus},{"catalogError",catalogError},
            {"displays",std::move(screens)},{"download",download},{"downloadQueue",std::move(queued)},
            {"pauseFullscreen",preferences.pauseFullscreen}};
        if(options.nativeItems) {
            update["hasImages"]=nativeImages.imageCatalogLoaded;update["hasVideos"]=nativeVideos.videoCatalogLoaded;
            update["moreImages"]=nativeImages.cursor.HasMore();update["moreVideos"]=nativeVideos.cursor.HasMore();
            update["selectedTopic"]=nativeTopic;
            update["indexedTopic"]=nativeTopicItems.imageCatalogLoaded?nativeTopic:0u;
            update["hasFeatured"]=nativeFeatured.imageCatalogLoaded;
            update["featuredLoading"]=fetchingFeatured||pendingFeatured;
            update["featuredError"]=featuredError;
            if(panel.count) {
                update["panelTab"]=panel.tab;update["panelSeed"]=panel.seed;
                update["panelIndexed"]=!panel.items.empty();update["panelMore"]=panel.more;
            }
        }
        if(catalogDirty){update["catalog"]=std::move(items);catalogDirty=false;}
        if(libraryDirty){update["library"]=std::move(local);libraryDirty=false;}
        if(complete||!snapshot.contains("likedIds"))update["likedIds"]=Json::array();
        bool post=false;
        {
            std::lock_guard<std::mutex> lock(snapshotMutex);
            // Keep a complete snapshot for reopening the page, but only send
            // changed collections across WebView's JSON boundary.
            if(pageItems)pendingItems=std::move(pageItems);
            snapshot.update(update);
            if(notifyPending&&fullNotification)pendingSnapshot.update(update);
            else pendingSnapshot=update;
            latestProgress=download;
            fullNotification=true;if(!notifyPending){notifyPending=true;post=true;}
        }
        if(post&&window&&!stopping)PostMessageW(window,NotifyMessage,0,0);
    }
    bool StartPlayback(const lume::wallpaper::PlaybackPreference& pref,bool updateStill=true,int fadeMs=0) {
        const bool started=StartPlaybackOnce(pref,fadeMs);
        if(started&&updateStill)ApplySignInStill(pref);
        diag::Log("wallpaper",started?"display "+std::to_string(pref.display)+" playing "+pref.wallpaperId:
            "display "+std::to_string(pref.display)+" failed to play "+pref.wallpaperId+": "+errors[pref.display]);
        return started;
    }
    bool StartPlaybackOnce(const lume::wallpaper::PlaybackPreference& pref,int fadeMs) {
        if(wallpaperEngineConflict){errors[pref.display]=WallpaperEngineConflictError;return false;}
        const auto& source=MediaLibrary(pref.wallpaperId);
        const auto entry=source.Find(pref.wallpaperId);
        if(!entry){errors[pref.display]="WALLPAPER_LIBRARY_NOT_FOUND";return false;}
        if(!playerAvailable&&entry->item.kind==lume::wallpaper::MediaKind::Video) {
            errors[pref.display]="WALLPAPER_PLAYER_MISSING";return false;
        }
        if(options.verification&&!options.verificationParent){errors[pref.display]="WALLPAPER_SYSTEM_EFFECTS_DISABLED";return false;}
        auto resolved=source.ResolvePlayablePath(pref.wallpaperId);
        if(!resolved.ok){errors[pref.display]=resolved.error;return false;}
        if(resolved.path.find("http://127.0.0.1:")==0) {
            const auto slash=resolved.path.rfind('/');
            if(slash==std::string::npos||!controller->AllowMediaUrlPrefix(resolved.path.substr(0,slash+1))) {
                errors[pref.display]="WALLPAPER_MEDIA_CAPABILITY";return false;
            }
        }
        const auto monitor=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
        const bool autoPause=monitor!=displays.end()&&ShouldPause(*monitor);
        const auto previousPlayer=controller->PlayerIdentity(pref.display);
        const auto refreshGeneration=gpuRefreshGeneration.load();
        if(!controller->StartWithFade(pref.display,resolved.path,autoPause||pref.paused?0:fadeMs)) {
            // Start either restores the previous media or stops its owned player.
            const auto failure=controller->LastError();
            if(failure=="MPV_DESKTOP_CONFLICT"){
                EnterWallpaperEngineConflict();
                errors[pref.display]=WallpaperEngineConflictError;
            }else errors[pref.display]=failure;
            return false;
        }
        if(!controller->SetFit(pref.display,pref.cover)||
            !controller->SetVolume(pref.display,pref.volume)||
            !controller->Command(pref.display,(pref.paused||autoPause)?
                lume::wallpaper::MpvCommand::Pause:lume::wallpaper::MpvCommand::Resume)) {
            errors[pref.display]=controller->LastError();controller->Stop(pref.display);return false;
        }
        errors[pref.display].clear();
        const auto currentPlayer=controller->PlayerIdentity(pref.display);
        // Switching media may reuse the same mpv process. Only a newly created
        // player establishes that its GPU resources belong to this return.
        if(currentPlayer&&(!previousPlayer||currentPlayer->pid!=previousPlayer->pid||
            currentPlayer->createdFileTime!=previousPlayer->createdFileTime)){
            lastPlayerRebuildAt[pref.display]=GetTickCount64();
            lastPlayerGpuGeneration[pref.display]=refreshGeneration;
            pendingGpuRefresh.erase(pref.display);
        }else if(entry->item.kind!=lume::wallpaper::MediaKind::Video)pendingGpuRefresh.erase(pref.display);
        if(autoPause&&!pref.paused)automaticPause.insert(pref.display);else automaticPause.erase(pref.display);
        return true;
    }
    bool Save(const lume::wallpaper::PlaybackPreferences& next) {
        if(!writable||!preferencesStore.Save(SettingsPath(),next)){error="WALLPAPER_SAVE_FAILED";return false;}
        preferences=next;loadStatus="loaded";error.clear();return true;
    }
    void Control(const ui::WallpaperPageCommand& command,int fadeMs=0) {
        error.clear();
        if(command.action==Action::PauseFullscreen) {
            // Older wallpaper pages can still send this field. Playback policy
            // is now owned by the application Performance settings.
            Publish();return;
        }
        if(command.action==Action::StopAll) {
            pendingApplyTargets.clear();
            for(auto& request:downloadQueue)request.applyTargets.clear();
            auto next=preferences;next.displays.clear();
            if(Save(next)){
                for(auto id:controller->ActiveDisplays())controller->Stop(id);
                errors.clear();automaticPause.clear();lockSuppressed.clear();healthySince.clear();
                ReleaseMedia();RestoreSystemWallpaper();
                if(!options.verification)WidgetMaterialRuntime::SetWallpaper(nullptr,nullptr);
            }
            Publish();return;
        }
        const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==command.display;});
        if(display==displays.end()){error="WALLPAPER_DISPLAY_MISSING";Publish();return;}
        if(command.action==Action::Stop) {
            SupersedePendingApply({command.display});
        }
        auto next=preferences;
        auto pref=std::find_if(next.displays.begin(),next.displays.end(),[&](const auto& p){return p.display==command.display;});
        if(command.action==Action::Apply) {
            if(!MediaLibrary(command.id).Find(command.id)){error="WALLPAPER_LIBRARY_NOT_FOUND";Publish();return;}
            const bool hadPrevious=pref!=next.displays.end();
            const bool wasLockSuppressed=lockSuppressed.erase(command.display)!=0;
            const auto previousFailure=errors[command.display];
            if(pref==next.displays.end()){next.displays.push_back({command.display,command.id,false,0,true});pref=next.displays.end()-1;}
            else {pref->wallpaperId=command.id;pref->paused=false;}
            if(!StartPlayback(*pref,false,fadeMs)){
                if(wasLockSuppressed)lockSuppressed.insert(command.display);
                error=errors[command.display];
                // A rejected candidate can leave the previous media restored
                // and verified by Start. Report that application failure at
                // page level without labelling the retained wallpaper failed.
                if(hadPrevious&&controller->IsRunning(command.display))errors[command.display]=previousFailure;
                ReleaseMedia();Publish();return;
            }
            if(!Save(next)) {
                if(wasLockSuppressed)lockSuppressed.insert(command.display);
                controller->Stop(command.display);
                for(const auto& previous:preferences.displays)if(previous.display==command.display)StartPlayback(previous);
            }else {ApplySignInStill(*pref,false,fadeMs>0);}
        } else if(pref==next.displays.end()){error="WALLPAPER_NOT_PLAYING";}
        else if(command.action==Action::Stop) {
            next.displays.erase(pref);
            if(Save(next)){
                controller->Stop(command.display);errors.erase(command.display);automaticPause.erase(command.display);
                lockSuppressed.erase(command.display);healthySince.erase(command.display);
                RestoreSystemWallpaper(command.display);
                if(!options.verification)WidgetMaterialRuntime::SetWallpaper(&display->bounds,nullptr);
            }
        } else {
            const auto original=*pref;bool applied=false;
            if(command.action==Action::Pause){pref->paused=true;applied=controller->Command(command.display,lume::wallpaper::MpvCommand::Pause);}
            else if(command.action==Action::Resume){pref->paused=false;applied=controller->Command(command.display,lume::wallpaper::MpvCommand::Resume);}
            else if(command.action==Action::Fit){pref->cover=command.flag;applied=controller->SetFit(command.display,command.flag);}
            else if(command.action==Action::Volume){pref->volume=command.volume;applied=controller->SetVolume(command.display,command.volume);}
            if(!applied)error=controller->LastError();
            else if(!Save(next)) {
                controller->SetFit(original.display,original.cover);controller->SetVolume(original.display,original.volume);
                controller->Command(original.display,(original.paused||automaticPause.count(original.display))?
                    lume::wallpaper::MpvCommand::Pause:lume::wallpaper::MpvCommand::Resume);
            }else if(command.action==Action::Pause||command.action==Action::Resume){
                automaticPause.erase(command.display);
                if(command.action==Action::Resume)lockSuppressed.erase(command.display);
            }
            else if(command.action==Action::Fit)ApplySignInStill(*pref);
        }
        ResetRecovery(command.display,GetTickCount64());
        ReleaseMedia();Publish();
    }
    void ApplyOnDisplays(const std::string& id,const std::vector<std::uint64_t>& targets,bool cancelDownload=false,int fadeMs=0) {
        std::string failure;
        for(const auto display:targets) {
            if(stopping||(cancelDownload&&cancel))break;
            ui::WallpaperPageCommand command;command.action=Action::Apply;command.id=id;command.display=display;
            Control(command,fadeMs);
            if(!error.empty()&&failure.empty())failure=error;
        }
        if(!failure.empty()){error=failure;Publish();}
    }
    void SupersedePendingApply(const std::vector<std::uint64_t>& targets) {
        const auto clear=[&](auto& pending) {
            pending.erase(std::remove_if(pending.begin(),pending.end(),[&](auto display) {
                return std::find(targets.begin(),targets.end(),display)!=targets.end();
            }),pending.end());
        };
        clear(pendingApplyTargets);
        for(auto& request:downloadQueue)clear(request.applyTargets);
    }
    bool IsDownloaded(const std::string& id) {
        const auto stored=MediaLibrary(id).Find(id);
        return stored&&Present(*stored);
    }
    void ApplyPlaylistItem(const std::string& id,std::uint64_t target,int durationMs) {
        if(!writable||!IsDownloaded(id))return;
        std::vector<std::uint64_t> targets;
        for(const auto& display:displays) {
            if(target&&display.id!=target)continue;
            const auto pending=[&](const auto& ids){return std::find(ids.begin(),ids.end(),display.id)!=ids.end();};
            if(pending(pendingApplyTargets)||std::any_of(downloadQueue.begin(),downloadQueue.end(),
                [&](const auto& request){return pending(request.applyTargets);}))continue;
            const auto pref=std::find_if(preferences.displays.begin(),preferences.displays.end(),
                [&](const auto& p){return p.display==display.id;});
            if(pref!=preferences.displays.end()&&(pref->paused||pref->wallpaperId==id))continue;
            if(ShouldPause(display))continue;
            targets.push_back(display.id);
        }
        BOOL animate=TRUE;
        if(durationMs>0&&SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animate,0)&&!animate)durationMs=0;
        ApplyOnDisplays(id,targets,false,durationMs);
    }
    void RequestApply(const ui::WallpaperPageCommand& command,std::uint64_t requestCancellation) {
        if(!writable){error="WALLPAPER_SAVE_FAILED";Publish();return;}
        std::vector<std::uint64_t> targets;
        for(const auto& display:displays) {
            if(command.action==Action::ApplyAll||display.id==command.display)targets.push_back(display.id);
        }
        if(targets.empty()){error="WALLPAPER_DISPLAY_MISSING";Publish();return;}
        if(IsDownloaded(command.id)) {
            SupersedePendingApply(targets);
            ApplyOnDisplays(command.id,targets);
        }else RequestDownload(command.id,std::move(targets),requestCancellation);
    }
    void LoadCatalog() {
        lume::wallpaper::CatalogCache cache(options.root);
        const auto cached=cache.Load();
        if(cached.ok&&cached.found) {
            imageCatalogKnown=cache.HasImageCatalog();videoCatalogKnown=cache.HasVideoCatalog();
            catalog=std::move(cache).TakeItems();
            catalogStatus="ready";catalogError="WALLPAPER_CATALOG_CACHED";
        }else if(!cached.ok)catalogError=cached.error;
    }
    fs::path NativeCache(bool images)const {
        return fs::u8path(options.root)/(images?"images":"videos");
    }
    // A refreshed first page can legitimately omit a previous favorite.
    // Keep the metadata for those IDs separately, never any media bytes.
    void UpdateNativeFavorites(const std::vector<std::string>& ids,bool opening) {
        using namespace lume::wallpaper;
        const auto root=fs::u8path(options.root)/"favorite-items";
        std::set<std::string_view> missing(ids.begin(),ids.end());
        CatalogResult kept{{},{},true,true};
        const auto take=[&](const CatalogItem& item) {
            if(missing.erase(item.id))kept.items.push_back(item);
        };
        for(const auto* list:{&nativeVideos,&nativeImages,&nativeTopicItems,&nativeFavorites})
            for(const auto& item:list->items)take(item);
        VisitLocalMedia([&](const auto& entry,const auto&){
            if(entry.imported)missing.erase(entry.item.id);
            else take(entry.item);
        });
        const auto recover=[&](const fs::path& directory) {
            if(missing.empty())return;
            CatalogCache cache(directory.u8string());
            if(cache.Load().ok)for(const auto& item:cache.Items())take(item);
        };
        if(opening)recover(root);
        const auto before=kept.items.size();
        // Also recover favorites made before the separate metadata cache.
        recover(NativeCache(false));recover(NativeCache(true));
        nativeFavorites=std::move(kept);
        if((!opening||nativeFavorites.items.size()!=before)&&!CatalogCache(root.u8string()).Save(nativeFavorites).ok) {
            error="WALLPAPER_FAVORITES_SAVE";Publish();
        }
    }
    // Never advance a manifest cursor or write out-of-order rows to its cache.
    // Only the selected topic owns the extra records; normal pages take priority.
    void RebuildNativeTopic() {
        nativeTopicItems={};
        if(!nativeTopic||!options.nativeTopicIndex||!nativeVideos.videoCatalogLoaded||
            !nativeImages.imageCatalogLoaded)return;
        auto rows=options.nativeTopicIndex(nativeTopic,nativeVideos.cursor,nativeImages.cursor);
        if(rows.empty())return;
        nativeTopicItems.imageCatalogLoaded=nativeTopicItems.videoCatalogLoaded=true;
        std::set<std::string_view> listed;
        for(const auto* list:{&nativeVideos,&nativeImages})
            for(const auto& item:list->items)listed.insert(item.id);
        rows.erase(std::remove_if(rows.begin(),rows.end(),[&](const auto& item){
            return listed.count(item.id)!=0;
        }),rows.end());
        nativeTopicItems.items=std::move(rows);
    }
    void RebuildPanelFeed() {
        panel.items={};
        panel.more=false;
        if(!panel.count||!options.nativePanelIndex||!nativeImages.imageCatalogLoaded)return;
        auto rows=options.nativePanelIndex(nativeImages.cursor,panel.tab,panel.seed,panel.count+1);
        panel.more=rows.size()>panel.count;
        if(panel.more)rows.resize(panel.count);
        panel.items=std::move(rows);
    }
    bool MergeNativePage(bool images,lume::wallpaper::CatalogResult page,bool append) {
        using namespace lume::wallpaper;
        auto& current=images?nativeImages:nativeVideos;
        const auto& other=images?nativeVideos:nativeImages;
        if(!page.error.empty()||page.imageCatalogLoaded!=images||page.videoCatalogLoaded==images)return false;
        if(append) {
            if(!current.cursor.HasMore()||current.cursor.etag!=page.cursor.etag||
                current.cursor.total!=page.cursor.total||current.cursor.offset>=page.cursor.offset)return false;
        }else if(!page.cursor.etag.empty()&&current.cursor.etag==page.cursor.etag&&
            current.cursor.total==page.cursor.total&&current.cursor.offset>=page.cursor.offset) {
            // A fresh first range with the same strong tag validates all the
            // already-loaded pages without forcing the user back to page one.
            return true;
        }
        auto key=[](std::string id) {
            std::transform(id.begin(),id.end(),id.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
            return id;
        };
        std::set<std::string> seen,opposite;
        for(const auto& item:other.items)opposite.insert(key(item.id));
        if(append)for(const auto& item:current.items)seen.insert(key(item.id));
        bool invalid=false;
        page.items.erase(std::remove_if(page.items.begin(),page.items.end(),[&](const auto& item){
            auto id=key(item.id);
            if((item.kind==MediaKind::Image)!=images||opposite.count(id))invalid=true;
            return !seen.insert(std::move(id)).second;
        }),page.items.end());
        if(invalid||seen.size()+opposite.size()>kMaxLibraryItems)return false;
        if(!append)current=std::move(page);
        else {
            for(auto& item:page.items)current.items.push_back(std::move(item));
            current.cursor=std::move(page.cursor);
        }
        RebuildNativeTopic();
        if(images&&!append&&panel.count)RebuildPanelFeed();
        catalogDirty=true;
        return true;
    }
    bool ReadNativeCache(bool images) {
        if(images?nativeImages.imageCatalogLoaded:nativeVideos.videoCatalogLoaded)return false;
        lume::wallpaper::CatalogCache cache(NativeCache(images).u8string());
        const auto cached=cache.Load();
        if(!cached.ok||!cached.found||cache.HasImageCatalog()!=images||cache.HasVideoCatalog()==images)return false;
        const auto cursor=cache.Cursor();
        return MergeNativePage(images,{std::move(cache).TakeItems(),{},images,!images,cursor},false);
    }
    void RequestFeatured(bool force) {
        if(!nativePageVisible)return;
        if(!nativeFeatured.imageCatalogLoaded) {
            lume::wallpaper::CatalogCache cache((fs::u8path(options.root)/"featured").u8string());
            if(cache.Load().ok&&cache.HasImageCatalog()) {
                nativeFeatured={std::move(cache).TakeItems(),{},true,true};
                catalogDirty=true;
            }
        }
        if(!force&&featuredChecked&&GetTickCount64()-featuredChecked<300000){Publish();return;}
        if(catalogStatus=="loading"){if(!fetchingFeatured)pendingFeatured=true;return;}
        Refresh(false,false,{},true);
    }
    void RequestNativeCatalog(bool images,NativeFetch mode) {
        if(!nativePageVisible)return;
        if(catalogStatus=="loading") {
            // Featured, videos and images can all be requested in one frame.
            // Coalesce only requests for the same feed, never displace its sibling.
            if(!fetchingFeatured && fetchingImages==images)return;
            const auto queued=std::find_if(pendingCatalogs.begin(),pendingCatalogs.end(),
                [images](const auto& request){return request.images==images;});
            if(queued==pendingCatalogs.end()) {
                pendingCatalogs.push_back({images,mode});
                if(ReadNativeCache(images))Publish();
            }else if(mode!=NativeFetch::Ensure)queued->mode=mode;
            return;
        }
        if(ReadNativeCache(images))catalogStatus="ready";
        const auto& current=images?nativeImages:nativeVideos;
        if(mode==NativeFetch::More&&!current.cursor.HasMore()){Publish();return;}
        if(mode==NativeFetch::Ensure&&(current.imageCatalogLoaded||current.videoCatalogLoaded)) {
            std::error_code ec;
            const auto modified=fs::last_write_time(NativeCache(images)/"catalog-cache.json",ec);
            const auto now=fs::file_time_type::clock::now();
            if(!ec&&modified<=now&&modified>now-std::chrono::minutes(5)) {
                Publish();return;
            }
        }
        Refresh(!images,images,mode==NativeFetch::More?current.cursor:lume::wallpaper::CatalogCursor{});
    }
    lume::wallpaper::CatalogResult FetchNativePage(bool images,lume::wallpaper::CatalogCursor start,bool& append) {
        using namespace lume::wallpaper;
        for(;;) {
            append=start.HasMore();
            CatalogResult page;
            if(options.verification) {
                if(!options.verificationNativeCatalog)return {{},"WALLPAPER_CATALOG_FETCH"};
                page=options.verificationNativeCatalog(images,start,cancelCatalog);
            }else {
                const auto slice=net::FetchCatalogSlice(images,start.offset,start.etag,cancelCatalog);
                if(!slice.error.empty())page.error=slice.error;
                else if(append&&(slice.etag!=start.etag||slice.total!=start.total))page.error="WALLPAPER_CATALOG_CHANGED";
                else page=ParseCatalogSlice(slice.bytes,{slice.etag,start.offset,slice.total},images);
            }
            if(cancelCatalog)return {{},"WALLPAPER_CANCELLED"};
            if(append&&(page.error=="WALLPAPER_CATALOG_CHANGED"||
                (page.error.empty()&&(page.cursor.etag!=start.etag||page.cursor.total!=start.total)))) {
                start={};continue; // restart once; never mix different versions
            }
            if(page.error=="WALLPAPER_RANGE_UNSUPPORTED"&&!options.verification) {
                net::CatalogFetchOptions fallback;
                fallback.imageOnly=images;fallback.videoOnly=!images;
                append=false;
                return net::FetchCatalog(cancelCatalog,fallback);
            }
            return page;
        }
    }
    void AcceptNativePage(bool images,lume::wallpaper::CatalogResult page,bool append) {
        const auto failure=page.error;
        if(MergeNativePage(images,std::move(page),append)) {
            const auto saved=lume::wallpaper::CatalogCache(NativeCache(images).u8string()).Save(
                images?nativeImages:nativeVideos);
            if(!saved.ok)catalogError="WALLPAPER_CATALOG_CACHE_SAVE:"+saved.error;
        }else if(failure.empty())catalogError="WALLPAPER_CATALOG_CONFLICT";
        else if(images?nativeImages.imageCatalogLoaded:nativeVideos.videoCatalogLoaded)
            catalogError="WALLPAPER_CATALOG_OFFLINE:"+failure;
        else catalogError=failure;
        catalogStatus=nativeImages.imageCatalogLoaded||nativeVideos.videoCatalogLoaded?"ready":"failed";
        Publish();
    }
    void AcceptCatalog(lume::wallpaper::CatalogResult result,bool loading=false) {
        catalogError=result.error;
        if(result.imageCatalogLoaded||result.videoCatalogLoaded) {
            const auto replaced=[&](const auto& item) {
                return item.kind==lume::wallpaper::MediaKind::Image?
                    result.imageCatalogLoaded:result.videoCatalogLoaded;
            };
            std::set<std::string> names;
            const auto unique=[&](const auto& item) {
                auto id=item.id;
                std::transform(id.begin(),id.end(),id.begin(),[](unsigned char c){
                    return static_cast<char>(std::tolower(c));
                });
                return names.size()<lume::wallpaper::kMaxLibraryItems&&names.insert(std::move(id)).second;
            };
            const bool valid=std::all_of(result.items.begin(),result.items.end(),unique)&&
                std::all_of(catalog.begin(),catalog.end(),[&](const auto& old){return replaced(old)||unique(old);});
            if(!valid) {
                catalogError="WALLPAPER_CATALOG_CONFLICT";
                catalogStatus=loading?"loading":(imageCatalogKnown||videoCatalogKnown)?"ready":"failed";Publish();return;
            }
            auto merged=std::move(result.items);
            merged.reserve(names.size());
            for(auto& previous:catalog)if(!replaced(previous))merged.push_back(std::move(previous));
            catalog=std::move(merged);
            imageCatalogKnown=imageCatalogKnown||result.imageCatalogLoaded;
            videoCatalogKnown=videoCatalogKnown||result.videoCatalogLoaded;
            // The original WebView uses a single combined cache.
            lume::wallpaper::CatalogResult cacheValue{std::move(catalog),{},imageCatalogKnown,videoCatalogKnown};
            const auto saved=lume::wallpaper::CatalogCache(options.root).Save(cacheValue);
            catalog=std::move(cacheValue.items);
            if(!saved.ok)catalogError="WALLPAPER_CATALOG_CACHE_SAVE:"+saved.error;
            catalogDirty=true;catalogStatus=loading?"loading":"ready";
        }else {
            catalogStatus=(imageCatalogKnown||videoCatalogKnown)?"ready":"failed";
            if(imageCatalogKnown||videoCatalogKnown)catalogError="WALLPAPER_CATALOG_OFFLINE:"+result.error;
        }
        Publish();
    }
    void Refresh(bool videoOnly=false,bool imageOnly=false,lume::wallpaper::CatalogCursor start={},bool featured=false) {
        if(catalogStatus=="loading")return;
        // A previous first-run image fetch may have been interrupted. Preserve
        // the lightweight path only when that collection is already complete.
        videoOnly=videoOnly&&(imageCatalogKnown||options.nativeItems);
        fetchingImages=imageOnly;
        fetchingFeatured=featured;
        cancelCatalog=false;catalogStatus="loading";catalogError.clear();Publish();
        catalogWorker=std::thread([this,videoOnly,imageOnly,featured,start=std::move(start)] {
            net::CatalogFetchOptions fetchOptions;
            fetchOptions.videoOnly=videoOnly;
            fetchOptions.imageOnly=imageOnly;
            const net::VideoCatalogReady videosReady=[this](const auto& videos) {
                // New installs can preview videos while image metadata is
                // still loading.
                Complete([this,batch=videos]()mutable{AcceptCatalog(std::move(batch),true);});
            };
            lume::wallpaper::CatalogResult result;
            bool append=false;
            if(featured) {
                if(options.verification) result=options.verificationFeaturedCatalog?
                    options.verificationFeaturedCatalog(cancelCatalog):lume::wallpaper::CatalogResult{{},"featured-not-configured"};
                else {
                    fetchOptions.imageOnly=true;fetchOptions.mixedCollection=true;
                    fetchOptions.imageUrl=lume::wallpaper::kFeaturedCatalogUrl;
                    result=net::FetchCatalog(cancelCatalog,fetchOptions);
                }
            }
            else if(options.nativeItems)result=FetchNativePage(imageOnly,start,append);
            else if(options.verification&&options.verificationCatalogFetch)
                result=options.verificationCatalogFetch(cancelCatalog,videosReady);
            else result=net::FetchCatalog(cancelCatalog,fetchOptions,videosReady);
            Complete([this,result=std::move(result),imageOnly,append,featured]()mutable {
                catalogWorker.join();
                if(featured) {
                    fetchingFeatured=false;featuredChecked=GetTickCount64();featuredError=result.error;
                    if(result.error.empty()&&result.imageCatalogLoaded) {
                        nativeFeatured=std::move(result);
                        lume::wallpaper::CatalogCache((fs::u8path(options.root)/"featured").u8string()).Save(nativeFeatured);
                        catalogDirty=true;
                    }
                    catalogStatus="ready";Publish();
                }
                else if(options.nativeItems)AcceptNativePage(imageOnly,std::move(result),append);
                else AcceptCatalog(std::move(result));
                if(pendingFeatured) {
                    pendingFeatured=false;
                    RequestFeatured(true);
                }
                // A fresh cache hit completes synchronously, without another
                // worker callback to dispatch the remaining feed.
                while(catalogStatus!="loading" && !pendingCatalogs.empty()) {
                    const auto request=pendingCatalogs.front();
                    pendingCatalogs.erase(pendingCatalogs.begin());
                    RequestNativeCatalog(request.images,request.mode);
                }
            });
        });
    }
    const lume::wallpaper::CatalogItem* FindCatalogItem(const std::string& id)const {
        for(const auto* list:{&catalog,&nativeVideos.items,&nativeImages.items,&nativeTopicItems.items,&nativeFeatured.items,
                              &panel.items,&nativeFavorites.items}) {
            const auto it=std::find_if(list->begin(),list->end(),[&](const auto& item){return item.id==id;});
            if(it!=list->end())return &*it;
        }
        return nullptr;
    }
    WallpaperSession::PreviewStream PreviewSource(const std::string& id,std::wstring& path)const {
        using lume::wallpaper::MediaKind;
        // Do not fetch the original download URL just to show a preview.
        const auto* item=FindCatalogItem(id);
        const auto& source=MediaLibrary(id);
        if(const auto local=source.Find(id);local&&local->item.kind==MediaKind::Video){
            std::error_code ec;
            if(fs::is_regular_file(fs::u8path(local->localPath),ec)){
                if(!local->protectedMedia){path=Wide(local->localPath);return {};}
                return [root=source.Root(),file=local->localPath](const std::atomic<bool>& cancel)->IStream*{
                    std::string failure;
                    auto reader=net::EncryptedMediaReader::Open(root,file,failure);
                    if(!reader||cancel)return nullptr;
                    return net::OpenMediaStream({reader->Size(),[reader](auto offset,char* data,auto count,auto& read){
                        return reader->Read(offset,data,count,read);
                    }});
                };
            }
        }
        if(!item||item->kind!=MediaKind::Video||item->previewUrl.empty()||options.verification)
            return [](const std::atomic<bool>&)->IStream*{return nullptr;};
        return [url=item->previewUrl](const std::atomic<bool>& cancel)->IStream*{
            auto bytes=std::make_shared<std::vector<unsigned char>>(net::FetchPreviewClip(url,cancel));
            if(bytes->empty()||cancel)return nullptr;
            return net::OpenMediaStream({bytes->size(),[bytes](std::uint64_t offset,char* data,std::size_t count,std::size_t& read){
                if(offset>bytes->size()||count>bytes->size()-offset)return false;
                std::memcpy(data,bytes->data()+offset,count);read=count;return true;
            }});
        };
    }
    void RequestDownload(const std::string& id,std::vector<std::uint64_t> applyTargets,
                         std::uint64_t requestCancellation) {
        if(requestCancellation!=operationCancellation)return;
        // A disconnected drive or unreadable manifest must not spend another
        // grant. A user re-adding a removed legacy item can reuse its bytes.
        if(legacyUnavailable)LoadLegacyLibrary();
        if(legacyUnavailable){error=LegacyStorageError;Publish();return;}
        if(const auto previous=legacyLibrary ? legacyLibrary->Find(id) : std::nullopt) {
            if(!SetLegacyHidden(id,false)){Publish();return;}
            libraryDirty=true;
            if(IsDownloaded(id)) {
                if(!applyTargets.empty()) {
                    SupersedePendingApply(applyTargets);
                    ApplyOnDisplays(id,applyTargets);
                }
                Publish();return;
            }
            const auto file=fs::u8path(previous->localPath);
            std::error_code ec;
            // Redownload a genuinely missing official file only on an explicit
            // Download click. A failed Apply or disconnected volume cannot bill.
            if(!fs::is_directory(file.parent_path(),ec) ||
               fs::status(file,ec).type()!=fs::file_type::not_found) {
                legacyUnavailable=true;error=LegacyStorageError;Publish();return;
            }
            if(previous->imported||!applyTargets.empty()) {
                error="WALLPAPER_FILE_MISSING";Publish();return;
            }
        }
        const auto* selected=FindCatalogItem(id);
        if(!selected){error="WALLPAPER_CATALOG_NOT_FOUND";Publish();return;}
        if(!applyTargets.empty()&&!playerAvailable&&selected->kind==lume::wallpaper::MediaKind::Video) {
            error="WALLPAPER_PLAYER_MISSING";Publish();return;
        }
        if(IsDownloaded(id)){Publish();return;}
        const bool active=networkBusy&&download["status"]=="running"&&download["id"]==id;
        const auto queued=std::find_if(downloadQueue.begin(),downloadQueue.end(),[&](const auto& request) {
            return request.id==id;
        });
        if(!active&&queued==downloadQueue.end()&&downloadQueue.size()>=MaxQueuedDownloads) {
            error="WALLPAPER_DOWNLOAD_QUEUE_FULL";Publish();return;
        }
        const bool startNow=!networkBusy&&downloadQueue.empty();
        if(!applyTargets.empty())SupersedePendingApply(applyTargets);
        if(active)pendingApplyTargets.insert(pendingApplyTargets.end(),applyTargets.begin(),applyTargets.end());
        else if(queued!=downloadQueue.end())
            queued->applyTargets.insert(queued->applyTargets.end(),applyTargets.begin(),applyTargets.end());
        else {
            downloadQueue.push_back({id,std::move(applyTargets),requestCancellation});
            // Switching categories or closing the panel releases its extra
            // rows, not downloads already admitted to the queue.
            if(nativeTopicItems.imageCatalogLoaded||!panel.items.empty()||nativeFeatured.imageCatalogLoaded)downloadQueue.back().indexedItem=*selected;
        }
        if(startNow)AdvanceDownloads();
        else Publish();
    }
    void AdvanceDownloads() {
        while(!stopping&&!networkBusy&&!downloadQueue.empty()) {
            auto request=std::move(downloadQueue.front());
            downloadQueue.pop_front();
            if(request.cancellation!=operationCancellation){Publish();continue;}
            if(IsDownloaded(request.id)) {
                ApplyOnDisplays(request.id,request.applyTargets);
                Publish();continue;
            }
            const auto* selected=FindCatalogItem(request.id);
            if(!selected&&request.indexedItem)selected=&*request.indexedItem;
            if(!selected){error="WALLPAPER_CATALOG_NOT_FOUND";Publish();continue;}
            cancel=false;
            if(request.cancellation!=operationCancellation){Publish();continue;}
            BeginDownload(*selected,std::move(request.applyTargets),request.cancellation);
        }
    }
    void PublishDownloadFinished() {
        if(!downloadQueue.empty()&&download["status"]=="failed")error=download["error"].get<std::string>();
        if(download["error"]=="WALLPAPER_DOWNLOAD_QUOTA")downloadQueue.clear();
        Publish();
    }
    void CancelDownload(const std::string& id) {
        if(networkBusy&&download["status"]=="running"&&download["id"]==id) {
            cancel=true;
            pendingApplyTargets.clear();
            download["status"]="cancelled";
            download["error"]="WALLPAPER_CANCELLED";
            if(!network.joinable()) {
                // Release the queue while the account service finishes any request
                // it already admitted. A late callback cannot restart this transfer.
                ++downloadGeneration;
                networkBusy=false;
            }
        } else {
            downloadQueue.erase(std::remove_if(downloadQueue.begin(),downloadQueue.end(),[&](const auto& request) {
                return request.id==id;
            }),downloadQueue.end());
        }
        Publish();
    }
    void BeginDownload(const lume::wallpaper::CatalogItem& item,std::vector<std::uint64_t> applyTargets,
                       std::uint64_t requestCancellation) {
        networkBusy=true;pendingApplyTargets=std::move(applyTargets);
        const auto generation=++downloadGeneration;
        download={{"id",item.id},{"status","running"},{"received",0},{"total",item.sizeBytes},{"error",""}};
        // The active row need not belong to the current tab when the popup
        // reopens or the queue advances. Keep its cover with the transfer.
        if(options.nativeItems)download["thumbnail"]=item.thumbnailUrl;
        if (options.authorizeDownload) {
            auto source=item.mediaUrl;
            constexpr std::string_view cos="https://lume-12345-1444884137.cos.ap-nanjing.myqcloud.com";
            if(source.compare(0,cos.size(),cos)==0)source.replace(0,cos.size(),"https://static.lumedesktop.com");
            { std::lock_guard<std::mutex> lock(snapshotMutex);
              pendingAdmissions.push_back({item,std::move(source),generation,requestCancellation}); }
            Publish();return;
        }
        if (!options.verification) {
            networkBusy=false;pendingApplyTargets.clear();download["status"]="failed";
            download["error"]="WALLPAPER_DOWNLOAD_AUTHORIZATION";PublishDownloadFinished();return;
        }
        Publish();
        StartDownload(item,generation);
    }
    void StartDownload(lume::wallpaper::CatalogItem item,std::uint64_t generation,std::string memberUrl={}) {
        network=std::thread([this,item=std::move(item),generation,memberUrl=std::move(memberUrl)]() mutable {
            net::DownloadOptions setup;setup.protectedWriter=net::MakeProtectedWriterFactory(options.root);
            setup.memberDeliveryUrl=std::move(memberUrl);
            ULONGLONG last=0;
            std::uint64_t reported=0;
            const auto destination=(fs::u8path(options.root)/"media"/(item.id+".apk")).u8string();
            auto result=net::Download(item,destination,cancel,[this,&last,&reported,generation](const net::DownloadProgress& progress){
                const auto now=GetTickCount64();
                if(progress.receivedBytes==reported ||
                   (reported && now-last<250 && progress.receivedBytes!=progress.totalBytes))return;
                reported=progress.receivedBytes;
                last=now;
                Enqueue([this,progress,generation]{
                    if(generation!=downloadGeneration||download["status"]!="running")return;
                    download["received"]=progress.receivedBytes;download["total"]=progress.totalBytes;PublishProgress();
                });
            },setup);
            Complete([this,item,result=std::move(result)] {
                if(network.joinable())network.join();
                networkBusy=false;download["received"]=result.receivedBytes;
                const auto applyTargets=std::move(pendingApplyTargets);pendingApplyTargets.clear();
                if(download["status"]=="cancelled") {
                    // The worker may have finished writing while its completion
                    // was queued. An accepted cancellation owns that unregistered file.
                    if(result.ok) {
                        std::error_code removeError;
                        fs::remove(fs::u8path(result.path),removeError);
                    }
                    Publish();return;
                }
                download["status"]=result.ok?"complete":result.cancelled?"cancelled":"failed";download["error"]=result.error;
                if(result.ok) {
                    const auto registered=library.RegisterDownload(item,result.path);
                    if(!registered.ok){download["status"]="failed";download["error"]=registered.error;}
                    else {
                        catalogDirty=true;libraryDirty=true;
                        if(options.downloadCompleted && !options.authorizeDownload) {
                            auto source=item.mediaUrl;
                            constexpr std::string_view cos="https://lume-12345-1444884137.cos.ap-nanjing.myqcloud.com";
                            if(source.compare(0,cos.size(),cos)==0)
                                source.replace(0,cos.size(),"https://static.lumedesktop.com");
                            std::lock_guard<std::mutex> lock(snapshotMutex);
                            pendingDownloadRecords.emplace_back(item.id,std::move(source));
                        }
                        if(!cancel&&!applyTargets.empty())ApplyOnDisplays(item.id,applyTargets,true);
                    }
                }
                if(download["status"]=="failed")
                    diag::Log("wallpaper","download failed: "+download["error"].get<std::string>()+
                        " bytes="+std::to_string(result.receivedBytes));
                PublishDownloadFinished();
            });
        });
    }
    void ImportFiles(std::vector<std::string> imported,std::uint64_t requestCancellation) {
        if (imported.empty()) return;
        if (networkBusy) { error="WALLPAPER_BUSY"; Publish(); return; }
        if (network.joinable()) network.join();
        networkBusy=true; cancel=false; error.clear(); Publish();
        network=std::thread([this,imported=std::move(imported),requestCancellation] {
            lume::wallpaper::Library isolated(options.root);
            std::string failure;
            const auto remember=[&](const std::string& value){if(failure.empty())failure=value;};
            const auto cancelled=[&]{
                if(stopping||cancel||requestCancellation!=operationCancellation) {
                    cancel=true;remember("WALLPAPER_CANCELLED");return true;
                }
                return false;
            };
            if (!cancelled()) {
                const auto loaded=isolated.Load();
                if (!loaded.ok) remember(loaded.error);
                std::set<std::wstring,ImportPathLess> seen;
                std::size_t importedCount=0;
                for (const auto& path:imported) {
                    if (!loaded.ok||cancelled()) break;
                    try {
                        if(path.empty()||path.find('\0')!=std::string::npos) {
                            remember("WALLPAPER_IMPORT_PATH");continue;
                        }
                        const auto source=fs::absolute(fs::u8path(path)).lexically_normal().make_preferred();
                        if(source.native().size()>32767){remember("WALLPAPER_IMPORT_PATH");continue;}
                        if(!seen.insert(source.native()).second)continue;
                        if(importedCount>=MaxImportFiles){remember("WALLPAPER_IMPORT_LIMIT");break;}
                        if(cancelled())break;
                        const auto result=isolated.ImportLocal(source.u8string(),&cancel);
                        if(result.ok)++importedCount;
                        else {
                            remember(result.error);
                            if(result.error=="WALLPAPER_CANCELLED")break;
                        }
                    }catch(const std::exception&){remember("WALLPAPER_IMPORT_PATH");}
                }
            }
            Complete([this,failure=std::move(failure)] {
                if (network.joinable()) network.join();
                networkBusy=false;
                const auto refreshed=library.Load();
                error=!failure.empty()?failure:refreshed.ok?std::string{}:refreshed.error;
                if (refreshed.ok) {
                    catalogDirty=true;
                    libraryDirty=true;
                }
                Publish();
            });
        });
    }
    void Command(const ui::WallpaperPageCommand& command,const std::string& imported,
        std::uint64_t requestCancellation) {
        error.clear();
        switch(command.action) {
        case Action::Snapshot:Publish(true);break;
        case Action::Refresh:Refresh();break;
        case Action::RefreshVideos:Refresh(true);break;
        case Action::Download:RequestDownload(command.id,{},requestCancellation);break;
        case Action::Apply:case Action::ApplyAll:RequestApply(command,requestCancellation);break;
        case Action::Like: {
            const auto stored=MediaLibrary(command.id).Find(command.id);
            const bool known=(stored&&!stored->imported)||
                std::any_of(catalog.begin(),catalog.end(),[&](const auto& item){return item.id==command.id;});
            if(!known){error="WALLPAPER_CATALOG_NOT_FOUND";Publish();break;}
            error="WALLPAPER_AUTH_REQUIRED";
            Publish();break;
        }
        case Action::Stats:case Action::EndStats:break;
        case Action::Cancel:downloadQueue.clear();pendingApplyTargets.clear();Publish();break;
        case Action::CancelDownload:CancelDownload(command.id);break;
        case Action::Import: {
            if(imported.empty())break;
            ImportFiles({imported},requestCancellation);
            break;
        }
        case Action::Preview: {
            previewId=command.id;
            const auto& source=MediaLibrary(command.id);
            if(const auto entry=source.Find(command.id);entry&&entry->protectedMedia) {
                const auto result=ResolveProtected(*entry,source.Root());if(!result.ok)error=result.error;
            }
            ReleaseMedia();Publish();break;
        }
        case Action::EndPreview:previewId.clear();ReleaseMedia();Publish();break;
        case Action::Remove: {
            if(networkBusy){error="WALLPAPER_BUSY";Publish();break;}
            const bool active=std::any_of(preferences.displays.begin(),preferences.displays.end(),[&](const auto& p){return p.wallpaperId==command.id;});
            if(active||previewId==command.id){error="WALLPAPER_MEDIA_IN_USE";Publish();break;}
            if(!SetLegacyHidden(command.id,true)){Publish();break;}
            if(hiddenLegacy.count(command.id)&&!library.Find(command.id)){Publish();break;}
            const auto result=library.Remove(command.id);if(!result.ok)error=result.error;
            else {catalogDirty=true;libraryDirty=true;}
            Publish();break;
        }
        default:Control(command);break;
        }
    }
    void Poll() {
        const auto now=GetTickCount64();
        const bool unlocked=unlockedPending.exchange(false);
        const auto generation=resumeGeneration.load();
        const bool resumed=generation!=observedResumeGeneration;
        observedResumeGeneration=generation;
        auto current=EnumerateMpvDisplays();bool changed=current.size()!=displays.size();
        if(!changed)for(std::size_t i=0;i<current.size();++i)
            if(current[i].id!=displays[i].id||!EqualRect(&current[i].bounds,&displays[i].bounds)){changed=true;break;}
        displays=std::move(current);
        if(changed){
            MigrateLegacyDisplayPreferences();
            // Screen rectangles may now belong to different displays.
            if(!options.verification){
                WidgetMaterialRuntime::SetWallpaper(nullptr,nullptr);
                for(const auto& pref:preferences.displays)
                    if(controller->IsRunning(pref.display))ApplySignInStill(pref,true);
            }
        }
        if(changed)++gpuRefreshGeneration;
        if(resumed||changed){
            desktopWaitUntil=now+DesktopWaitMs;
            for(const auto& pref:preferences.displays){
                ResetRecovery(pref.display,now);
                if(unlocked&&!performanceSettings.restartAfterLockScreen) {
                    lockSuppressed.insert(pref.display);
                    pendingGpuRefresh.erase(pref.display);
                }else {
                    if(unlocked)lockSuppressed.erase(pref.display);
                    pendingGpuRefresh.insert(pref.display);
                }
            }
            if(writable&&loadStatus=="loaded")RestoreSystemWallpaper();
            ScheduleFrameSweep(5000);
        }
        // 桌面层被 Wallpaper Engine 之类的程序占用时让出桌面：停掉播放器、恢复系统壁纸、保留偏好。
        // 冲突解除后自动恢复。
        {
            const bool conflict=ConflictActive();
            if(conflict!=wallpaperEngineConflict){
                if(conflict)EnterWallpaperEngineConflict();
                else LeaveWallpaperEngineConflict(now);
                changed=true;
            }
            if(wallpaperEngineConflict){
                for(const auto id:controller->ActiveDisplays())controller->Stop(id);
                UpdateResourceMonitor();Heartbeat();ReleaseMedia();
                if(changed)Publish();
                return;
            }
        }
        for(const auto id:controller->ActiveDisplays()) {
            if(std::none_of(displays.begin(),displays.end(),[&](const auto& d){return d.id==id;})){
                controller->Stop(id);automaticPause.erase(id);changed=true;
            }
        }
        for(const auto& pref:preferences.displays) {
            const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
            if(display==displays.end())continue;
            const auto entry=MediaLibrary(pref.wallpaperId).Find(pref.wallpaperId);
            const bool shouldPause=ShouldPause(*display);
            auto& pausedSince=systemPausedSince[pref.display];
            if(shouldPause){if(!pausedSince)pausedSince=now;}else pausedSince=0;
            // A normal fullscreen/desktop transition only changes pause. Keep
            // the healthy player and its last frame attached; rebuilding here
            // exposes the static wallpaper on every return or taskbar switch.
            // Power/display notifications still request fresh GPU resources,
            // and EnsurePlayback below recovers a stalled or failed player.
            if(pendingGpuRefresh.count(pref.display)&&!shouldPause&&entry&&
                entry->item.kind==lume::wallpaper::MediaKind::Video&&controller->IsRunning(pref.display)){
                const auto previous=lastPlayerRebuildAt.find(pref.display);
                const auto builtGeneration=lastPlayerGpuGeneration.find(pref.display);
                if(previous!=lastPlayerRebuildAt.end()&&now-previous->second<ResumeCoalesceMs&&
                    builtGeneration!=lastPlayerGpuGeneration.end()&&builtGeneration->second==gpuRefreshGeneration.load()){
                    // Resume, unlock and display-on normally arrive together.
                    // A recent start from before a new return is not fresh:
                    // coalesce only a player built for this resource generation.
                    pendingGpuRefresh.erase(pref.display);
                }else{
                    RecoveryAttempt(pref.display,now);
                    controller->Stop(pref.display);
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" rebuilding GPU resources after desktop resume");
                    StartPlayback(pref);changed=true;continue;
                }
            }
            if(!controller->IsRunning(pref.display)) {
                if(errors[pref.display].empty()){
                    errors[pref.display]="WALLPAPER_PLAYER_EXITED";changed=true;
                    const auto code=controller->ExitCode(pref.display);
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" player exited, code "+
                        (code?diag::ExitCodeText(*code):std::string("unknown"))+", last private "+std::to_string(lastPrivate[pref.display]>>20)+" MB");
                }
                const bool desktop=errors[pref.display]=="MPV_DESKTOP_NOT_READY"&&GetTickCount64()<desktopWaitUntil;
                if(GetTickCount64()>=retryAfter[pref.display]) {
                    if(desktop)retryAfter[pref.display]=GetTickCount64()+DesktopRetryMs;
                    else RecoveryAttempt(pref.display,GetTickCount64());
                    StartPlayback(pref);changed=true;
                }
                continue;
            }
            if(!controller->EnsurePlayback(pref.display,pref.paused||shouldPause)) {
                const auto failure=controller->LastError();
                if(failure=="MPV_DESKTOP_CONFLICT"){
                    EnterWallpaperEngineConflict();changed=true;continue;
                }
                errors[pref.display]=failure;changed=true;
                healthySince.erase(pref.display);
                if(GetTickCount64()>=retryAfter[pref.display]) {
                    RecoveryAttempt(pref.display,GetTickCount64());
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" playback recovery: "+errors[pref.display]);
                    controller->Stop(pref.display);StartPlayback(pref);
                }
                continue;
            }
            if(!errors[pref.display].empty()){errors[pref.display].clear();changed=true;}
            // Reconcile the actual player on every poll, even if a previous
            // pause write succeeded but its acknowledgement was lost. Intent
            // comes from the current manual/system policy, never an old edge.
            const bool wasAutomatic=automaticPause.count(pref.display)!=0;
            if(!pref.paused&&shouldPause)automaticPause.insert(pref.display);else automaticPause.erase(pref.display);
            changed=changed||(wasAutomatic!=(automaticPause.count(pref.display)!=0));
            auto& healthy=healthySince[pref.display];
            if(!healthy)healthy=now;
            if(retries[pref.display]&&now-healthy>=Interval(RecoveryHealthyMs)){
                retries[pref.display]=0;retryAfter[pref.display]=0;
            }
            // Some GPU drivers make mpv grow without bound over hours of looping
            // (users saw 15 GB overnight). Restart the player once it is clearly
            // past normal use: while hidden past the soft limit, at once past the
            // hard one. Start keeps media, pause, volume and fit.
            const auto bytes=options.verification&&options.verificationParent&&options.verificationPrivateBytes?
                options.verificationPrivateBytes(pref.display):controller->PrivateBytes(pref.display);
            if(bytes){
                lastPrivate[pref.display]=bytes;
                const bool hidden=Inactive()||pref.paused||automaticPause.count(pref.display);
                if(bytes>=(hidden?MpvSoftMemoryLimit:MpvHardMemoryLimit)){
                    diag::Log("wallpaper","display "+std::to_string(pref.display)+" player at "+std::to_string(bytes>>20)+
                        " MB private, restarting ("+(hidden?"hidden":"visible")+")");
                }
                if(bytes>=(hidden?MpvSoftMemoryLimit:MpvHardMemoryLimit)&&GetTickCount64()>=retryAfter[pref.display]){
                    RecoveryAttempt(pref.display,GetTickCount64());
                    // Recover preserves the player's pause state. Keep its automatic
                    // ownership too, so the next poll can resume it even when the
                    // covering app, lock or display-off condition ended mid-restart.
                    const auto refreshGeneration=gpuRefreshGeneration.load();
                    if(controller->Recover(pref.display)){
                        lastPlayerRebuildAt[pref.display]=GetTickCount64();
                        lastPlayerGpuGeneration[pref.display]=refreshGeneration;pendingGpuRefresh.erase(pref.display);
                    }else errors[pref.display]=controller->LastError();
                    changed=true;continue;
                }
            }
        }
        UpdateResourceMonitor();
        Heartbeat();
        ReleaseMedia();if(changed)Publish();
    }
    // Windows shows its own desktop wallpaper from sign-in until Lume starts.
    // Make that a still of the Lume wallpaper (a video's first frame), so the
    // desktop looks right at once and the live wallpaper simply takes over.
    // frames.json keeps which still each display has and the user's own
    // wallpaper, put back when the Lume wallpaper is removed.
    fs::path FramesDirectory()const{
        return options.frameRoot.empty()?fs::u8path(options.root)/"frames":options.frameRoot;
    }
    void LoadFrames() {
        if(framesLoaded)return;
        const auto directory=FramesDirectory();
        const auto directoryAttributes=GetFileAttributesW(directory.c_str());
        if(directoryAttributes!=INVALID_FILE_ATTRIBUTES&&!SafeFrameDirectory(directory))return;
        const auto file=directory/"frames.json";
        const auto attributes=GetFileAttributesW(file.c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES) {
            const auto code=GetLastError();
            if(code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND) {
                frames=Json::object();
                framesLoaded=true;
            }
            return;
        }
        if(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return;
        std::string contents;
        if(!files.ReadBounded(file.u8string(),256*1024,contents))return;
        auto index=Json::parse(contents,nullptr,false);
        if(!index.is_object())return;
        for(const auto& entry:index) {
            if(!entry.is_object())return;
            for(const auto field:{"key","image","original"})
                if(entry.contains(field)&&!entry[field].is_string())return;
        }
        frames=std::move(index);
        framesLoaded=true;
    }
    bool SaveFrames(const Json& index) {
        const auto directory=FramesDirectory();
        if(!SafeFrameDirectory(directory))return false;
        const auto path=directory/"frames.json",temp=directory/"frames.json.tmp";
        const auto attributes=GetFileAttributesW(temp.c_str());
        if(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
            return false;
        return files.Write(temp.u8string(),index.dump(2))&&files.Rename(temp.u8string(),path.u8string());
    }
    void ScheduleFrameSweep(DWORD delay=SignInFrameGraceMs) {
        if(options.verification&&!options.verificationSystemWallpaperPaths)return;
        const auto due=GetTickCount64()+delay;
        if(!frameSweepAt||due<frameSweepAt)frameSweepAt=due;
    }
    void SweepFrames() {
        frameSweepAt=0;
        const auto directory=FramesDirectory();
        if(!SafeFrameDirectory(directory))return;
        if(framesDirty) {
            if(!SaveFrames(frames))return;
            framesDirty=false;
        }
        // Check the durable index at the time of collection.
        framesLoaded=false;
        LoadFrames();
        if(!framesLoaded)return;
        std::set<std::wstring,ImportPathLess> referenced;
        for(const auto& entry:frames) {
            for(const auto field:{"image","original"}) {
                const auto path=entry.value(field,std::string{});
                if(!path.empty())referenced.insert(ReferencedFileName(fs::u8path(path)));
            }
        }
        const auto now=fs::file_time_type::clock::now();
        std::vector<fs::path> candidates;
        std::error_code scanError;
        for(fs::directory_iterator item(directory,scanError),end;!scanError&&item!=end;item.increment(scanError)) {
            const auto& path=item->path();
            const auto name=path.filename().wstring();
            if(!IsSignInFrameName(name)||referenced.count(name))continue;
            const auto attributes=GetFileAttributesW(path.c_str());
            if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
                continue;
            std::error_code timeError;
            const auto modified=item->last_write_time(timeError);
            if(timeError)continue;
            if(modified<=now-SignInFrameGrace)candidates.push_back(path);
            else if(modified<=now)ScheduleFrameSweep();
        }
        if(scanError||candidates.empty())return;
        const auto paths=options.verification?options.verificationSystemWallpaperPaths():net::SystemWallpaperPaths();
        if(!paths)return;
        for(const auto& path:*paths)referenced.insert(ReferencedFileName(fs::path(path)));
        for(const auto& path:candidates) {
            if(!referenced.count(path.filename().wstring()))DeleteFileW(path.c_str());
        }
    }
    bool IsManagedFrame(const fs::path& path,const std::string& displayId={}) const {
        if(path.empty())return false;
        const auto name=ReferencedFileName(path);
        if(!IsSignInFrameName(name))return false;
        if(!displayId.empty()&&name.rfind(L"display-"+Wide(displayId)+L"-",0)!=0)return false;
        std::error_code ec;
        return fs::equivalent(path.parent_path(),FramesDirectory(),ec);
    }
    void ApplySignInStill(const lume::wallpaper::PlaybackPreference& pref,bool rebindOnly=false,bool playlistFade=false){
        if(options.verification)return;
        pendingStills.erase(pref.display);
        const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;});
        if(display==displays.end())return;
        const auto announce=[&](const fs::path& path) {
            if(playlistFade && controller->FadeDuration(pref.display))
                pendingStills[pref.display]={display->bounds,path,pref.cover};
            else WidgetMaterialRuntime::SetWallpaper(&display->bounds,path.c_str(),pref.cover);
        };
        LoadFrames();
        if(!framesLoaded)return;
        const auto displayId=std::to_string(pref.display);
        const auto key=pref.wallpaperId+(pref.cover?"|cover":"|fit");
        auto entry=frames.value(displayId,Json::object());
        std::error_code fsError;
        const auto current=fs::u8path(entry.value("image",std::string{}));
        if(entry.value("key",std::string{})==key&&IsManagedFrame(current,displayId)&&
           fs::is_regular_file(fs::symlink_status(current,fsError))){
            announce(current);
            return;
        }
        if(rebindOnly)return;
        const auto directory=FramesDirectory();
        fs::create_directories(directory,fsError);
        if(fsError||!SafeFrameDirectory(directory))return;
        if(!entry.contains("original")) {
            const auto original=net::SystemWallpaper(display->bounds);
            if(!original)return;
            entry["original"]=IsManagedFrame(fs::path(*original))?std::string{}:Utf8(*original);
            // Save the original before changing Windows, even on the first apply.
            auto next=frames;
            next[displayId]=entry;
            if(!SaveFrames(next))return;
            frames=std::move(next);
            framesDirty=false;
        }
        // A new name per still: Windows keeps its cached copy for an unchanged path.
        ULONGLONG stamp=GetTickCount64();
        fs::path image;
        while(true) {
            image=directory/("display-"+displayId+"-"+std::to_string(stamp++)+".jpg");
            if(GetFileAttributesW(image.c_str())!=INVALID_FILE_ATTRIBUTES)continue;
            if(GetLastError()!=ERROR_FILE_NOT_FOUND)return;
            break;
        }
        ScheduleFrameSweep();
        if(!controller->SaveFrame(pref.display,image.wstring())||!fs::is_regular_file(image,fsError)||
            fs::file_size(image,fsError)==0||fsError) {
            WidgetMaterialRuntime::SetWallpaper(&display->bounds,nullptr);
            diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still not captured: "+controller->LastError());
            return;
        }
        // Explicitly publish the still; Explorer's broadcast is asynchronous.
        announce(image);
        if(!net::SetSystemWallpaper(display->bounds,image.wstring(),pref.cover)){
            diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still could not be set as the Windows wallpaper");
            return;
        }
        entry["key"]=key;entry["image"]=image.u8string();
        frames[displayId]=std::move(entry);
        framesDirty=!SaveFrames(frames);
        if(framesDirty)diag::Log("wallpaper","sign-in still index could not be saved");
        diag::Log("wallpaper","display "+std::to_string(pref.display)+" sign-in still set to "+pref.wallpaperId);
    }
    // Puts the user's own Windows wallpaper back (one display, or all of them).
    void RestoreSystemWallpaper(std::optional<std::uint64_t> only={},bool restoreActive=false){
        if(options.verification)return;
        LoadFrames();
        if(!framesLoaded||frames.empty())return;
        auto next=frames;
        bool changed=false;
        for(auto item=next.begin();item!=next.end();) {
            std::uint64_t id=0;
            const auto& displayId=item.key();
            const auto end=displayId.data()+displayId.size();
            const auto parsed=std::from_chars(displayId.data(),end,id);
            if(parsed.ec!=std::errc{}||parsed.ptr!=end||(only&&*only!=id)||
                (!restoreActive&&std::any_of(preferences.displays.begin(),preferences.displays.end(),
                    [id](const auto& pref){return pref.display==id;}))) {++item;continue;}
            const auto display=std::find_if(displays.begin(),displays.end(),[&](const auto& d){return d.id==id;});
            if(display==displays.end()){++item;continue;}
            const auto system=net::SystemWallpaper(display->bounds);
            if(!system){++item;continue;}
            if(IsManagedFrame(fs::path(*system),displayId)) {
                // A failed or interrupted restore must leave Windows' still available.
                const auto original=fs::u8path(item.value().value("original",std::string{}));
                std::error_code fsError;
                if(original.empty()||IsManagedFrame(original)||!fs::is_regular_file(original,fsError)||
                    !net::SetSystemWallpaper(display->bounds,original.wstring(),true)) {++item;continue;}
            }
            item=next.erase(item);
            changed=true;
        }
        if(changed) {
            if(SaveFrames(next)) {
                frames=std::move(next);
                framesDirty=false;
            }
            ScheduleFrameSweep(5000);
        }
    }
    void UpdateResourceMonitor() {
        if(!resourceMonitor||!controller)return;
        Json context=Json::array();
        for(const auto& pref:preferences.displays){
            const auto identity=controller->PlayerIdentity(pref.display);
            const auto pausedAt=systemPausedSince.find(pref.display);
            const bool systemPaused=Inactive()||lockSuppressed.count(pref.display)!=0||
                (pausedAt!=systemPausedSince.end()&&pausedAt->second!=0);
            // A stable opaque grouping key, without local names or media URLs.
            std::uint64_t wallpaperKey=14695981039346656037ull;
            for(const unsigned char byte:pref.wallpaperId){wallpaperKey^=byte;wallpaperKey*=1099511628211ull;}
            const auto failure=errors.find(pref.display);
            const auto code=failure==errors.end()?std::string{}:failure->second;
            const bool running=controller->IsRunning(pref.display);
            context.push_back({{"displayId",std::to_string(pref.display)},
                {"wallpaperId",std::to_string(wallpaperKey)},
                {"pid",identity?identity->pid:DWORD{0}},
                {"createdFileTime",identity?std::to_string(identity->createdFileTime):"0"},
                {"state",!code.empty()?"failed":running?
                    (pref.paused||systemPaused?"paused":"playing"):"stopped"},
                {"manualPaused",pref.paused},{"systemPaused",systemPaused},
                {"parked",false},{"error",code}});
        }
        resourceMonitor->Update(std::move(context));
    }
    // One line every ten minutes, alongside the separate bounded minute history.
    void Heartbeat() {
        const auto now=GetTickCount64();
        if(lastHeartbeat&&now-lastHeartbeat<HeartbeatMs)return;
        lastHeartbeat=now;
        std::string line;
        for(const auto& pref:preferences.displays){
            line+=" display "+std::to_string(pref.display)+"="+pref.wallpaperId+" "+
                (controller->IsRunning(pref.display)?
                    std::to_string(controller->PrivateBytes(pref.display)>>20)+"MB "+controller->PlaybackDiagnostics(pref.display):std::string("stopped"))+
                (pref.paused||automaticPause.count(pref.display)?" paused":"");
        }
        if(!line.empty())diag::Log("wallpaper","heartbeat"+line+(locked?" locked":"")+
            (suspended?" suspended":"")+(displayOff?" display-off":""));
    }
    void StopWorkers() {
        cancel=true;cancelCatalog=true;
        if(network.joinable())network.join();
        if(catalogWorker.joinable())catalogWorker.join();
    }
    void RunActor() {
        const auto historyDirectory=!options.verification?diag::Directory():
            options.verificationParent?fs::u8path(options.verificationResourceHistoryDirectory):fs::path{};
        if(!historyDirectory.empty())try{resourceMonitor=std::make_unique<WallpaperResourceMonitor>(historyDirectory,
            options.verification?options.verificationResourceHistoryIntervalMilliseconds:60000);}catch(...){}
        controller=std::make_unique<MpvProcessController>(options.executable,options.verificationParent);
        controller->SetCancellation(&stopping);
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            performanceConfirmed=true;
            ConfirmUnchangedPerformanceRequests();
        }
        std::error_code ec;playerAvailable=!options.executable.empty()&&fs::is_regular_file(options.executable,ec);
        library.SetProtectedResolver([this](const auto& entry){return ResolveProtected(entry,library.Root());});
        const auto loaded=library.Load();
        if(!loaded.ok){error=loaded.error;writable=false;loadStatus="failed";}
        LoadLegacyLibrary();
        const auto config=preferencesStore.Load(SettingsPath());
        preferences=config.value;writable=writable&&config.writable;
        loadStatus=writable?(library.Recovered()?"recovered":config.status):"failed";
        // Playback first: the saved wallpaper needs only the local library. The
        // online catalog cache (megabytes of JSON) is for the manager page.
        displays=EnumerateMpvDisplays();desktopWaitUntil=GetTickCount64()+DesktopWaitMs;
        MigrateLegacyDisplayPreferences();
        if(!preferences.displays.empty()&&ConflictActive())EnterWallpaperEngineConflict();
        for(const auto& pref:preferences.displays) {
            if(stopping||wallpaperEngineConflict)break;
            if(std::any_of(displays.begin(),displays.end(),[&](const auto& d){return d.id==pref.display;})) {
                StartPlayback(pref);
                retryAfter[pref.display]=GetTickCount64()+(errors[pref.display]=="MPV_DESKTOP_NOT_READY"?DesktopRetryMs:5000);
            }
        }
        if(!options.nativeItems)LoadCatalog();
        if(options.verification&&options.verificationSystemWallpaperPaths)SweepFrames();
        else ScheduleFrameSweep(5000);
        Publish();
        initializing=false;
        if(!work&&!NotificationPending())Publish();
        if(!stopping&&writable&&config.status=="loaded")RestoreSystemWallpaper();
        ULONGLONG nextPoll=0;
        while(!stopping) {
            const bool fading=controller->AdvanceFades(GetTickCount64());
            for(const auto& [id,still]:pendingStills) {
                if(controller->IsRunning(id))
                    WidgetMaterialRuntime::SetWallpaper(&still.bounds,still.path.c_str(),still.cover,controller->FadeDuration(id));
            }
            pendingStills.clear();
            auto wait=preferences.displays.empty()?INFINITE:WaitingForDesktop()?static_cast<DWORD>(DesktopRetryMs):500;
            if(fading)wait=std::min<DWORD>(wait,16);
            if(frameSweepAt&&!fading) {
                const auto now=GetTickCount64();
                wait=std::min(wait,frameSweepAt<=now?0UL:static_cast<DWORD>(frameSweepAt-now));
            }
            const auto signal=MsgWaitForMultipleObjects(1,&wake,FALSE,wait,QS_ALLINPUT);
            MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);}
            std::deque<Job> pending;
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                // Terminal callbacks have reserved capacity, not priority:
                // earlier Stop/Cancel jobs must precede a completed download.
                while(!jobs.empty()||!completions.empty()) {
                    auto& source=jobs.empty()?completions:completions.empty()?jobs:
                        jobs.front().sequence<completions.front().sequence?jobs:completions;
                    pending.push_back(std::move(source.front()));source.pop_front();
                }
            }
            for(auto& job:pending){if(stopping)break;job.run();--pendingCommands;}
            if(rejected.exchange(false)&&!stopping){error="WALLPAPER_BUSY";Publish();}
            // Animation frames must not trigger a fresh display scan and mpv IPC every 16 ms.
            if(!stopping&&(!fading||signal==WAIT_OBJECT_0||!pending.empty()||GetTickCount64()>=nextPoll)) {
                AdvanceDownloads();
                Poll();
                nextPoll=GetTickCount64()+(WaitingForDesktop()?DesktopRetryMs:500);
                if(frameSweepAt&&GetTickCount64()>=frameSweepAt)SweepFrames();
            }
            // A page can close while a command is queued. Notify again after
            // the final command finishes so Shell can reevaluate keep-alive.
            if(!stopping&&!pending.empty()&&!pendingCommands&&!work&&!NotificationPending())Publish();
        }
        StopWorkers();
        for(auto id:controller->ActiveDisplays())controller->Stop(id);
        UpdateResourceMonitor();resourceMonitor.reset();
        media.Stop();mediaUrls.clear();controller.reset();work=false;pendingCommands=0;initializing=false;
    }
    bool Restore() {
        if(stopping)return false;
        if(actor.joinable())return true;
        if(options.root.empty())return false;
        if(!options.frameRoot.empty()&&(!options.frameRoot.is_absolute()||
            options.frameRoot.native().find(L'\0')!=std::wstring::npos))return false;
        std::error_code ec;fs::create_directories(fs::u8path(options.root)/"media",ec);if(ec)return false;
        wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!wake)return false;
        actorFinished=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!actorFinished){CloseHandle(wake);wake=nullptr;return false;}
        WNDCLASSEXW klass{};klass.cbSize=sizeof(klass);klass.hInstance=instance;klass.lpfnWndProc=WindowProc;
        klass.lpszClassName=L"LumeNativeWallpaperSession";
        if(!RegisterClassExW(&klass)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS){
            CloseHandle(wake);wake=nullptr;CloseHandle(actorFinished);actorFinished=nullptr;return false;
        }
        window=CreateWindowExW(0,klass.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,instance,this);
        if(!window){
            CloseHandle(wake);wake=nullptr;CloseHandle(actorFinished);actorFinished=nullptr;return false;
        }
        if(!options.verification) {
            WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION);
            power=RegisterPowerSettingNotification(window,&GUID_CONSOLE_DISPLAY_STATE,DEVICE_NOTIFY_WINDOW_HANDLE);
            energySaverPower=RegisterPowerSettingNotification(window,&GUID_POWER_SAVING_STATUS,DEVICE_NOTIFY_WINDOW_HANDLE);
        }
        initializing=true;
        try{
            std::lock_guard<std::mutex> lock(queueMutex);
            acceptingPerformance=true;
            actor=std::thread([this] {
            try{RunActor();}catch(...){
                {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    CancelPerformanceRequests();
                }
                StopWorkers();
                error="WALLPAPER_RUNTIME_FAILED";work=false;pendingCommands=0;initializing=false;
                if(controller){for(auto id:controller->ActiveDisplays())controller->Stop(id);}
                resourceMonitor.reset();
                media.Stop();mediaUrls.clear();
                try{Publish();}catch(...){}
                controller.reset();
            }
            {
                std::lock_guard<std::mutex> lock(queueMutex);
                CancelPerformanceRequests();
            }
            if(!options.verification&&!preferences.displays.empty())
                WidgetMaterialRuntime::SetWallpaper(nullptr,nullptr);
            SetEvent(actorFinished);
        });}catch(...){Shutdown();return false;}
        return true;
    }
    void Shutdown() {
        *admissionAlive=false;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            stopping=true;cancel=true;cancelCatalog=true;CancelPerformanceRequests();if(wake)SetEvent(wake);
        }
        if(actor.joinable()) {
            // Destroying an actor-owned child can synchronously notify its
            // UI-thread parent. A plain join would block both threads.
            // Only service sent messages; do not reenter page/timer callbacks
            // or consume WM_QUIT while ownership is being torn down.
            while(MsgWaitForMultipleObjectsEx(1,&actorFinished,INFINITE,QS_SENDMESSAGE,
                MWMO_INPUTAVAILABLE)!=WAIT_OBJECT_0) {
                MSG sent{};PeekMessageW(&sent,nullptr,0,0,PM_NOREMOVE|PM_QS_SENDMESSAGE);
            }
            actor.join();
        }
        StopWorkers();
        media.Stop();work=false;pendingCommands=0;initializing=false;
        if(power){UnregisterPowerSettingNotification(power);power=nullptr;}
        if(energySaverPower){UnregisterPowerSettingNotification(energySaverPower);energySaverPower=nullptr;}
        if(window){WTSUnRegisterSessionNotification(window);DestroyWindow(window);window=nullptr;}
        if(wake){CloseHandle(wake);wake=nullptr;}
        if(actorFinished){CloseHandle(actorFinished);actorFinished=nullptr;}
        std::lock_guard<std::mutex> lock(queueMutex);jobs.clear();completions.clear();
    }
};
WallpaperSession::WallpaperSession(HINSTANCE instance,WallpaperSessionOptions options,Notify notify)
    :impl_(std::make_unique<Impl>(instance,std::move(options),std::move(notify))){}
WallpaperSession::~WallpaperSession(){Shutdown();}
bool WallpaperSession::Restore(){return impl_->Restore();}
void WallpaperSession::SetGameIdle(bool){}
bool WallpaperSession::PreviewVideo(std::string id,std::function<void(std::wstring,PreviewStream)> play) {
    if(!impl_->options.nativeItems||!play||!ui::ValidWallpaperId(id))return false;
    return impl_->Enqueue([self=impl_.get(),id=std::move(id),play=std::move(play)]{
        if(!self->nativePageVisible)return;
        std::wstring path=L"preview.mp4";
        auto stream=self->PreviewSource(id,path);
        play(std::move(path),std::move(stream));
    });
}
void WallpaperSession::SetNativePageVisible(bool visible,std::vector<std::string> favorites) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),visible,favorites=std::move(favorites)] {
        self->nativePageVisible=visible;
        if(visible) {
            if(self->legacyUnavailable) {
                self->LoadLegacyLibrary();
                if(self->legacyUnavailable&&self->error.empty())self->error=LegacyStorageError;
            }
            if(favorites.empty())self->nativeFavorites={};
            else self->UpdateNativeFavorites(favorites,true);
            self->Publish(true);
        }else {
            self->pendingCatalogs.clear();
            self->pendingFeatured=false;
            self->panel={};
            self->ReleaseHiddenCatalog();
        }
    });
}
void WallpaperSession::EnsureNativeCatalog(bool images,bool force) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),images,force]{
        self->RequestNativeCatalog(images,force?Impl::NativeFetch::Refresh:Impl::NativeFetch::Ensure);
    });
}
void WallpaperSession::EnsureNativeFeatured(bool force) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),force]{self->RequestFeatured(force);});
}
void WallpaperSession::LoadMoreNativeCatalog(bool images) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),images]{self->RequestNativeCatalog(images,Impl::NativeFetch::More);});
}
void WallpaperSession::SetNativeTopic(unsigned topic) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),topic] {
        if(!self->nativePageVisible||self->nativeTopic==topic)return;
        self->nativeTopic=topic;
        self->RebuildNativeTopic();
        self->catalogDirty=true;
        self->Publish();
    });
}
void WallpaperSession::SetNativePanelFeed(unsigned tab,unsigned seed,std::size_t count) {
    if(!impl_->options.nativeItems||!impl_->options.nativePanelIndex||tab>2)return;
    count=std::min(count,lume::wallpaper::kMaxLibraryItems);
    impl_->Complete([self=impl_.get(),tab,seed,count] {
        auto& panel=self->panel;
        if(!self->nativePageVisible||(panel.tab==tab&&panel.seed==seed&&panel.count==count))return;
        const bool hadRows=!panel.items.empty();
        panel={};
        if(count) {
            panel.tab=tab;panel.seed=seed;panel.count=count;
            self->RebuildPanelFeed();
        }
        // An empty feed has only a tab/seed acknowledgement. In particular,
        // do not re-project the whole gallery while waiting on the first page.
        if(hadRows||!panel.items.empty())self->catalogDirty=true;
        self->Publish();
    });
}
void WallpaperSession::SetNativeFavorites(std::vector<std::string> favorites) {
    if(!impl_->options.nativeItems)return;
    impl_->Complete([self=impl_.get(),favorites=std::move(favorites)] {
        self->UpdateNativeFavorites(favorites,false);
    });
}
bool WallpaperSession::SetPerformanceSettings(
    const application_settings::Preferences::PerformanceSettings& settings) {
    return impl_->SetPerformanceSettings(settings);
}
bool WallpaperSession::SetBalancedMode(bool enabled){return impl_->SetBalancedMode(enabled);}
bool WallpaperSession::HandlePage(const ui::WallpaperPageCommand& command,HWND owner) {
    if(impl_->stopping)return false;
    if(command.action==Action::Cancel) {
        ++impl_->operationCancellation;impl_->cancel=true;
        impl_->Complete([self=impl_.get(),command]{self->Command(command,{},0);});
        return true;
    }
    std::string path;
    if(command.action==Action::Import) {
        if(impl_->options.verification)return false;
        path=ChooseMedia(owner);
        if(path.empty())return false;
    }
    const auto requestCancellation=impl_->operationCancellation.load();
    return impl_->Enqueue([self=impl_.get(),command,path=std::move(path),requestCancellation]{
        self->Command(command,path,requestCancellation);
    });
}
bool WallpaperSession::ApplyForPlaylist(const std::string& id,std::uint64_t display,int durationMs) {
    // Slow decoding can span multiple one-second ticks. Skip stale ticks rather
    // than playing a backlog of commands after the display becomes available.
    if(impl_->stopping||!ui::ValidWallpaperId(id)||impl_->playlistApplying.exchange(true))return false;
    if(impl_->Enqueue([self=impl_.get(),id,display,durationMs]{
        self->ApplyPlaylistItem(id,display,std::clamp(durationMs,0,3000));
        self->playlistApplying=false;
    }))return true;
    impl_->playlistApplying=false;
    return false;
}
void WallpaperSession::HandleDroppedFiles(std::vector<std::wstring> paths) {
    if(impl_->stopping||paths.empty())return;
    const auto requestCancellation=impl_->operationCancellation.load();
    std::vector<std::string> imported;
    imported.reserve(paths.size());
    for(const auto& path:paths) {
        // Keep invalid inputs in order so the worker reports the first error.
        imported.push_back(path.size()>32767?std::string{}:Utf8(path));
    }
    impl_->Enqueue([self=impl_.get(),imported=std::move(imported),requestCancellation]{
        self->ImportFiles(std::move(imported),requestCancellation);
    });
}
std::wstring WallpaperSession::State()const{return impl_->Snapshot();}
bool WallpaperSession::IsOfficialId(std::string_view id)const {
    if(!ui::ValidWallpaperId(id)||impl_->stopping)return false;
    std::lock_guard<std::mutex> lock(impl_->snapshotMutex);
    for(const auto* key:{"catalog","library"}) {
        const auto records=impl_->snapshot.find(key);
        if(records==impl_->snapshot.end()||!records->is_array())continue;
        for(const auto& item:*records)if(item.value("id",std::string{})==id&&
            (std::string_view(key)=="catalog"||item.value("official",false)))return true;
    }
    return false;
}
std::wstring WallpaperSession::MediaDirectory()const {
    return impl_->options.root.empty()?std::wstring{}:(fs::u8path(impl_->options.root)/"media").wstring();
}
bool WallpaperSession::HasWork()const{return impl_->work||impl_->initializing||impl_->pendingCommands!=0;}
void WallpaperSession::Shutdown(){impl_->Shutdown();}
}
