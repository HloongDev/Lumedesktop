#pragma once

#include "apps/settings-shell/stage_manager/stage_manager_controller.h"
#include "apps/settings-shell/ui/settings_page.h"
#include <string>
#include <vector>

namespace lume::remake {

class StageManagerPage final : public SettingsPage {
public:
    explicit StageManagerPage(StageManagerController& controller) : controller_(controller) {}
    labels::Text Error() const override;

private:
    void Build() override;
    labels::Text OwnText(std::wstring value);
    StageManagerController& controller_;
    std::vector<std::wstring> owned_;
};

}  // namespace lume::remake
