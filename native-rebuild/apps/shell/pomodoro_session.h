#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/pomodoro/pomodoro_timer.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
namespace lume::shell {
// The tomato timer on the desktop. Its timer runs while the widget is shown;
// the lengths, the style and the day's count are kept beside the window
// preferences in "<path>.timer". A timer under way is not carried over a
// restart: it comes back paused at the start of its phase.
class PomodoroSession final {
public:
    using Notify=std::function<void(const std::wstring&,bool)>;
    PomodoroSession(HINSTANCE,std::string path,Notify,std::function<void()> settings,settings::IFileStore* files=nullptr);
    ~PomodoroSession();
    bool Restore();
    void SetMaterialSelectionHandler(MaterialSelectionHandler);
    void SetCreateHandler(std::function<void()>);
    void SetCompletionHandler(std::function<void(pomodoro::Phase)>);
    void SetGlassScope(uint32_t scope);
    std::optional<std::wstring> HandlePage(ui::PageCommand);
    // The settings page's 组件颜色: a colour picker over owner.
    std::wstring EditColor(HWND owner);
    std::wstring State()const;
    void Shutdown();
    bool Running()const;
    HWND Handle()const;
    const widget::Preferences& Snapshot()const;
    pomodoro::Snapshot Timer()const;
    // Verification: the clock the timer reads, in milliseconds.
    void SetClockForTest(std::function<std::int64_t()>);
    // Verification: what the window's timer does on each tick.
    void TickForTest();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
