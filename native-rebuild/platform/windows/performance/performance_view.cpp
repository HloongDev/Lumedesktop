#include "platform/windows/performance/performance_view.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
namespace lume::platform::windows {
namespace {
std::wstring Fixed(double value,unsigned digits){
    std::wostringstream out;out.imbue(std::locale::classic());out<<std::fixed<<std::setprecision(digits)<<value;return out.str();
}
}
std::wstring PerformancePercent(std::optional<double> value){
    return value&&std::isfinite(*value)?std::to_wstring(static_cast<int>(std::round(std::clamp(*value,0.,100.))))+L"%":L"--";
}
std::wstring PerformanceSpeed(std::optional<double> value){
    if(!value||!std::isfinite(*value))return L"--";
    auto amount=std::max(0.,*value);unsigned unit=0;
    while(amount>=1024&&unit<3){amount/=1024;++unit;}
    const wchar_t* units[]={L"B/s",L"KB/s",L"MB/s",L"GB/s"};
    return Fixed(amount,amount<10&&unit?1:0)+L" "+units[unit];
}
std::wstring PerformanceMemory(const performance::Snapshot& s){
    if(!s.totalMemory)return L"--";
    constexpr double gib=1024.*1024*1024;
    return Fixed(s.usedMemory/gib,1)+L" / "+Fixed(s.totalMemory/gib,1)+L" GB";
}
namespace {
// Three ring gauges (CPU, memory, GPU) with the network rates on a line below.
// Laid out on the 400x190 strip and enlarged, centred, on a bigger window.
void DrawGauges(WidgetCanvas& c,float width,float height,const performance::Snapshot& s,const PerformanceLook& look,float alpha){
    const float k=std::clamp(std::min(width/320,height/152),.45f,3.f);
    const float left=(width-320*k)/2,top=(height-152*k)/2;
    const auto rgb=static_cast<std::uint32_t>(look.color);
    const float ink=alpha*static_cast<float>(look.alpha)/255;
    const float radius=36*k,stroke=5*k,inner=radius-stroke,middle=radius-stroke/2;
    const auto gauge=[&](int index,const wchar_t* label,std::optional<double> value,const std::wstring& caption){
        const float cx=left+(58+index*102)*k,cy=top+56*k;
        // The ring opens at the bottom: from half past seven round to half past four.
        constexpr float start=225,sweep=270,pi=3.14159265358979323846f;
        const auto cap=[&](float degrees,float opacity){
            const float angle=degrees*pi/180;
            c.Ellipse({cx+std::sin(angle)*middle-stroke/2,cy-std::cos(angle)*middle-stroke/2,stroke,stroke},rgb,opacity);
        };
        c.AnnularSector(cx,cy,inner,radius,start,sweep,rgb,.18f*ink);
        const bool valid=value&&std::isfinite(*value);
        const float part=valid?static_cast<float>(std::clamp(*value,0.,100.))/100:0;
        if(part>.004f){
            c.AnnularSector(cx,cy,inner,radius,start,sweep*part,rgb,ink);
            cap(start,ink);cap(start+sweep*part,ink);
        }
        c.Text(PerformancePercent(value),{cx-radius,cy-13*k,2*radius,22*k},17*k,0xffffff,alpha,true,WidgetTextAlign::Center);
        c.Text(label,{cx-radius,cy+9*k,2*radius,13*k},9.5f*k,0xffffff,.86f*alpha,true,WidgetTextAlign::Center);
        if(!caption.empty())c.Text(caption,{cx-50*k,cy+radius+3*k,100*k,13*k},9*k,0xffffff,.62f*alpha,false,WidgetTextAlign::Center);
    };
    gauge(0,L"CPU",s.cpu,L"");
    gauge(1,L"内存",s.memory,PerformanceMemory(s));
    gauge(2,L"GPU",s.gpu,L"");
    c.Text(L"↓ "+PerformanceSpeed(s.download)+L"    ↑ "+PerformanceSpeed(s.upload),{left+16*k,top+125*k,288*k,15*k},10.5f*k,0xffffff,.82f*alpha,
        false,WidgetTextAlign::Center);
}
// 样式三: three concentric rings that fill clockwise from the top, and the
// readings in a column below. Laid out on a 152 square, enlarged and centred
// on a bigger window. Everything is in the chosen colour.
void DrawRings(WidgetCanvas& c,float width,float height,const performance::Snapshot& s,const PerformanceLook& look,float alpha){
    const float k=std::clamp(std::min(width,height)/152,.5f,4.f);
    const float left=(width-152*k)/2,top=(height-152*k)/2;
    const auto rgb=static_cast<std::uint32_t>(look.color);
    const float ink=alpha*static_cast<float>(look.alpha)/255;
    const float cx=left+76*k,cy=top+50*k,stroke=6.5f*k;
    constexpr float pi=3.14159265358979323846f;
    const auto ring=[&](int index,std::optional<double> value){
        const float outer=(38-index*9.5f)*k,inner=outer-stroke,middle=outer-stroke/2;
        c.AnnularSector(cx,cy,inner,outer,0,360,rgb,.16f*ink);
        if(!value||!std::isfinite(*value))return;
        const float part=static_cast<float>(std::clamp(*value,0.,100.))/100;
        if(part<=.004f)return;
        const auto cap=[&](float degrees){
            const float angle=degrees*pi/180;
            c.Ellipse({cx+std::sin(angle)*middle-stroke/2,cy-std::cos(angle)*middle-stroke/2,stroke,stroke},rgb,ink);
        };
        c.AnnularSector(cx,cy,inner,outer,0,360*part,rgb,ink);
        if(part<.996f){cap(0);cap(360*part);}
    };
    const auto row=[&](int index,const wchar_t* label,std::optional<double> value){
        const float y=top+(97+index*15.5f)*k;
        c.Text(PerformancePercent(value),{left+18*k,y,40*k,15*k},11.5f*k,rgb,ink,true,WidgetTextAlign::Right);
        c.Text(label,{left+68*k,y+1.5f*k,70*k,13*k},9.5f*k,rgb,.72f*ink);
    };
    ring(0,s.cpu);ring(1,s.memory);ring(2,s.gpu);
    row(0,L"CPU",s.cpu);row(1,L"内存",s.memory);row(2,L"GPU",s.gpu);
}
}
void DrawPerformance(WidgetCanvas& c,float width,float height,const std::optional<performance::Snapshot>& snapshot,bool failed,float alpha,
                     const PerformanceLook& look){
    if(alpha<=.01f)return;
    const auto s=snapshot.value_or(performance::Snapshot{});
    if(look.style==2){DrawGauges(c,width,height,s,look,alpha);return;}
    if(look.style==3){DrawRings(c,width,height,s,look,alpha);return;}
    if(height<196){
        // The 400x190 strip every rectangular widget starts with: the same four
        // readings in two rows, each a label, its value, a meter and a caption.
        const float pad=18,gap=22,column=(width-2*pad-gap)/2,top=13,title=18,rowGap=8;
        const float first=top+title+7,row=(height-first-12-rowGap)/2;
        c.Text(L"性能",{pad,top,column,title},12,0xffffff,alpha,true);
        c.Text(failed?L"暂不可用":snapshot?L"实时":L"采样中",{width-pad-84,top,84,title},10,0xffffff,.64f*alpha,false,WidgetTextAlign::Right);
        const float statusWidth=failed?40.f:snapshot?20.f:30.f;
        c.Rounded({width-pad-statusWidth-9,top+7,4,4},2,failed?0xffb875:0x79e6b3,alpha);
        const auto metric=[&](const wchar_t* label,std::optional<double> value,const std::wstring& detail,float x,float y,std::uint32_t color){
            y+=std::max(0.f,(row-42)/2);
            c.Text(label,{x,y+4,column,15},11,0xffffff,.82f*alpha);
            c.Text(PerformancePercent(value),{x,y,column,20},17,0xffffff,alpha,true,WidgetTextAlign::Right);
            const bool valid=value&&std::isfinite(*value);
            c.Rounded({x,y+24,column,4},2,0xffffff,(valid?.16f:.064f)*alpha);
            if(valid)c.Rounded({x,y+24,column*static_cast<float>(std::clamp(*value,0.,100.))/100,4},2,color,alpha);
            c.Text(detail,{x,y+31,column,11},9,0xffffff,.65f*alpha);
        };
        const float x2=pad+column+gap,y2=first+row+rowGap;
        metric(L"CPU",s.cpu,L"处理器使用率",pad,first,0x58b3ff);
        metric(L"GPU",s.gpu,L"显卡使用率",x2,first,0xffb488);
        metric(L"内存",s.memory,PerformanceMemory(s),pad,y2,0x79e6b3);
        const float networkY=y2+std::max(0.f,(row-42)/2);
        constexpr auto weight=static_cast<WidgetTextWeight>(550);
        c.Text(L"网络",{x2,networkY,column,14},11,0xffffff,.82f*alpha);
        c.Text(L"↓",{x2,networkY+15,column,13},10,0x8bcaff,alpha);
        c.Text(PerformanceSpeed(s.download),{x2+12,networkY+15,column-12,13},11,0xffffff,alpha,weight,WidgetTextAlign::Right);
        c.Text(L"↑",{x2,networkY+29,column,13},10,0x9be5cb,alpha);
        c.Text(PerformanceSpeed(s.upload),{x2+12,networkY+29,column-12,13},11,0xffffff,alpha,weight,WidgetTextAlign::Right);
        return;
    }
    // The original #widget keeps its 1 DIP transparent border in native-glass mode.
    const float gap=30,column=(width-42-gap)/2,row=(height-38-20-16-16)/2;
    c.Text(L"性能",{21,19,column,20},13,0xffffff,alpha,true);
    c.Text(failed?L"暂不可用":snapshot?L"实时":L"采样中",{width-105,19,84,20},10,0xffffff,.64f*alpha,false,WidgetTextAlign::Right);
    const float statusWidth=failed?40.f:snapshot?20.f:30.f;
    c.Rounded({width-21-statusWidth-9,27,4,4},2,failed?0xffb875:0x79e6b3,alpha);
    const auto metric=[&](const wchar_t* label,std::optional<double> value,const std::wstring& detail,float x,float y,std::uint32_t color){
        // CSS content: 23.1px label, 7px gap, 4px meter, 7px gap, 12px detail.
        y+=std::max(0.f,(row-53.1f)/2);
        // CSS baseline alignment places the small label below the large percentage.
        c.Text(label,{x,y+6.1f,column,16},12,0xffffff,.82f*alpha);
        c.Text(PerformancePercent(value),{x,y,column,23.1f},21,0xffffff,alpha,true,WidgetTextAlign::Right);
        const bool valid=value&&std::isfinite(*value);
        c.Rounded({x,y+30.1f,column,4},2,0xffffff,(valid?.16f:.064f)*alpha);
        if(valid)c.Rounded({x,y+30.1f,column*static_cast<float>(std::clamp(*value,0.,100.))/100,4},2,color,alpha);
        c.Text(detail,{x,y+41.1f,column,12},10,0xffffff,.65f*alpha);
    };
    const float x2=21+column+gap,y2=55+row+16;
    metric(L"CPU",s.cpu,L"处理器使用率",21,55,0x58b3ff);
    metric(L"GPU",s.gpu,L"显卡使用率",x2,55,0xffb488);
    metric(L"内存",s.memory,PerformanceMemory(s),21,y2,0x79e6b3);
    const float networkY=y2+std::max(0.f,(row-55.8f)/2);
    constexpr auto rateWeight=static_cast<WidgetTextWeight>(550);
    c.Text(L"网络",{x2,networkY,column,16},12,0xffffff,.82f*alpha);
    c.Text(L"↓",{x2,networkY+22,column,14.4f},11,0x8bcaff,alpha);
    c.Text(PerformanceSpeed(s.download),{x2+12,networkY+22,column-12,14.4f},12,0xffffff,alpha,rateWeight,WidgetTextAlign::Right);
    c.Text(L"↑",{x2,networkY+41.4f,column,14.4f},11,0x9be5cb,alpha);
    c.Text(PerformanceSpeed(s.upload),{x2+12,networkY+41.4f,column-12,14.4f},12,0xffffff,alpha,rateWeight,WidgetTextAlign::Right);
}
}
