#pragma once
#include "core/settings/file_store.h"
#include <string>
#include <string_view>

namespace lume::menu_bar {
enum class Material { Automatic, Transparent, Frosted, Liquid };
inline constexpr int PreferencesVersion = 5;
bool Valid(Material) noexcept;
struct Preferences {
    bool enabled = true;
    bool allDisplays = true;
    bool applicationMenus = true;
    bool reserveWorkArea = true;
    bool hideFullscreen = true;
    Material material = Material::Frosted;
    bool wallpaperShortcut = true;
    bool widgetShortcut = true;
    bool autoHide = false;
};
bool operator==(const Preferences&, const Preferences&) noexcept;
bool operator!=(const Preferences&, const Preferences&) noexcept;
// Versioned, bounded format. Invalid or newer files are preserved by the store.
bool Decode(std::string_view, Preferences&) noexcept;
std::string Encode(const Preferences&);
enum class LoadState { Fresh, Loaded, Failed };
struct LoadResult { Preferences preferences; LoadState state = LoadState::Fresh; };
class PreferencesStore final {
public:
    explicit PreferencesStore(settings::IFileStore& files) : files_(files) {}
    LoadResult Load(const std::string&) const;
    bool Save(const std::string&, const Preferences&);
private:
    settings::IFileStore& files_;
};
}
