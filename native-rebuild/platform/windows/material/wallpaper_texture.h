#pragma once
#include "wallpaper_pixels.h"
#include "wallpaper_layer.h"
#include "desktop-window.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

namespace lume_glass {
// One cache per Graphics device. Retain only the last two player snapshots
// between short-lived popovers; the final graphics lease releases both.
class WallpaperCache {
    struct Still {
        RECT monitor;
        std::wstring path;
        bool cover;
        DWORD fadeMs;
        std::chrono::steady_clock::time_point published = std::chrono::steady_clock::now();
        std::atomic<bool> retired{false};
        Still(RECT bounds, const wchar_t* file, bool fill, DWORD fade)
            : monitor(bounds), path(file), cover(fill), fadeMs(fade) {}
    };
    inline static std::mutex sourcesMutex_;
    inline static std::vector<std::shared_ptr<Still>> sources_;
    inline static std::atomic<ULONGLONG> systemRevision_{0}, refreshAt_{0};
    inline static std::atomic<ULONGLONG> layerRevision_{0}, checkLayersAt_{0};

    static ULONGLONG SystemRevision() {
        auto due = refreshAt_.load();
        if (due && GetTickCount64() >= due && refreshAt_.compare_exchange_strong(due, 0))
            ++systemRevision_;
        return systemRevision_.load();
    }
    static ULONGLONG LayerRevision() {
        auto due = checkLayersAt_.load();
        if (due && GetTickCount64() >= due && checkLayersAt_.compare_exchange_strong(due, 0))
            ++layerRevision_;
        return layerRevision_.load();
    }

public:
    struct Frame {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        float FadeProgress() const {
            if (!still || !still->fadeMs) return 1.f;
            const auto elapsed = std::chrono::steady_clock::now() - still->published;
            return (std::min)(1.f, std::chrono::duration<float, std::milli>(elapsed).count() / still->fadeMs);
        }

    private:
        friend class WallpaperCache;
        std::once_flag load;
        const WallpaperCache* cache = nullptr;
        ID3D11Device* device = nullptr; // Identity only; the view retains its device.
        RECT monitor{}, desktop{};
        ULONGLONG generation = 0;
        bool external = false;
        WallpaperLayer layer{};
        RECT playerBounds{};
        std::atomic<ULONGLONG> checkedLayers{0};
        std::atomic<bool> superseded{false};
        std::atomic<ULONGLONG> retryAt{0};
        bool retried = false;
        std::shared_ptr<Still> still;
    };

    static void Invalidate() {
        // Let Explorer finish the last change in a burst, not just the first.
        // The existing render wait handles the deadline without a new timer.
        refreshAt_ = GetTickCount64() + 150;
    }
    static void LayersChanged() {
        ULONGLONG idle = 0;
        checkLayersAt_.compare_exchange_strong(idle, GetTickCount64() + 150);
    }

    static bool SetWallpaper(const RECT* monitor, const wchar_t* path, bool cover, DWORD fadeMs = 0) {
        std::lock_guard<std::mutex> lock(sourcesMutex_);
        bool removed = false;
        for (auto it = sources_.begin(); it != sources_.end();) {
            const auto& source = *it;
            if (monitor && !EqualRect(&source->monitor, monitor)) { ++it; continue; }
            if (path && source->path == path && source->cover == cover) return false;
            source->retired = true;
            removed = true;
            it = sources_.erase(it);
        }
        if (path) sources_.push_back(std::make_shared<Still>(*monitor, path, cover, fadeMs));
        // Glass may have first attached after playback started, with a
        // Windows texture and no registered still. Refresh that case on stop too.
        if (!removed) ++systemRevision_;
        return true;
    }

    template<class IconHost>
    bool Current(const std::shared_ptr<Frame>& frame, RECT monitor, RECT desktop, bool external,
                 IconHost findHost) const {
        if (!frame || !frame->view || frame->cache != this ||
            !EqualRect(&frame->monitor, &monitor) || !EqualRect(&frame->desktop, &desktop)) return false;
        if (frame->still) return !frame->still->retired.load();
        if (frame->external != external || frame->generation != SystemRevision()) return false;
        const auto retry = frame->retryAt.load();
        if (retry && GetTickCount64() >= retry) return false;
        if (external) {
            const auto revision = LayerRevision();
            if (frame->checkedLayers != revision || (frame->layer.player && !IsWindowVisible(frame->layer.player))) {
                const auto now = FindWallpaperLayer(findHost(), monitor);
                RECT bounds{};
                if (now.host != frame->layer.host || now.player != frame->layer.player ||
                    !EqualRect(&now.bounds, &frame->layer.bounds) ||
                    (now && (!GetWindowRect(now.player, &bounds) || !EqualRect(&bounds, &frame->playerBounds)))) {
                    frame->superseded = true;
                    return false;
                }
                frame->checkedLayers = revision;
            }
        }
        return !frame->superseded;
    }

