#pragma once
#include "static_image.h"
#include "../material/static_wallpaper_api.h"
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace lume::platform::windows::wallpaper {

// Shell-side snapshots. A renderer must never dereference a wallpaper HWND's
// GWLP_USERDATA: the owning thread may be replacing or destroying its bitmap.
class StaticBackdrops {
    struct Entry {
        std::weak_ptr<const StaticImage> image;
        std::uint64_t generation;
    };
    using Images = std::unordered_map<HWND, Entry>;
    std::mutex mutex_;
    std::shared_ptr<const Images> images_;
    std::uint64_t generation_ = 0;

    static StaticBackdrops& Registry() {
        // Material retirement can finish after the last widget detaches.
        static auto* registry = new StaticBackdrops;
        return *registry;
    }
public:
    static void Publish(HWND host, const std::shared_ptr<const StaticImage>& image) noexcept {
        try {
            auto& registry = Registry();
            std::lock_guard lock(registry.mutex_);
            // A wallpaper changes rarely. Copy here to keep the render path
            // allocation-free and to release the lock before visiting pixels.
            auto next = registry.images_ ? std::make_shared<Images>(*registry.images_) : std::make_shared<Images>();
            (*next)[host] = {image, ++registry.generation_};
            registry.images_ = std::move(next);
        } catch (...) {} // The native wallpaper still works without a snapshot.
    }

    static void Remove(HWND host) noexcept {
        try {
            auto& registry = Registry();
            std::lock_guard lock(registry.mutex_);
            if (!registry.images_ || !registry.images_->count(host)) return;
            if (registry.images_->size() == 1) {
                registry.images_.reset();
                return;
            }
            auto next = std::make_shared<Images>(*registry.images_);
            next->erase(host);
            registry.images_ = std::move(next);
        } catch (...) {} // Entries also expire when the owning player closes.
    }

    static void __cdecl Visit(void* context, LumeMaterialWallpaperSink sink) noexcept {
        try {
            auto& registry = Registry();
            std::shared_ptr<const Images> snapshot;
            {
                std::lock_guard lock(registry.mutex_);
                snapshot = registry.images_;
            }
            if (!snapshot || !sink) return;
            for (const auto& [host, entry] : *snapshot) {
                auto image = entry.image.lock();
                if (!image || !image->width || !image->height ||
                    image->pixels.size() != static_cast<std::uint64_t>(image->width) * image->height) continue;
                const LumeMaterialWallpaper source{host, entry.generation, image->width, image->height,
                    image->canvasWidth, image->canvasHeight, image->pixels.data()};
                sink(context, &source);
            }
        } catch (...) {} // An optional backdrop cannot unwind across the DLL boundary.
    }
};
} // namespace lume::platform::windows::wallpaper
