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
    HWND Handle() const;
    const stage_manager::Preferences& Snapshot() const;
    void Refresh();
    void Shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
