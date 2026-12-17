#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace lume::platform::windows::wallpaper {

// Both the GDI host and the glass renderer use the same fitted bitmap.
// During a resize the host may be showing it at a different canvas size.
template<class Image>
RECT FittedImageBounds(const Image& image, RECT bounds) noexcept {
    const auto width = static_cast<std::int64_t>(bounds.right) - bounds.left;
    const auto height = static_cast<std::int64_t>(bounds.bottom) - bounds.top;
    if (width <= 0 || height <= 0 || !image.width || !image.height ||
        image.canvasWidth <= 0 || image.canvasHeight <= 0 ||
        image.width > static_cast<unsigned>(image.canvasWidth) ||
        image.height > static_cast<unsigned>(image.canvasHeight)) return {};
    const auto w = (std::max)(std::int64_t{1}, width * image.width / image.canvasWidth);
    const auto h = (std::max)(std::int64_t{1}, height * image.height / image.canvasHeight);
    const auto x = bounds.left + (width - w) / 2;
    const auto y = bounds.top + (height - h) / 2;
    return {static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + w), static_cast<LONG>(y + h)};
}
} // namespace lume::platform::windows::wallpaper
