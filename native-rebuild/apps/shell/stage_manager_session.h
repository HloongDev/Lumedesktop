#pragma once

#include "core/settings/file_store.h"
#include "core/stage_manager/stage_manager_model.h"
#include "core/ui/page_bridge.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lume::shell {

struct StageManagerSessionOptions {
    std::string preferencesPath;
    bool verification = false;
};

class StageManagerSession final {
public:
    using Notify = std::function<void(const std::wstring&, bool)>;

    StageManagerSession(HINSTANCE instance,
                        StageManagerSessionOptions options,
                        Notify notify,
                        std::function<void()> openSettings,
                        settings::IFileStore* files = nullptr);
    ~StageManagerSession();

    StageManagerSession(const StageManagerSession&) = delete;
    StageManagerSession& operator=(const StageManagerSession&) = delete;

    bool Restore();
    std::optional<std::wstring> HandlePage(ui::PageCommand command);
    std::wstring State() const;
    bool Running() const;
    bool Visible() const;
    int MonitorCount() const;
    std::size_t SidebarCount() const;
    const char* LivePreviewStatus() const;
    bool LoadFailed() const;
    const std::string& LastError() const;
    HWND Handle() const;
    const stage_manager::Preferences& Snapshot() const;
    bool SavePreferences(const stage_manager::Preferences& next);
    bool SetEnabled(bool enabled);
    bool Reset();
    bool RemoveExcluded(const std::string& executable);
    bool ClearExcluded();
    void SetEnglish(bool english);
    void SetStateChangedHandler(std::function<void()> callback);
    bool ActivateAppFromNotification(std::uint64_t hwnd, const std::wstring& executablePath);
    void MarkAppAttention(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount = 0);
    void Refresh();
    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
