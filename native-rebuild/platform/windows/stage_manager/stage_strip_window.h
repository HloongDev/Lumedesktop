#pragma once

#include "core/stage_manager/stage_manager_model.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::stage_manager {

struct StageStripCallbacks {
    std::function<void()> onWindowsDirty;
    std::function<void(const std::string& groupId)> onActivateGroup;
    std::function<void(std::uint64_t handle)> onCloseWindow;
    std::function<void(const std::string& groupId)> onCloseGroup;
    std::function<void(const std::string& executable)> onExcludeExecutable;
    std::function<void(lume::stage_manager::Side side)> onSwitchSide;
    std::function<void()> onOpenSettings;
    std::function<void()> onDisable;
    std::function<void()> onDisplayChanged;
    std::function<void()> onStateChanged;
};

class StageStripWindow final {
public:
    StageStripWindow(HINSTANCE instance, StageStripCallbacks callbacks);
    ~StageStripWindow();
    StageStripWindow(const StageStripWindow&) = delete;
    StageStripWindow& operator=(const StageStripWindow&) = delete;

    bool Start(const lume::stage_manager::Preferences& preferences);
    void Stop();
    bool UpdatePreferences(const lume::stage_manager::Preferences& preferences);
    void UpdateGroups(const std::vector<lume::stage_manager::StageGroup>& sidebarGroups,
                      const std::vector<std::uint64_t>& activeHandles = {});
    // Maps groupId -> unread count (0 = plain red dot, 1..99 = numeric badge, 100 = 99+).
    void SetAttentionGroups(const std::map<std::string, std::uint32_t>& groupCounts);
    void CaptureBeforeMinimize(const std::vector<std::uint64_t>& handles);
    void ShowNotice(const std::wstring& message);
    void RequestRefresh();

    HWND Handle() const noexcept;
    bool Running() const noexcept;
    bool Visible() const noexcept;
    int MonitorCount() const noexcept;
    const char* LivePreviewStatus() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows::stage_manager
