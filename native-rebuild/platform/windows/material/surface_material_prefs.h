#pragma once

#include <string>
#include <string_view>

namespace lume::platform::windows {

enum class SurfaceMaterialMode {
    Liquid = 0,
    Frosted = 1,
    Acrylic = 2,
    None = 3,
};

enum class SurfaceMaterialChoice {
    FollowDock = 0,
    Liquid = 1,
    Frosted = 2,
    Acrylic = 3,
    None = 4,
};

struct SurfaceMaterialPrefs {
    SurfaceMaterialChoice tray = SurfaceMaterialChoice::FollowDock;
    SurfaceMaterialChoice startMenu = SurfaceMaterialChoice::FollowDock;
};

SurfaceMaterialMode ResolveSurfaceMaterial(SurfaceMaterialChoice choice,
                                           SurfaceMaterialMode dockMaterial) noexcept;

const char* SurfaceMaterialChoiceName(SurfaceMaterialChoice choice) noexcept;
SurfaceMaterialChoice ParseSurfaceMaterialChoice(std::string_view name) noexcept;

bool ParseSurfaceMaterialPrefsJson(const std::string& jsonText, SurfaceMaterialPrefs& out);
std::string SerializeSurfaceMaterialPrefsJson(const SurfaceMaterialPrefs& prefs);

std::string GetSurfaceMaterialPrefsPath();
SurfaceMaterialPrefs LoadSurfaceMaterialPrefs();
bool SaveSurfaceMaterialPrefs(const SurfaceMaterialPrefs& prefs);

}  // namespace lume::platform::windows