    // Call without the immediate-context lock. Publish the pending frame
    // first so concurrent requests share one decode, even before upload.
    template<class Snapshot>
    std::shared_ptr<Frame> Acquire(ID3D11Device* device, RECT monitor, RECT desktop,
                                   bool external, Snapshot&& snapshot) {
        if (!device || IsRectEmpty(&monitor)) return {};
        std::shared_ptr<Frame> frame;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            std::lock_guard<std::mutex> sourcesLock(sourcesMutex_);
            const auto revision = SystemRevision();
            std::shared_ptr<Still> still;
            bool retried = false;
            for (const auto& source : sources_)
                if (EqualRect(&source->monitor, &monitor)) { still = source; break; }
            for (auto& recent : recent_) {
                if (recent && (recent->superseded || recent->generation != revision ||
                               (still && EqualRect(&recent->monitor, &monitor))))
                    recent.reset();
            }
            for (auto it = frames_.begin(); it != frames_.end();) {
                auto candidate = it->lock();
                if (!candidate || candidate->superseded ||
                    (candidate->still ? candidate->still->retired.load() : candidate->generation != revision)) {
                    it = frames_.erase(it);
                    continue;
                }
                if (candidate->still == still && (still || candidate->external == external) &&
                    candidate->device == device && EqualRect(&candidate->monitor, &monitor) &&
                    EqualRect(&candidate->desktop, &desktop)) {
                    const auto retry = candidate->retryAt.load();
                    if (retry && GetTickCount64() >= retry) {
                        retried = true;
                        it = frames_.erase(it);
                        continue;
                    }
                    frame = std::move(candidate);
                }
                ++it;
            }
            if (!frame) {
                frame = std::make_shared<Frame>();
                frame->cache = this;
                frame->device = device;
                frame->monitor = monitor;
                frame->desktop = desktop;
                frame->generation = revision;
                frame->external = external;
                frame->retried = retried;
                frame->still = std::move(still);
                frames_.push_back(frame);
            }
        }
        // Other monitors can load in parallel. No CPU bitmap survives this call.
        std::call_once(frame->load, [&] {
            const auto& source = frame->still;
            if (!source && external) {
                bool pending = false;
                frame->checkedLayers = LayerRevision();
                frame->view = snapshot(frame->layer, pending);
                if (frame->layer) GetWindowRect(frame->layer.player, &frame->playerBounds);
                if (frame->view) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (frame->generation == SystemRevision()) {
                        recent_[1] = std::move(recent_[0]);
                        recent_[0] = frame;
                    }
                    return;
                }
                // Allow one late frame while a newly shown player starts.
                // Permission/service failures and liquid fallback never poll.
                if (pending && !frame->retried) frame->retryAt = GetTickCount64() + 1500;
            }
            const auto pixels = source ? LoadWallpaperPixels(monitor, desktop, source->path, source->cover)
                                       : LoadWallpaperPixels(monitor, desktop);
            if (pixels.bgra.empty()) return;
            D3D11_TEXTURE2D_DESC description{};
            description.Width = pixels.width;
            description.Height = pixels.height;
            description.MipLevels = description.ArraySize = description.SampleDesc.Count = 1;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            description.Usage = D3D11_USAGE_IMMUTABLE;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data{pixels.bgra.data(), pixels.width * 4u, 0};
            Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
            if (SUCCEEDED(device->CreateTexture2D(&description, &data, &texture)))
                device->CreateShaderResourceView(texture.Get(), nullptr, frame->view.GetAddressOf());
        });
        return frame->view ? frame : nullptr;
    }

private:
    std::mutex mutex_;
    std::shared_ptr<Frame> recent_[2];
    std::vector<std::weak_ptr<Frame>> frames_;
};
} // namespace lume_glass
