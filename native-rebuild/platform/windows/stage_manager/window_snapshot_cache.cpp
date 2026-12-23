#include "platform/windows/stage_manager/window_snapshot_cache.h"
#include "core/stage_manager/stage_manager_model.h"
#include "platform/windows/organizer/organizer_text.h"

#include <commctrl.h>
#include <commoncontrols.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <set>
#include <utility>

namespace lume::platform::windows::stage_manager {
namespace {

constexpr int MaxCaptureWidth = 480;
constexpr int MaxCaptureHeight = 330;
constexpr std::size_t MaxCachedSnapshots = 16;
constexpr std::size_t MaxCachedIcons = 32;
constexpr auto RefreshInterval = std::chrono::milliseconds(1500);

bool IsMostlyBlank(const std::uint32_t* pixels, std::size_t count) noexcept {
    if (!pixels || count == 0) return true;
    const std::size_t stride = std::max<std::size_t>(1, count / 4096);
    for (std::size_t i = 0; i < count; i += stride) {
        if ((pixels[i] & 0x00ffffffu) != 0) return false;
    }
    return true;
}

bool IsWindowsAppsPath(const std::wstring& path) noexcept {
    if (path.empty()) return false;
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](wchar_t ch) { return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch; });
    return lower.find(L"\\windowsapps\\") != std::wstring::npos;
}

bool IsMostlyUnoccluded(HWND hwnd, const RECT& frameRect) noexcept {
    const int fw = frameRect.right - frameRect.left;
    const int fh = frameRect.bottom - frameRect.top;
    if (fw <= 0 || fh <= 0) return false;
    if (hwnd == GetForegroundWindow()) return true;

    const RECT virt{
        GetSystemMetrics(SM_XVIRTUALSCREEN),
        GetSystemMetrics(SM_YVIRTUALSCREEN),
        GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
        GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
    RECT visibleTarget{};
    if (!IntersectRect(&visibleTarget, &frameRect, &virt)) return false;

    const std::int64_t totalArea =
        static_cast<std::int64_t>(visibleTarget.right - visibleTarget.left) *
        static_cast<std::int64_t>(visibleTarget.bottom - visibleTarget.top);
    if (totalArea <= 0) return false;

    const DWORD selfPid = GetCurrentProcessId();
    std::int64_t coveredArea = 0;
    for (HWND above = GetWindow(hwnd, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above)) continue;
        const auto ex = GetWindowLongPtrW(above, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) && (ex & WS_EX_LAYERED)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(above, &pid);
        if (pid == selfPid) continue;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
            continue;
        }
        RECT aboveRect{};
        if (FAILED(DwmGetWindowAttribute(above, DWMWA_EXTENDED_FRAME_BOUNDS, &aboveRect, sizeof(aboveRect)))) {
            if (!GetWindowRect(above, &aboveRect)) continue;
        }
        RECT overlap{};
        if (IntersectRect(&overlap, &visibleTarget, &aboveRect)) {
            coveredArea += static_cast<std::int64_t>(overlap.right - overlap.left) *
                           static_cast<std::int64_t>(overlap.bottom - overlap.top);
            if (coveredArea * 100 >= totalArea * 45) {
                return false;
            }
        }
    }
    return true;
}

