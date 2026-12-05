#pragma once
#include "core/performance/performance_metrics.h"
#include "platform/windows/widget_ui/widget_canvas.h"
namespace lume::platform::windows {
std::wstring PerformancePercent(std::optional<double>);
std::wstring PerformanceSpeed(std::optional<double>);
std::wstring PerformanceMemory(const performance::Snapshot&);
// 样式一 is the list of meters; 样式二 three ring gauges in one colour the
// user chooses (white by default), as the time widget's 组件颜色 is.
// 样式三 is a 190x190 square: concentric rings (CPU outermost, then memory
// and GPU) above the three readings, in that same chosen colour.
struct PerformanceLook { int style=1; int color=0xffffff; int alpha=255; };
inline constexpr int kPerformanceStyles=3;
inline constexpr int kPerformanceSquare=190;
inline constexpr int kPerformanceMinimumSquare=152;
constexpr bool PerformanceIsSquare(int style){return style==3;}
// alpha fades the whole view (the dynamic island's page transition).
void DrawPerformance(WidgetCanvas&,float width,float height,const std::optional<performance::Snapshot>&,bool failed,
                     float alpha=1.f,const PerformanceLook& look={});
}
