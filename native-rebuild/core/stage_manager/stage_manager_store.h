#pragma once

#include "core/settings/file_store.h"
#include "core/stage_manager/stage_manager_model.h"

#include <string>

namespace lume::stage_manager {

enum class LoadStatus { Fresh, Loaded, Recovered, Failed };

constexpr const char* LoadStatusName(LoadStatus status) noexcept {
    switch (status) {
    case LoadStatus::Loaded: return "loaded";
    case LoadStatus::Recovered: return "recovered";
    case LoadStatus::Failed: return "failed";
    default: return "fresh";
    }
}

class StageManagerStore final {
public:
    StageManagerStore(std::string path, settings::IFileStore& files);

    LoadStatus Load(Preferences& out) const;
    bool Save(const Preferences& value) const;

private:
    std::string path_;
    settings::IFileStore& files_;
};

}  // namespace lume::stage_manager
