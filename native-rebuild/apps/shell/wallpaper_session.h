#pragma once
#include "core/application_settings/application_settings.h"
#include "core/ui/wallpaper_page_protocol.h"
#include "core/wallpaper/catalog.h"
#include "platform/windows/wallpaper/static_image.h"
#include <windows.h>
#include <objidl.h>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lume::shell {
namespace detail {
// Top-to-bottom visible window candidates after filtering hidden/cloaked and
// non-application windows. Kept separate so desktop visibility is testable
// without moving windows on the user's desktop.
struct WallpaperCoverageWindow {
    RECT bounds{};
    bool desktop=false;
    bool shellOverlay=false;
    bool maximized=false;
};
bool WallpaperDisplayCovered(const RECT& display,const std::vector<WallpaperCoverageWindow>& windows,
                             bool desktopForeground=false);
bool WallpaperDisplayGridCovered(const RECT& display,const std::vector<WallpaperCoverageWindow>& windows,
                                 bool desktopForeground=false);
bool WallpaperForegroundWindowIntersectsDisplay(const RECT& window,const RECT& display);
// Read-only native window enumeration shared by production and explicit
// fullscreen fixtures; does not move windows or alter input/desktop state.
bool WallpaperDisplayCoveredNative(const RECT& display);
bool WallpaperDisplayGridCoveredNative(const RECT& display);
bool WallpaperFullscreenWindowNative(const RECT& display,bool foregroundOnly);
// True while a normal external application owns the foreground; desktop and
// recognized Windows shell overlays are deliberately excluded.
bool WallpaperExternalApplicationForegroundNative(HWND activeWindow);
bool WallpaperForegroundApplicationEligible(bool visible,bool iconic,bool sameProcess,bool shellSurface,DWORD exStyle);
}
// Native page projection. Only validated covers and owned imports can reach
// the view; full media URLs and encrypted playback leases stay in the actor.
struct NativeWallpaperItem {
    std::string id;
    std::wstring title;
    std::string thumbnail, heroThumbnail;
    bool video = false, official = false, downloaded = false, favorite = false, missing = false;
    bool inCatalog = false, inLibrary = false;
    std::uint32_t width = 0, height = 0;
    std::uint64_t bytes = 0;
    bool topicOnly = false;
    unsigned panelRank = 0; // one-based position in the current top-bar feed
    std::string createdAt = {};
    unsigned featuredRank = 0;
    std::string category = {};
    // Only a preview worker opens the original. No media handle is kept by a card.
    std::function<lume::platform::windows::wallpaper::StaticImageSource()> openOriginal{};
    std::string originalKey{};
};
struct WallpaperSessionOptions {
    // Required library root; verification callers must supply an isolated fixture root.
    std::string root;
    std::wstring executable;
    bool verification=false;
    HWND verificationParent=nullptr;
    // Supply the restored playback policy before Restore starts any player.
    application_settings::Preferences::PerformanceSettings performanceSettings;
    // Legacy verification compatibility. Runtime policy uses performanceSettings.
    bool balancedMode=false;
    // UI-thread notification after an official download is successfully registered.
    std::function<void(std::string id,std::string sourceUrl)> downloadCompleted;
    // An empty error admits one download. The optional URL belongs only to
    // that transfer, never to the catalog, library or published page state.
    using AdmissionResult = std::function<void(std::string error, std::string memberUrl)>;
    using Authorize = std::function<void(std::string id, std::string sourceUrl, AdmissionResult completed)>;
    Authorize authorizeDownload;
    // Actor-thread memory probe for isolated watchdog tests only. Ignored unless
    // verification and an owned verificationParent are both supplied.
    std::function<std::uint64_t(std::uint64_t display)> verificationPrivateBytes;
    // Isolated playback tests only; ignored outside an owned verification parent.
    std::function<bool(std::uint64_t display)> verificationFullscreen;
    // Isolated playback tests only; ignored without an owned verification parent.
    std::function<bool()> verificationForegroundApplication;
    // Optional per-display foreground policy for multi-monitor playback tests.
    // When absent, the legacy callback applies to every display.
    std::function<bool(std::uint64_t display)> verificationForegroundApplicationOnDisplay;
    // 隔离的冲突策略测试用；没有受控验证父窗口时忽略。
    std::function<bool()> verificationWallpaperLayerOccupied;
    // Scales recovery intervals in isolated tests, never player IPC.
    unsigned verificationRecoveryMilliseconds=0;
    // Explicit isolated diagnostics fixture, ignored without an owned parent.
    std::string verificationResourceHistoryDirectory;
    unsigned verificationResourceHistoryIntervalMilliseconds=60000;
    // Isolated catalog fixtures can pause between the video and image lists.
    std::function<lume::wallpaper::CatalogResult(const std::atomic<bool>&,
        const std::function<void(const lume::wallpaper::CatalogResult&)>&)> verificationCatalogFetch;
    // Isolated cleanup fixtures supply Windows' wallpaper references without changing them.
    std::function<std::optional<std::vector<std::wstring>>()> verificationSystemWallpaperPaths;
    // Opt in to UI-thread ownership transfer instead of catalog/library JSON.
    // Small status and progress notifications continue through Notify.
    std::function<void(std::vector<NativeWallpaperItem>)> nativeItems;
    // Isolated native pages request one collection at a time.
    using NativeCatalogFixture = std::function<wallpaper::CatalogResult(bool images,
        const wallpaper::CatalogCursor& cursor,const std::atomic<bool>& cancel)>;
    NativeCatalogFixture verificationNativeCatalog;
    std::function<wallpaper::CatalogResult(const std::atomic<bool>&)> verificationFeaturedCatalog;
    // Optional, version-bound local index. A miss leaves normal range paging intact.
    std::function<std::vector<wallpaper::CatalogItem>(unsigned,const wallpaper::CatalogCursor&,
        const wallpaper::CatalogCursor&)> nativeTopicIndex;
    std::function<std::vector<wallpaper::CatalogItem>(const wallpaper::CatalogCursor&,
        unsigned tab,unsigned seed,std::size_t count)> nativePanelIndex;
    // Native shell only. A secondary library contributes read-only media;
    // all preferences, caches, imports and new downloads still use root.
    std::function<std::optional<std::string>()> findLegacyLibrary;
    // Absolute directory containing frames.json and Windows sign-in stills.
    // Empty keeps the original <root>/frames convention.
    std::filesystem::path frameRoot{};
};
class WallpaperSession final {
public:
    using Notify=std::function<void(const std::wstring&)>;
    WallpaperSession(HINSTANCE,WallpaperSessionOptions,Notify);
    ~WallpaperSession();
    WallpaperSession(const WallpaperSession&)=delete;
    WallpaperSession& operator=(const WallpaperSession&)=delete;
    bool Restore();
    // Call from a background settings worker, not the UI/actor thread.
    // An actor-confirmed unchanged policy need not wait for restored players.
    // Actual changes stay ordered: queued work expires after 2s, started work
    // waits for bounded IPC/rollback.
    // False guarantees that this request cannot change the mode later.
    void SetGameIdle(bool idle);  // UI thread, transient across all displays
    // Native pages only. Local playback doesn't need to retain the catalog.
    void SetNativePageVisible(bool visible, std::vector<std::string> favorites = {});
    // The actor resolves the selection. The decoder opens the stream on its
    // worker, without putting playback URLs or keys in the gallery snapshot.
    using PreviewStream = std::function<IStream*(const std::atomic<bool>&)>;
    bool PreviewVideo(std::string id, std::function<void(std::wstring,PreviewStream)> play);
    void EnsureNativeCatalog(bool images, bool force = false);
    void EnsureNativeFeatured(bool force = false);
    void LoadMoreNativeCatalog(bool images);
    void SetNativeTopic(unsigned topic);
    void SetNativePanelFeed(unsigned tab, unsigned seed, std::size_t count);
    void SetNativeFavorites(std::vector<std::string> favorites);
    bool SetPerformanceSettings(const application_settings::Preferences::PerformanceSettings& settings);
    bool SetBalancedMode(bool enabled);
    // Accepted for processing; cancelling the file picker submits no command.
    bool HandlePage(const ui::WallpaperPageCommand&,HWND owner=nullptr);
    // Local playback only. A queued playlist change may be skipped by the
    // actor if the file disappeared, a manual apply is pending or playback is paused.
    bool ApplyForPlaylist(const std::string& id,std::uint64_t display,int durationMs);
    // Batch-local path deduplication, at most 32 successful imports, first error retained.
    // Verification permits explicit file imports, but does not enable system playback.
    void HandleDroppedFiles(std::vector<std::wstring> paths);
    std::wstring State()const;
    bool IsOfficialId(std::string_view id)const;
    std::wstring MediaDirectory()const;
    bool HasWork()const;
    void Shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
