#include "apps/settings-shell/stage_manager/stage_manager_controller.h"
#include "apps/shell/stage_manager_session.h"
#include <filesystem>
#include <utility>

namespace lume::remake {

StageManagerController::StageManagerController() = default;
StageManagerController::~StageManagerController() { Shutdown(); }

bool StageManagerController::Initialize(HINSTANCE instance,
                                        const std::string& preferencesPath,
                                        std::function<void()> changed,
                                        std::function<void()> openSettings,
                                        bool english) {
    Shutdown();
    if (preferencesPath.empty() || !std::filesystem::u8path(preferencesPath).is_absolute()) return false;
    changed_ = std::move(changed);
    shell::StageManagerSessionOptions options;
    options.preferencesPath = preferencesPath;
    session_ = std::make_unique<shell::StageManagerSession>(
        instance, std::move(options),
        [this](const std::wstring&, bool) {
            if (changed_) changed_();
        },
        std::move(openSettings));
    session_->SetEnglish(english);
    return session_->Restore();
}

void StageManagerController::Shutdown() {
    if (session_) {
        session_->Shutdown();
        session_.reset();
    }
    changed_ = {};
}

bool StageManagerController::Running() const { return session_ && session_->Running(); }
bool StageManagerController::Visible() const { return session_ && session_->Visible(); }
int StageManagerController::MonitorCount() const { return session_ ? session_->MonitorCount() : 1; }
std::size_t StageManagerController::SidebarCount() const { return session_ ? session_->SidebarCount() : 0; }
const char* StageManagerController::LivePreviewStatus() const {
    return session_ ? session_->LivePreviewStatus() : "off";
}
bool StageManagerController::LoadFailed() const { return session_ && session_->LoadFailed(); }
const std::string& StageManagerController::LastError() const {
    return session_ ? session_->LastError() : noError_;
}
const stage_manager::Preferences& StageManagerController::Preferences() const {
    return session_ ? session_->Snapshot() : fallback_;
}
bool StageManagerController::SetEnabled(bool enabled) {
    return session_ && session_->SetEnabled(enabled);
}
bool StageManagerController::Save(const stage_manager::Preferences& next) {
    return session_ && session_->SavePreferences(next);
}
bool StageManagerController::Reset() {
    return session_ && session_->Reset();
}
bool StageManagerController::RemoveExcluded(const std::string& executable) {
    return session_ && session_->RemoveExcluded(executable);
}
bool StageManagerController::ClearExcluded() {
    return session_ && session_->ClearExcluded();
}
void StageManagerController::SetEnglish(bool english) {
    if (session_) session_->SetEnglish(english);
}
void StageManagerController::Refresh() {
    if (session_) session_->Refresh();
}
bool StageManagerController::ActivateAppFromNotification(std::uint64_t hwnd, const std::wstring& executablePath) {
    return session_ && session_->ActivateAppFromNotification(hwnd, executablePath);
}
void StageManagerController::MarkAppAttention(std::uint64_t hwnd, const std::wstring& executablePath, std::uint32_t unreadCount) {
    if (session_) session_->MarkAppAttention(hwnd, executablePath, unreadCount);
}

}  // namespace lume::remake