std::shared_ptr<const WidgetBitmap> IconToBitmap(HICON icon, int targetSize) {
    if (!icon || targetSize <= 0 || targetSize > 256) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = targetSize;
    bi.bmiHeader.biHeight = -targetSize;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* dibBits = nullptr;
    HDC memDc = CreateCompatibleDC(nullptr);
    HBITMAP dib = CreateDIBSection(memDc, &bi, DIB_RGB_COLORS, &dibBits, nullptr, 0);
    std::shared_ptr<const WidgetBitmap> result;
    if (memDc && dib && dibBits) {
        const HGDIOBJ old = SelectObject(memDc, dib);
        std::memset(dibBits, 0, static_cast<std::size_t>(targetSize) * static_cast<std::size_t>(targetSize) * 4);
        DrawIconEx(memDc, 0, 0, icon, targetSize, targetSize, 0, nullptr, DI_NORMAL);
        SelectObject(memDc, old);

        auto bitmap = std::make_shared<WidgetBitmap>();
        bitmap->width = static_cast<unsigned>(targetSize);
        bitmap->height = static_cast<unsigned>(targetSize);
        bitmap->pixels.resize(static_cast<std::size_t>(targetSize) * static_cast<std::size_t>(targetSize));
        const auto* src = static_cast<const std::uint32_t*>(dibBits);
        bool hasAlpha = false;
        for (std::size_t i = 0; i < bitmap->pixels.size(); ++i) {
            if ((src[i] >> 24) != 0) { hasAlpha = true; break; }
        }
        for (std::size_t i = 0; i < bitmap->pixels.size(); ++i) {
            const std::uint32_t px = src[i];
            const std::uint32_t a = hasAlpha ? ((px >> 24) & 0xffu) : ((px & 0x00ffffffu) ? 255u : 0u);
            const std::uint32_t r = ((px >> 16) & 0xffu) * a / 255u;
            const std::uint32_t g = ((px >> 8) & 0xffu) * a / 255u;
            const std::uint32_t b = (px & 0xffu) * a / 255u;
            bitmap->pixels[i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
        result = std::move(bitmap);
    }
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    return result;
}

std::shared_ptr<const WidgetBitmap> ExtractWindowClassIcon(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return nullptr;
    HICON hicon = nullptr;
    DWORD_PTR iconRes = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 50, &iconRes) && iconRes) {
        hicon = reinterpret_cast<HICON>(iconRes);
    }
    if (!hicon) hicon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!hicon) hicon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    return hicon ? IconToBitmap(hicon, 64) : nullptr;
}

std::shared_ptr<const WidgetBitmap> ExtractHighResIcon(HWND hwnd, const std::wstring& path) {
    // MSIX/WindowsApps executables often return generic placeholder icons via SHGetFileInfoW;
    // prefer the window's own class/runtime icon first for those packages (e.g. Windows Terminal).
    if (IsWindowsAppsPath(path)) {
        if (auto winIcon = ExtractWindowClassIcon(hwnd)) return winIcon;
    }
    // 1. Prefer SHIL_EXTRALARGE (48x48) or SHIL_JUMBO from shell image list.
    if (!path.empty()) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX)) {
            for (const int listId : {SHIL_EXTRALARGE, SHIL_JUMBO}) {
                Microsoft::WRL::ComPtr<IImageList> imageList;
                if (SUCCEEDED(SHGetImageList(listId, IID_PPV_ARGS(&imageList))) && imageList) {
                    HICON icon = nullptr;
                    if (SUCCEEDED(imageList->GetIcon(sfi.iIcon, ILD_TRANSPARENT, &icon)) && icon) {
                        auto bmp = IconToBitmap(icon, 64);
                        DestroyIcon(icon);
                        if (bmp) return bmp;
                    }
                }
            }
        }
        SHFILEINFOW fallback{};
        if (SHGetFileInfoW(path.c_str(), 0, &fallback, sizeof(fallback), SHGFI_ICON | SHGFI_LARGEICON) && fallback.hIcon) {
            auto bmp = IconToBitmap(fallback.hIcon, 64);
            DestroyIcon(fallback.hIcon);
            if (bmp) return bmp;
        }
    }
    // 2. Fallback to window class icon.
    return ExtractWindowClassIcon(hwnd);
}

}  // namespace

WindowSnapshotCache::WindowSnapshotCache(std::function<void()> onUpdated)
    : onUpdated_(std::move(onUpdated)),
      worker_([this] { WorkerLoop(); }) {}

WindowSnapshotCache::~WindowSnapshotCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void WindowSnapshotCache::SetTrackedHandles(std::vector<std::uint64_t> handles) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        tracked_ = std::move(handles);
        dirty_ = true;
        // Prune snapshots of destroyed windows to keep memory bounded.
        for (auto it = snapshots_.begin(); it != snapshots_.end();) {
            const HWND hwnd = reinterpret_cast<HWND>(it->first);
            if (!hwnd || !IsWindow(hwnd)) {
                it = snapshots_.erase(it);
            } else {
                ++it;
            }
        }
    }
    cv_.notify_one();
}

