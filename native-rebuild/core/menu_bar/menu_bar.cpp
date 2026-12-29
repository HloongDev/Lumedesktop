#include "core/menu_bar/menu_bar.h"
#include "vendor/nlohmann/json.hpp"
#include <set>
#include <stdexcept>
#include <vector>

namespace lume::menu_bar {
namespace {
using Json = nlohmann::json;
constexpr std::size_t MaxBytes = 8192;
bool ValidPath(const std::string& path) { return !path.empty() && path.find('\0') == std::string::npos; }
}
bool Valid(Material value) noexcept {
    return value == Material::Automatic || value == Material::Transparent ||
        value == Material::Frosted || value == Material::Liquid;
}
bool operator==(const Preferences& a, const Preferences& b) noexcept {
    return a.enabled == b.enabled && a.allDisplays == b.allDisplays &&
        a.applicationMenus == b.applicationMenus && a.reserveWorkArea == b.reserveWorkArea &&
        a.hideFullscreen == b.hideFullscreen && a.material == b.material &&
        a.wallpaperShortcut == b.wallpaperShortcut && a.widgetShortcut == b.widgetShortcut &&
        a.autoHide == b.autoHide;
}
bool operator!=(const Preferences& a, const Preferences& b) noexcept { return !(a == b); }

bool Decode(std::string_view text, Preferences& out) noexcept {
    try {
        if (text.empty() || text.size() > MaxBytes) return false;
        bool duplicate = false;
        std::vector<std::set<std::string>> objects;
        const auto doc = Json::parse(text.begin(), text.end(), [&](int depth, Json::parse_event_t event, Json& value) {
            if (depth > 8) throw std::runtime_error("depth");
            if (event == Json::parse_event_t::object_start) objects.emplace_back();
            if (event == Json::parse_event_t::key &&
                (objects.empty() || !objects.back().insert(value.get<std::string>()).second)) duplicate = true;
            if (event == Json::parse_event_t::object_end && !objects.empty()) objects.pop_back();
            return true;
        }, false);
        if (duplicate || !doc.is_object() || doc.size() != 2 || !doc.contains("version") ||
            !doc["version"].is_number_integer() || doc["version"] < 1 || doc["version"] > PreferencesVersion ||
            !doc.contains("preferences") || !doc["preferences"].is_object()) return false;
        const auto& values = doc["preferences"];
        const int version = doc["version"].get<int>();
        const std::size_t expectedFields = version == 1 ? 5u : version == 2 ? 6u :
            version == 3 ? 7u : version == 4 ? 8u : 9u;
        if (values.size() != expectedFields) return false;
        Preferences decoded;
        const auto boolean = [&](const char* key, bool& value) {
            const auto found = values.find(key);
            if (found == values.end() || !found->is_boolean()) return false;
            value = found->get<bool>();
            return true;
        };
        if (!boolean("enabled", decoded.enabled) || !boolean("allDisplays", decoded.allDisplays) ||
            !boolean("applicationMenus", decoded.applicationMenus) ||
            !boolean("reserveWorkArea", decoded.reserveWorkArea) ||
            !boolean("hideFullscreen", decoded.hideFullscreen)) return false;
        if (version >= 3 && !boolean("wallpaperShortcut", decoded.wallpaperShortcut)) return false;
        if (version >= 4 && !boolean("widgetShortcut", decoded.widgetShortcut)) return false;
        if (version >= 5 && !boolean("autoHide", decoded.autoHide)) return false;
        if (version == 1) {
            // Version 1 predates the material preference and used this look.
            decoded.material = Material::Automatic;
        } else {
            const auto material = values.find("material");
            if (material == values.end() || !material->is_string()) return false;
            if (*material == "automatic") decoded.material = Material::Automatic;
            else if (*material == "frosted") decoded.material = Material::Frosted;
            else if (*material == "transparent") decoded.material = Material::Transparent;
            else if (*material == "liquid") decoded.material = Material::Liquid;
            else return false;
        }
        out = decoded;
        return true;
    } catch (...) { return false; }
}
std::string Encode(const Preferences& value) {
    if (!Valid(value.material)) throw std::invalid_argument("menu bar material");
    return Json{{"version", PreferencesVersion}, {"preferences", {
        {"enabled", value.enabled}, {"allDisplays", value.allDisplays},
        {"wallpaperShortcut", value.wallpaperShortcut},
        {"widgetShortcut", value.widgetShortcut},
        {"applicationMenus", value.applicationMenus}, {"reserveWorkArea", value.reserveWorkArea},
        {"hideFullscreen", value.hideFullscreen},
        {"autoHide", value.autoHide},
        {"material", value.material == Material::Transparent ? "transparent" :
            value.material == Material::Frosted ? "frosted" :
            value.material == Material::Liquid ? "liquid" : "automatic"}}}}.dump(2);
}
LoadResult PreferencesStore::Load(const std::string& path) const {
    LoadResult result;
    try {
        if (!ValidPath(path)) { result.state = LoadState::Failed; return result; }
        if (!files_.Exists(path)) return result;
        std::string text;
        result.state = files_.ReadBounded(path, MaxBytes, text) && Decode(text, result.preferences)
            ? LoadState::Loaded : LoadState::Failed;
    } catch (...) { result.state = LoadState::Failed; }
    return result;
}
bool PreferencesStore::Save(const std::string& path, const Preferences& preferences) {
    try {
        if (!ValidPath(path) || !Valid(preferences.material) || Load(path).state == LoadState::Failed) return false;
        const auto temporary = path + ".tmp";
        if (files_.Write(temporary, Encode(preferences)) && files_.Rename(temporary, path)) return true;
        files_.Remove(temporary);
    } catch (...) {}
    return false;
}
}
