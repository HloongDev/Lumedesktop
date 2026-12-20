#include "platform/windows/material/surface_material_prefs.h"
#include "platform/windows/local_settings_file_store.h"
#include "vendor/nlohmann/json.hpp"

#include <filesystem>

namespace lume::platform::windows {
namespace {
using Json = nlohmann::json;
}

SurfaceMaterialMode ResolveSurfaceMaterial(SurfaceMaterialChoice choice,
                                           SurfaceMaterialMode dockMaterial) noexcept {
    switch (choice) {
    case SurfaceMaterialChoice::Liquid: return SurfaceMaterialMode::Liquid;
    case SurfaceMaterialChoice::Frosted: return SurfaceMaterialMode::Frosted;
    case SurfaceMaterialChoice::Acrylic: return SurfaceMaterialMode::Acrylic;
    case SurfaceMaterialChoice::None: return SurfaceMaterialMode::None;
    case SurfaceMaterialChoice::FollowDock:
    default: return dockMaterial;
    }
}

const char* SurfaceMaterialChoiceName(SurfaceMaterialChoice choice) noexcept {
    switch (choice) {
    case SurfaceMaterialChoice::Liquid: return "liquid-glass";
    case SurfaceMaterialChoice::Frosted: return "frosted-glass";
    case SurfaceMaterialChoice::Acrylic: return "acrylic";
    case SurfaceMaterialChoice::None: return "none";
    case SurfaceMaterialChoice::FollowDock:
    default: return "follow-dock";
    }
}

SurfaceMaterialChoice ParseSurfaceMaterialChoice(std::string_view name) noexcept {
    if (name == "liquid-glass" || name == "liquid") return SurfaceMaterialChoice::Liquid;
    if (name == "frosted-glass" || name == "frosted") return SurfaceMaterialChoice::Frosted;
    if (name == "acrylic") return SurfaceMaterialChoice::Acrylic;
    if (name == "none" || name == "transparent") return SurfaceMaterialChoice::None;
    return SurfaceMaterialChoice::FollowDock;
}

bool ParseSurfaceMaterialPrefsJson(const std::string& jsonText, SurfaceMaterialPrefs& out) {
    const Json parsed = Json::parse(jsonText, nullptr, false);
    if (!parsed.is_object()) return false;
    SurfaceMaterialPrefs next{};
    if (parsed.contains("tray") && parsed["tray"].is_string()) {
        next.tray = ParseSurfaceMaterialChoice(parsed["tray"].get<std::string>());
    }
    if (parsed.contains("startMenu") && parsed["startMenu"].is_string()) {
        next.startMenu = ParseSurfaceMaterialChoice(parsed["startMenu"].get<std::string>());
    }
    out = next;
    return true;
}

std::string SerializeSurfaceMaterialPrefsJson(const SurfaceMaterialPrefs& prefs) {
    Json root = Json::object();
    root["version"] = 1;
    root["tray"] = SurfaceMaterialChoiceName(prefs.tray);
    root["startMenu"] = SurfaceMaterialChoiceName(prefs.startMenu);
    return root.dump(2);
}

std::string GetSurfaceMaterialPrefsPath() {
    const std::string root = GetUserDataRootPath();
    if (root.empty()) return {};
    return (std::filesystem::path(root) / "surface_material_prefs.json").string();
}

SurfaceMaterialPrefs LoadSurfaceMaterialPrefs() {
    SurfaceMaterialPrefs prefs{};
    const std::string path = GetSurfaceMaterialPrefsPath();
    if (path.empty()) return prefs;
    LocalSettingsFileStore store;
    std::string content;
    if (store.ReadBounded(path, 32 * 1024, content)) {
        ParseSurfaceMaterialPrefsJson(content, prefs);
    }
    return prefs;
}

bool SaveSurfaceMaterialPrefs(const SurfaceMaterialPrefs& prefs) {
    const std::string path = GetSurfaceMaterialPrefsPath();
    if (path.empty()) return false;
    LocalSettingsFileStore store;
    return store.Write(path, SerializeSurfaceMaterialPrefsJson(prefs));
}

}  // namespace lume::platform::windows
