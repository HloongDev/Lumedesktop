#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"

namespace lume::platform::windows::control_center {
inline void DrawEthernetGlyph(WidgetCanvas& canvas, float x, float y, std::uint32_t ink) {
    // Open the monitor outline around the RJ45 plug so it remains
    // transparent against both wallpaper and high-contrast backgrounds.
    canvas.Rounded({x-9.5f,y-7.5f,17,1.6f},.8f,ink);
    canvas.Rounded({x-9.5f,y-7.5f,1.6f,12},.8f,ink);
    canvas.Rounded({x+5.9f,y-7.5f,1.6f,5},.8f,ink);
    canvas.Rounded({x-9.5f,y+2.9f,10.5f,1.6f},.8f,ink);
    canvas.Rounded({x-3.5f,y+3,1.6f,4.5f},.8f,ink);
    canvas.Rounded({x-6.5f,y+6,7.5f,1.6f},.8f,ink);
    canvas.OutlineRounded({x+3.2f,y+.1f,5.8f,4.6f},.9f,ink,1.5f);
    for (float dx : {4.f,6.8f}) canvas.Rounded({x+dx,y-1.8f,1.4f,3.5f},.65f,ink);
    canvas.Rounded({x+5.3f,y+4,1.6f,4},.8f,ink);
}

inline void DrawOfflineGlyph(WidgetCanvas& canvas, float x, float y, std::uint32_t ink) {
    canvas.AnnularSector(x,y,6.6f,8,0,360,ink);
    canvas.OutlineRounded({x-3,y-7.1f,6,14.2f},3,ink,1.25f);
    canvas.Rounded({x-7,y-.65f,14,1.3f},.65f,ink);
}
} // namespace lume::platform::windows::control_center
