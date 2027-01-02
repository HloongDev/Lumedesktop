#pragma once
#include "platform/windows/control_center/battery_status.h"
#include "platform/windows/control_center/network_glyph.h"
#include "platform/windows/control_center/network_status.h"
#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <algorithm>
#include <cmath>

namespace lume::platform::windows::menu_bar_glyphs {
using Icon = control_center::StatusStrip::Icon;

// Width includes the hit area. Leave comparable space between the painted
// edges of adjacent symbols, rather than spacing their centres uniformly.
inline constexpr float WallpaperWidth = 44;
inline constexpr float Width(Icon icon) {
    switch (icon) {
    case Icon::Battery: return 84;
    case Icon::Input: return 46;
    case Icon::Wifi: case Icon::Sound: case Icon::Tray: return 44;
    case Icon::Center: return 44;
    case Icon::Bluetooth: return 38;
    case Icon::Search: return 42;
    case Icon::Focus: case Icon::Display: return 0;
    case Icon::Clock: return 0; // Measured as text.
    }
    return 0;
}

// Align all four panes to physical pixels and leave the cross transparent.
inline void WindowsMark(WidgetCanvas& canvas, float x, float y, std::uint32_t ink, unsigned dpi) {
    const float pixel = 96.f / dpi;
    const float pane = std::round(6.5f / pixel) * pixel;
    const float gap = std::max(1.f, std::round(.8f / pixel)) * pixel;
    for (float dx : {-pane-gap, gap})
        for (float dy : {-pane-gap, gap})
            canvas.Rounded({x+dx,y+dy,pane,pane},0,ink);
}

inline void Widgets(WidgetCanvas& canvas, float x, float y, std::uint32_t ink) {
    canvas.OutlineRounded({x-7.5f,y-7.5f,6,6},1.5f,ink,1.5f);
    canvas.OutlineRounded({x+1.5f,y-7.5f,6,6},1.5f,ink,1.5f);
    canvas.OutlineRounded({x-7.5f,y+1.5f,6,6},1.5f,ink,1.5f);
    canvas.Rounded({x+1.5f,y+1.5f,6,6},1.5f,ink);
}
inline void Wallpaper(WidgetCanvas& canvas, float x, float y, std::uint32_t ink) {
    canvas.OutlineRounded({x-8.4f,y-6.65f,16.8f,13.3f}, 3.1f, ink, 1.5f);
    canvas.Ellipse({x-5.7f,y-4.25f,3.05f,3.05f}, ink);
    canvas.Polygon({x-6.1f,y+3.1f, x-3.2f,y+.1f, x-1.2f,y+2.f, x+2.45f,y-2.6f,
        x+6.1f,y+1.85f, x+6.1f,y+3.55f, x+5.25f,y+4.4f, x-5.25f,y+4.4f,
        x-6.1f,y+3.55f}, ink);
}

inline void Battery(WidgetCanvas& canvas, float x, float y, std::uint32_t ink, std::uint32_t green,
                    const control_center::BatteryStatus& state) {
    // Keep the percentage and symbol in one stable target, even across 9% -> 100%.
    canvas.Text(std::to_wstring(state.percent) + L"%", {x-34,y-10,36,20}, 12.5f, ink, 1,
                WidgetTextWeight::Semibold, WidgetTextAlign::Right);
    x += 18;
    const auto color = state.charging ? green : ink;
    canvas.OutlineRounded({x-11.3f,y-5.1f,20.6f,10.2f},2.8f,color,1.35f,state.charging ? 1.f : .84f);
    canvas.Rounded({x+10.9f,y-1.95f,1.65f,3.9f},.825f,color,.82f);
    if (state.charging) {
        canvas.Polygon({x+1.5f,y-3.7f, x-5.2f,y+.65f, x-1.55f,y+.65f, x-3.5f,y+3.7f,
                        x+3.2f,y-.65f, x-.45f,y-.65f},color,1,.45f);
    } else if (state.plugged) {
        // Power connected but not charging (including a full battery).
        canvas.Rounded({x-7.5f,y-.75f,5,1.5f},.75f,ink);
        canvas.Rounded({x-4.5f,y-3,5.8f,6},2.6f,ink);
        canvas.Rounded({x-.9f,y-3,2.5f,6},.6f,ink);
        for (float dy : {-1.5f,1.5f}) canvas.Rounded({x+1,y+dy-.7f,4.4f,1.4f},.7f,ink);
    } else if (state.percent > 0) {
        const float fill = std::max(1.f,17.6f*state.percent/100);
        canvas.Rounded({x-9.8f,y-3.6f,fill,7.2f},std::min(1.55f,fill*.5f),ink);
    }
}

inline void Status(WidgetCanvas& canvas, Icon icon, float x, float y, std::uint32_t ink,
                   const std::wstring& input, control_center::NetworkLink network) {
    const auto dot = [&](float a, float b, float radius) {
        canvas.Ellipse({x+a-radius,y+b-radius,2*radius,2*radius}, ink);
    };
    const auto stroke = [&](float a, float b, float c, float d, float weight) {
        canvas.Line(x+a,y+b,x+c,y+d,ink,1,weight);
        dot(a,b,weight*.5f);
        dot(c,d,weight*.5f);
    };
    const auto wave = [&](float cx, float cy, float r, float start, float sweep, float weight) {
        canvas.AnnularSector(x+cx,y+cy,r-weight*.5f,r+weight*.5f,start,sweep,ink);
        for (float angle : {start,start+sweep}) {
            const float rad = angle * .01745329252f;
            dot(cx+r*std::sin(rad),cy-r*std::cos(rad),weight*.5f);
        }
    };
    switch (icon) {
    case Icon::Tray:
        for (float sign : {-1.f,1.f}) {
            stroke(sign*6.6f,-3.8f,sign*9.5f,0,1.55f);
            stroke(sign*9.5f,0,sign*6.6f,3.8f,1.55f);
        }
        for (float dx : {-3.8f,0.f,3.8f}) dot(dx,0,1.12f);
        break;
    case Icon::Wifi:
        if (network == control_center::NetworkLink::Ethernet) return control_center::DrawEthernetGlyph(canvas,x,y,ink);
        if (network == control_center::NetworkLink::Offline) return control_center::DrawOfflineGlyph(canvas,x,y,ink);
        for (float r : {12.9f,9.25f,5.6f}) wave(0,7.15f,r,-42,84,1.95f);
        dot(0,5.5f,1.55f);
        break;
    case Icon::Bluetooth:
        stroke(-4.1f,-4.05f,4.05f,3.55f,1.65f);
        stroke(4.05f,3.55f,0,7.4f,1.65f);
        stroke(0,7.4f,0,-7.4f,1.65f);
        stroke(0,-7.4f,4.05f,-3.55f,1.65f);
        stroke(4.05f,-3.55f,-4.1f,4.05f,1.65f);
        break;
    case Icon::Sound:
        canvas.Rounded({x-9,y-2.85f,5.3f,5.7f},1.1f,ink);
        canvas.Polygon({x-5.25f,y-2.7f,x-1.2f,y-6.2f,x-.55f,y-6.2f,x-.55f,y+6.2f,
                        x-1.2f,y+6.2f,x-5.25f,y+2.7f},ink);
        for (float r : {3.3f,6.25f,9.2f}) wave(-.4f,0,r,51,78,1.42f);
        break;
    case Icon::Input:
        canvas.OutlineRounded({x-10.7f,y-6.9f,21.4f,13.8f},3.7f,ink,1.45f);
        canvas.Text(input,{x-10,y-8.25f,20,16},input.size()==1 ? 11.f : input.size()>2 ? 8.f : 9.8f,ink,1,
                    WidgetTextWeight::Semibold,WidgetTextAlign::Center);
        break;
    case Icon::Search:
        canvas.AnnularSector(x-1.4f,y-1.4f,4.5f,6.35f,0,360,ink);
        stroke(2.65f,2.65f,6.8f,6.8f,2.12f);
        break;
    case Icon::Center:
        // Opposite switch positions, with an open track and a filled track.
        canvas.OutlineRounded({x-7.45f,y-6.8f,14.9f,5.5f},2.75f,ink,1.3f);
        dot(-4.7f,-4.05f,1.36f);
        canvas.AnnularSector(x+4.7f,y+4.05f,1.9f,3.4f,0,360,ink);
        canvas.Rounded({x-8.1f,y+.65f,10.9f,6.8f},3.4f,ink);
        canvas.Rounded({x-4.7f,y+.65f,7.55f,6.8f},0,ink);
        for (const float sign : {-1.f,1.f})
            canvas.Rounded({x+2.5f,y+4.05f+sign*2.65f-.75f,2.3f,1.5f},0,ink);
        break;
    case Icon::Focus: case Icon::Display: case Icon::Battery: case Icon::Clock: break;
    }
}
} // namespace lume::platform::windows::menu_bar_glyphs
