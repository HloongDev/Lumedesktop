#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows::stage_manager {

struct WindowSnapshot {
    unsigned width = 0;
    unsigned height = 0;
    std::uint64_t generation = 0;
    std::vector<std::uint32_t> pixels;  // Premultiplied BGRA (top-down)
};

// Captures live window contents on a dedicated worker thread using PrintWindow
// (PW_RENDERFULLCONTENT) and retains the latest valid frame even after a window
// is minimized into the Stage Manager strip. Also extracts high-resolution app icons.
class WindowSnapshotCache final {
public:
    explicit WindowSnapshotCache(std::function<void()> onUpdated);
    ~WindowSnapshotCache();
    WindowSnapshotCache(const WindowSnapshotCache&) = delete;
    WindowSnapshotCache& operator=(const WindowSnapshotCache&) = delete;

    // Updates the set of window handles that should be kept fresh in the background.
    void SetTrackedHandles(std::vector<std::uint64_t> handles);

    // Pauses background GDI polling while the strip is auto-hidden (0 GDI bitmaps allocated).
    void SetPaused(bool paused);

    // Captures a window synchronously right now (e.g. immediately before minimizing
    // an active window so its thumbnail in the strip stays sharp and up-to-date).
    void CaptureImmediate(std::uint64_t handle);

    // Returns the latest cached snapshot for handle, or nullptr if none captured yet.
    std::shared_ptr<const WindowSnapshot> GetSnapshot(std::uint64_t handle) const;

    // Returns a high-resolution premultiplied BGRA app icon (48px+ when available).
    std::shared_ptr<const WidgetBitmap> GetAppIcon(std::uint64_t handle, const std::string& executable);

    void Clear();

private:
    void WorkerLoop();
    static std::shared_ptr<const WindowSnapshot> CaptureWindow(HWND hwnd, std::uint64_t generation);

    std::function<void()> onUpdated_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<std::uint64_t> tracked_;
    std::map<std::uint64_t, std::shared_ptr<const WindowSnapshot>> snapshots_;
    std::map<std::string, std::shared_ptr<const WidgetBitmap>> icons_;
    std::uint64_t nextGeneration_ = 1;
    bool quit_ = false;
    bool dirty_ = false;
    bool paused_ = false;
    std::thread worker_;
};

}  // namespace lume::platform::windows::stage_manager
