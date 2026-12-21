#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace lume::platform::windows {
// Standard icon working-set budget used by Dock and Launchpad, and the
// prefetch budget for organizer windows.
inline constexpr std::size_t MaxIconPaths = 256;
// At 1200x720 DIP the organizer has at most 52 columns and 30 intersecting
// rows of 22-DIP icons at 50%, zero spacing, and with names hidden.
inline constexpr std::size_t MaxOrganizerViewportIconPaths = 52 * 32;
unsigned OrganizerIconPixelsForDpi(unsigned dpi);
std::shared_ptr<const WidgetBitmap> ReadOrganizerIcon(const std::wstring&,const std::atomic_bool& cancelled,unsigned pixelSize=64);
// Independent feature resource. Paint only reads immutable pixels; Shell
// extraction runs serially in a disposable process, never the material layer.
// The worker exits after each finite batch; cached pixels need no idle thread.
class OrganizerIconCache final {
public:
    using Loader=std::function<std::shared_ptr<const WidgetBitmap>(const std::wstring&,const std::atomic_bool&,unsigned pixelSize)>;
    using Notify=std::function<void()>;
    // Recent mode retains other tabs' completed icons in a bounded LRU cache.
    // Default mode keeps only wanted paths, as used by the Dock.
    explicit OrganizerIconCache(Loader={},bool keepRecent=false,std::size_t maxWanted=MaxIconPaths);
    ~OrganizerIconCache();
    OrganizerIconCache(const OrganizerIconCache&)=delete;
    OrganizerIconCache& operator=(const OrganizerIconCache&)=delete;
    // Optional persistent binary disk cache (used by Dock so Frame 1 renders
    // crisp app icons immediately without waiting for Shell COM extraction).
    void ConfigureDiskCache(std::filesystem::path file);
    // UI-owner calls are serialized. Notify runs on the worker and may only
    // post a notification; it must not call SetPaths/Stop.
    // A size change refreshes each path once while retaining its old visible
    // bitmap. Completed paths keep only one bitmap, not one per historical DPI.
    // Input order is load priority. Recent mode retains up to the larger of
    // MaxIconPaths and the current request count. Current paths cannot be evicted.
    bool SetPaths(const std::vector<std::wstring>&,Notify,unsigned pixelSize=64);
    // Explicit owner polling: two delayed recovery batches, then stop until
    // the wanted paths/DPI change. Successful icons are never re-extracted.
    bool RetryMissing();
    std::shared_ptr<const WidgetBitmap> Find(const std::wstring&)const;
    std::size_t CachedPaths()const;
    // Stop pending extraction and callbacks while keeping the bounded completed
    // bitmap cache for a quick feature off/on cycle. Stop still releases it all.
    void Suspend();
    void Stop();
    static unsigned ActiveWorkers();
private:
    struct Impl;std::unique_ptr<Impl> impl_;
};
}
