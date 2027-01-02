#pragma once
#include "platform/windows/control_center/network_glyph.h"
#include "platform/windows/control_center/network_status.h"
#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/widget_ui/widget_canvas.h"
namespace lume::platform::windows::control_center {
inline void DrawStatusGlyph(WidgetCanvas& canvas,StatusStrip::Icon icon,float x,float height,
    std::uint32_t ink,std::uint32_t paper,int battery,const std::wstring& input,NetworkLink network) {
    using Icon=StatusStrip::Icon;

        const float y = height / 2.f;
        auto line = [&](float a, float b, float c, float d) {
            canvas.Line(x+a, y+b, x+c, y+d, ink, 1, 1.6f);
        };
        switch (icon) {
        case Icon::Tray:
            for (float dx : {-5.f, 0.f}) { line(dx,-4,dx+4,0); line(dx+4,0,dx,4); }
            break;
        case Icon::Focus:
            canvas.Ellipse({x-7,y-7,14,14}, ink);
            canvas.Ellipse({x-3,y-10,13,13}, paper);
            break;
        case Icon::Wifi:
            if (network == NetworkLink::Ethernet) return DrawEthernetGlyph(canvas,x,y,ink);
            if (network == NetworkLink::Offline) return DrawOfflineGlyph(canvas,x,y,ink);
            for (float r : {6.f,10.f,14.f})
                canvas.AnnularSector(x,y+8,r-2.15f,r,-44,88,ink);
            canvas.Ellipse({x-1.5f,y+4,3,3},ink);
            break;
        case Icon::Bluetooth:
            line(-4,-4,4,3); line(4,3,0,7); line(0,7,0,-7); line(0,-7,4,-3); line(4,-3,-4,4);
            break;
        case Icon::Sound:
            canvas.Polygon({x-8,y-2,x-5,y-2,x-1,y-6,x-1,y+6,x-5,y+2,x-8,y+2}, ink,1,.6f);
            for (float r : {5.f,8.f}) canvas.AnnularSector(x-1,y,r-1.5f,r,45,90,ink);
            break;
        case Icon::Battery:
            canvas.Rounded({x-10,y-5,19,10},2.5f,ink);
            canvas.Rounded({x-8.7f,y-3.7f,16.4f,7.4f},1.6f,paper);
            if (battery > 0) canvas.Rounded({x-8,y-3,15.f*battery/100,6},1,ink);
            line(11,-1,11,1);
            break;
        case Icon::Input:
            canvas.Rounded({x-11,y-7,22,14},3.5f,ink);
            canvas.Text(input,{x-11,0,22,height},input.size()>2 ? 8.f : 10.f,paper,1,true,WidgetTextAlign::Center);
            break;
        case Icon::Search:
            canvas.AnnularSector(x-1.5f,y-1.5f,4.4f,6,0,360,ink);
            line(2.5f,2.5f,7,7);
            break;
        case Icon::Center:
            for (float dy : {-4.f, 3.5f}) {
                canvas.Rounded({x-7.5f,y+dy-2.8f,15,5.6f},2.8f,ink);
                canvas.Ellipse({x+(dy<0?-6.4f:2.7f),y+dy-1.9f,3.8f,3.8f},paper);
            }
            break;
        case Icon::Display:
            canvas.Rounded({x-8,y-6,16,11},2,ink);
            canvas.Rounded({x-6.5f,y-4.5f,13,8},.8f,paper);
            line(0,5,0,8); line(-4,8,4,8);
            break;
        case Icon::Clock: break;
        }

}
}