void WindowSnapshotCache::SetPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (paused_ == paused) return;
        paused_ = paused;
        if (!paused_) dirty_ = true;
    }
    cv_.notify_one();
}

void WindowSnapshotCache::CaptureImmediate(std::uint64_t handle) {
    const HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return;
    std::uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        gen = nextGeneration_++;
    }
    auto snap = CaptureWindow(hwnd, gen);
    if (!snap) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshots_.size() >= MaxCachedSnapshots && snapshots_.find(handle) == snapshots_.end()) {
            snapshots_.erase(snapshots_.begin());
        }
        snapshots_[handle] = std::move(snap);
    }
}

std::shared_ptr<const WindowSnapshot> WindowSnapshotCache::GetSnapshot(std::uint64_t handle) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = snapshots_.find(handle);
    return it != snapshots_.end() ? it->second : nullptr;
}

std::shared_ptr<const WidgetBitmap> WindowSnapshotCache::GetAppIcon(std::uint64_t handle, const std::string& executable) {
    const std::string key = executable.empty()
        ? ("hwnd:" + std::to_string(handle))
        : lume::stage_manager::NormalizeExecutableKey(executable);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = icons_.find(key);
        if (it != icons_.end()) return it->second;
    }
    auto icon = ExtractHighResIcon(reinterpret_cast<HWND>(handle), OrganizerWide(executable));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (icons_.size() >= MaxCachedIcons) icons_.clear();
        icons_[key] = icon;
    }
    return icon;
}

void WindowSnapshotCache::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    tracked_.clear();
    snapshots_.clear();
    icons_.clear();
}

void WindowSnapshotCache::WorkerLoop() {
    while (true) {
        std::vector<std::uint64_t> batch;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (paused_) {
                cv_.wait(lock, [this] { return quit_ || !paused_; });
            } else {
                cv_.wait_for(lock, RefreshInterval, [this] { return quit_ || dirty_ || paused_; });
            }
            if (quit_) break;
            if (paused_) continue;
            dirty_ = false;
            batch = tracked_;
        }
        if (batch.empty()) continue;

        bool anyChanged = false;
        for (const auto handle : batch) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (quit_) return;
            }
            const HWND hwnd = reinterpret_cast<HWND>(handle);
            if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) continue;

            std::uint64_t gen = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                gen = nextGeneration_++;
            }
            auto snap = CaptureWindow(hwnd, gen);
            if (!snap) continue;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (snapshots_.size() >= MaxCachedSnapshots && snapshots_.find(handle) == snapshots_.end()) {
                    snapshots_.erase(snapshots_.begin());
                }
                snapshots_[handle] = std::move(snap);
            }
            anyChanged = true;
        }
        if (anyChanged && onUpdated_) {
            onUpdated_();
        }
    }
}

