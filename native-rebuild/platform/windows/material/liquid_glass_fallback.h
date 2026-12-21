#pragma once

#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <algorithm>
#include <cstdint>

namespace lume::platform::windows {

// Optical Liquid Glass fallback for Windows 10 / pre-25H2 Windows 11 systems
// where real refractive DWM/capture glass is unavailable:
// Combines wallpaper-blurred acrylic base with specular top sheen, subtle
// bottom ambient bounce, and bright Fresnel edge highlights.
inline void DrawLiquidGlassFallback(WidgetCanvas& canvas, HWND window, std::uint32_t scope,
                                    WidgetRect bounds, float radius, bool dark = true,
                                    const POINT* screenOrigin = nullptr, unsigned dpi = 0) {
    if (bounds.width <= 2.f || bounds.height <= 2.f) return;
    const float r = std::min(radius, std::min(bounds.width, bounds.height) * 0.49f);

    // 1. Blurred acrylic backdrop (falls back to translucent tinted base if no wallpaper atlas).
    PaintAcrylic(canvas, window, scope, bounds, r, screenOrigin, 0, dpi);

    // 2. Subtle optical glass tint veil.
    canvas.Rounded(bounds, r, dark ? 0x161b24u : 0xf4f8ffu, dark ? 0.34f : 0.42f);

    // 3. Top curved specular sheen band (simulates thick glass upper refraction).
    const float sheenH = std::max(8.f, bounds.height * 0.24f);
    canvas.Rounded({bounds.x + 1.f, bounds.y + 1.f, bounds.width - 2.f, sheenH},
                   std::max(1.f, r - 1.f), 0xffffffu, dark ? 0.08f : 0.22f);

    // 4. Subtle bottom ambient bounce light.
    const float botH = std::max(6.f, bounds.height * 0.14f);
    canvas.Rounded({bounds.x + 2.f, bounds.y + bounds.height - botH - 1.f, bounds.width - 4.f, botH},
                   std::max(1.f, r - 2.f), 0xc8e4ffu, dark ? 0.045f : 0.12f);

    // 5. Crisp Fresnel glass rim highlight + bright top specular edge line.
    canvas.Rounded(bounds, r, 0xffffffu, dark ? 0.14f : 0.34f);
    canvas.Rounded({bounds.x + 1.f, bounds.y + 1.f, bounds.width - 2.f, bounds.height - 2.f},
                   std::max(1.f, r - 1.f), dark ? 0x161b24u : 0xf4f8ffu, dark ? 0.24f : 0.20f);
    if (bounds.width > r * 2.2f + 12.f) {
        const float topY = bounds.y + 1.f;
        canvas.Line(bounds.x + r * 0.75f, topY, bounds.x + bounds.width - r * 0.75f, topY,
                    0xffffffu, dark ? 0.44f : 0.78f, 1.f);
    }
}

}  // namespace lume::platform::windows
