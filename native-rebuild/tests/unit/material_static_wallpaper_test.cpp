#include "platform/windows/wallpaper/static_backdrop.h"
#include "platform/windows/wallpaper/static_image_bounds.h"
#include <cstdlib>
#include <iostream>

namespace wallpaper = lume::platform::windows::wallpaper;
namespace {
void Expect(bool ok, const char* message) {
    if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
struct Sample {
    unsigned visits = 0;
    std::uint64_t generation = 0;
    std::uint32_t first = 0;
    RECT bounds{};
};
void __cdecl Read(void* context, const LumeMaterialWallpaper* source) {
    auto& sample = *static_cast<Sample*>(context);
    ++sample.visits;
    sample.generation = source->generation;
    sample.bounds = wallpaper::FittedImageBounds(*source, {-1920, 70, 0, 1150});
    // A concurrent replacement or close must not invalidate these pixels.
    wallpaper::StaticBackdrops::Remove(source->host);
    sample.first = source->pixels[0];
}
}

int main() {
    auto image = std::make_shared<wallpaper::StaticImage>();
    image->canvasWidth = image->width = 4;
    image->canvasHeight = 4;
    image->height = 2;
    image->pixels.resize(8, 0xff123456);
    auto host = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(123));
    wallpaper::StaticBackdrops::Publish(host, image);
    Sample sample;
    wallpaper::StaticBackdrops::Visit(&sample, Read);
    Expect(sample.visits == 1 && sample.first == 0xff123456, "read fitted pixels without WGC");
    Expect(sample.bounds.left == -1920 && sample.bounds.right == 0 &&
           sample.bounds.top == 340 && sample.bounds.bottom == 880,
           "contain margins and negative monitor coordinates match the wallpaper host");
    wallpaper::StaticBackdrops::Visit(&sample, Read);
    Expect(sample.visits == 1, "closed host is no longer a source");
    const auto tiny = wallpaper::FittedImageBounds(*image, {1, 2, 2, 3});
    Expect(tiny.right == 2 && tiny.bottom == 3, "a tiny host draws at least one pixel");
    const auto before = sample.generation;
    image->pixels[0] = 0xffabcdef;
    image->canvasHeight = 2;
    wallpaper::StaticBackdrops::Publish(host, image);
    wallpaper::StaticBackdrops::Visit(&sample, Read);
    Expect(sample.generation != before && sample.first == 0xffabcdef &&
           sample.bounds.top == 70 && sample.bounds.bottom == 1150, "refit invalidates the texture for the same HWND");
    wallpaper::StaticBackdrops::Publish(host, image);
    image.reset();
    wallpaper::StaticBackdrops::Visit(&sample, Read);
    Expect(sample.visits == 2, "registry never extends the player lifetime");
    std::cout << "PASS static wallpaper backdrop lifetime, refit and placement\n";
}
