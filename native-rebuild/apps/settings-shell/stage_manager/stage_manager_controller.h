#pragma once

#include "core/stage_manager/stage_manager_model.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace lume::shell { class StageManagerSession; }

namespace lume::remake {

class StageManagerController final {
public:
    StageManagerController();
    ~StageManagerController();
    StageManagerController(const StageManagerController&) = delete;
    StageManagerController& operator=(const StageManagerController&) = delete;

    bool Initialize(HINSTANCE instance,
                    const std::string& preferencesPath,
                    std::function<void()> changed,
                    std::function<void()> openSettings,
                    bool english);
    void Shutdown();
    bool Initialized() const noexcept { return session_ != nullptr; }
    bool Running() const;
    bool Visible() const;
    int MonitorCount() const;
    std::size_t SidebarCount() const;
    const char* LivePreviewStatus() const;
    bool LoadFailed() const;
    const std::string& LastError() const;
    const stage_manager::Preferences& Preferences() const;

    bool SetEnabled(bool enabled);
    bool Save(const stage_manager::Preferences& next);
    bool Reset();
    bool RemoveExcluded(const std::string& executable);
    bool ClearExcluded();
    void SetEnglish(bool english);
    void Refresh();

    bool ActivateAppFromNotification(std::uint64_t hwnd, const std::wstring& executablePath);
    void MarkAppAttention(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount = 0);

private:
    std::unique_ptr<shell::StageManagerSession> session_;
    std::function<void()> changed_;
    stage_manager::Preferences fallback_{};
    std::string noError_;
};

}  // namespace lume::remake