std::shared_ptr<const WindowSnapshot> WindowSnapshotCache::CaptureWindow(HWND hwnd, std::uint64_t generation) {
    RECT winRect{};
    if (!GetWindowRect(hwnd, &winRect)) return nullptr;
    const int srcW = winRect.right - winRect.left;
    const int srcH = winRect.bottom - winRect.top;
    if (srcW < 32 || srcH < 32 || srcW > 8192 || srcH > 8192) return nullptr;

    // Trim invisible Windows 10/11 drop shadow margins using DWMWA_EXTENDED_FRAME_BOUNDS.
    RECT frameRect = winRect;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frameRect, sizeof(frameRect)))) {
        frameRect.left = std::clamp(frameRect.left, winRect.left, winRect.right);
        frameRect.top = std::clamp(frameRect.top, winRect.top, winRect.bottom);
        frameRect.right = std::clamp(frameRect.right, frameRect.left, winRect.right);
        frameRect.bottom = std::clamp(frameRect.bottom, frameRect.top, winRect.bottom);
    }
    const int cropX = frameRect.left - winRect.left;
    const int cropY = frameRect.top - winRect.top;
    const int cropW = std::max(1, static_cast<int>(frameRect.right - frameRect.left));
    const int cropH = std::max(1, static_cast<int>(frameRect.bottom - frameRect.top));

    const float scale = std::min({
        1.0f,
        static_cast<float>(MaxCaptureWidth) / static_cast<float>(cropW),
        static_cast<float>(MaxCaptureHeight) / static_cast<float>(cropH),
    });
    const int dstW = std::max(16, static_cast<int>(std::lround(static_cast<float>(cropW) * scale)));
    const int dstH = std::max(16, static_cast<int>(std::lround(static_cast<float>(cropH) * scale)));

    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return nullptr;

    HDC srcDc = CreateCompatibleDC(screenDc);
    HBITMAP srcBmp = CreateCompatibleBitmap(screenDc, srcW, srcH);
    HDC dstDc = CreateCompatibleDC(screenDc);

    BITMAPINFO dstInfo{};
    dstInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    dstInfo.bmiHeader.biWidth = dstW;
    dstInfo.bmiHeader.biHeight = -dstH;
    dstInfo.bmiHeader.biPlanes = 1;
    dstInfo.bmiHeader.biBitCount = 32;
    dstInfo.bmiHeader.biCompression = BI_RGB;
    void* dstBits = nullptr;
    HBITMAP dstBmp = CreateDIBSection(dstDc, &dstInfo, DIB_RGB_COLORS, &dstBits, nullptr, 0);

    std::shared_ptr<WindowSnapshot> result;
    if (srcDc && srcBmp && dstDc && dstBmp && dstBits) {
        const HGDIOBJ oldSrc = SelectObject(srcDc, srcBmp);
        const HGDIOBJ oldDst = SelectObject(dstDc, dstBmp);

        auto finalizeFromDst = [&]() -> std::shared_ptr<WindowSnapshot> {
            auto snap = std::make_shared<WindowSnapshot>();
            snap->width = static_cast<unsigned>(dstW);
            snap->height = static_cast<unsigned>(dstH);
            snap->generation = generation;
            const std::size_t pixelCount = static_cast<std::size_t>(dstW) * static_cast<std::size_t>(dstH);
            snap->pixels.resize(pixelCount);
            const auto* raw = static_cast<const std::uint32_t*>(dstBits);
            for (std::size_t i = 0; i < pixelCount; ++i) {
                snap->pixels[i] = (raw[i] & 0x00ffffffu) | 0xff000000u;
            }
            return IsMostlyBlank(snap->pixels.data(), pixelCount) ? nullptr : snap;
        };

        SetStretchBltMode(dstDc, HALFTONE);
        SetBrushOrgEx(dstDc, 0, 0, nullptr);

        // Tier 1: Off-screen PrintWindow capture (works even when the window is occluded).
        BOOL captured = PrintWindow(hwnd, srcDc, PW_RENDERFULLCONTENT);
        if (!captured) captured = PrintWindow(hwnd, srcDc, 0);
        if (captured) {
            StretchBlt(dstDc, 0, 0, dstW, dstH, srcDc, cropX, cropY, cropW, cropH, SRCCOPY);
            result = finalizeFromDst();
        }

        // Tier 2: Desktop compositor Screen-DC capture fallback for elevated (Admin) windows
        // where UIPI blocks PrintWindow, and DXGI/DirectComposition consoles (Windows Terminal)
        // when PrintWindow yields a blank frame. Only captures when mostly unoccluded.
        if (!result && IsMostlyUnoccluded(hwnd, frameRect)) {
            std::memset(dstBits, 0, static_cast<std::size_t>(dstW) * static_cast<std::size_t>(dstH) * 4);
            if (StretchBlt(dstDc, 0, 0, dstW, dstH,
                           screenDc, frameRect.left, frameRect.top, cropW, cropH, SRCCOPY)) {
                result = finalizeFromDst();
            }
        }
        SelectObject(srcDc, oldSrc);
        SelectObject(dstDc, oldDst);
    }

    if (dstBmp) DeleteObject(dstBmp);
    if (dstDc) DeleteDC(dstDc);
    if (srcBmp) DeleteObject(srcBmp);
    if (srcDc) DeleteDC(srcDc);
    ReleaseDC(nullptr, screenDc);
    return result;
}

}  // namespace lume::platform::windows::stage_manager
