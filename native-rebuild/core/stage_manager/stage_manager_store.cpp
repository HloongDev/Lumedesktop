#include "core/stage_manager/stage_manager_store.h"

#include <utility>

namespace lume::stage_manager {

StageManagerStore::StageManagerStore(std::string path, settings::IFileStore& files)
    : path_(std::move(path)), files_(files) {}

LoadStatus StageManagerStore::Load(Preferences& out) const {
    if (path_.empty()) return LoadStatus::Failed;
    std::string text;
    if (files_.Exists(path_)) {
        if (files_.ReadBounded(path_, MaxPreferencesBytes, text) && DecodePreferences(text, out)) {
            return LoadStatus::Loaded;
        }
        if (files_.Exists(path_ + ".bak") &&
            files_.ReadBounded(path_ + ".bak", MaxPreferencesBytes, text) &&
            DecodePreferences(text, out)) {
            return LoadStatus::Recovered;
        }
        return LoadStatus::Failed;
    }
    if (files_.Exists(path_ + ".bak")) {
        if (files_.ReadBounded(path_ + ".bak", MaxPreferencesBytes, text) && DecodePreferences(text, out)) {
            return LoadStatus::Recovered;
        }
        return LoadStatus::Failed;
    }
    return LoadStatus::Fresh;
}

bool StageManagerStore::Save(const Preferences& value) const {
    if (path_.empty()) return false;
    std::string text;
    if (!EncodePreferences(value, text)) return false;

    std::string original;
    bool valid = false;
    if (files_.Exists(path_)) {
        Preferences old;
        valid = files_.ReadBounded(path_, MaxPreferencesBytes, original) && DecodePreferences(original, old);
        if (!valid) {
            bool isolated = false;
            for (unsigned i = 0; i < 1024; ++i) {
                const auto destination = path_ + ".corrupt" + (i ? ("." + std::to_string(i)) : "");
                if (!files_.Exists(destination)) {
                    isolated = files_.Rename(path_, destination);
                    break;
                }
            }
            if (!isolated) return false;
        }
    }

    const std::string temporary = path_ + ".tmp";
    const std::string backup = path_ + ".bak.tmp";
    const auto cleanup = [&]() {
        files_.Remove(temporary);
        files_.Remove(backup);
        return false;
    };
    if (!files_.Write(temporary, text)) return cleanup();
    if (valid && (!files_.Write(backup, original) || !files_.Rename(backup, path_ + ".bak"))) return cleanup();
    if (!files_.Rename(temporary, path_)) return cleanup();
    return true;
}

}  // namespace lume::stage_manager
