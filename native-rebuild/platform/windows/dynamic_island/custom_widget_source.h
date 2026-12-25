#pragma once
#include "core/dynamic_island/custom_widget.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <string>

namespace lume::platform::windows {

class CustomWidgetSource {
public:
    void SetPath(std::wstring path);
    const std::wstring& Path() const { return path_; }
    bool Poll(bool force = false);
    const dynamic_island::CustomWidgetState& State() const { return state_; }
    bool Active() const { return !state_.Empty(); }

private:
    std::wstring path_;
    dynamic_island::CustomWidgetState state_;
    ULONGLONG lastPollTick_ = 0;
    bool hasPolled_ = false;
    bool hasStat_ = false;
    DWORD lastWriteLow_ = 0;
    DWORD lastWriteHigh_ = 0;
    DWORD lastSizeLow_ = 0;
    DWORD lastSizeHigh_ = 0;
};

// Conservative width estimate usable before WidgetCanvas::Begin has been called.
float EstimateCustomWidgetWidth(const dynamic_island::CustomWidgetState& state);
// Exact DirectWrite measurement; must be called while WidgetCanvas is drawing.
float MeasureCustomWidgetWidth(WidgetCanvas& canvas, const dynamic_island::CustomWidgetState& state);
void DrawCustomWidget(WidgetCanvas& canvas, WidgetRect rect, const dynamic_island::CustomWidgetState& state, float alpha);

}  // namespace lume::platform::windows
