#include "core/menu_bar/menu_bar.h"
#include "vendor/nlohmann/json.hpp"
#include <iostream>
#include <map>
#include <stdexcept>
using namespace lume;
namespace {
using menu_bar::Preferences;
using menu_bar::LoadState;
using menu_bar::Material;
void Check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
struct Files final : settings::IFileStore {
    std::map<std::string, std::string> entries;
    unsigned writes = 0;
    bool failWrite = false, failRename = false;
    bool Read(const std::string& path, std::string& out) const override {
        const auto it = entries.find(path);
        if (it == entries.end()) return false;
        out = it->second; return true;
    }
    bool Exists(const std::string& path) const override { return entries.count(path) != 0; }
    bool Write(const std::string& path, const std::string& value) override {
        ++writes; if (failWrite) return false; entries[path] = value; return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto it = entries.find(from);
        if (failRename || it == entries.end()) return false;
        entries[to] = it->second; entries.erase(it); return true;
    }
    bool Remove(const std::string& path) override { entries.erase(path); return true; }
};
void Codec() {
    const Preferences defaults;
    Check(defaults.enabled && defaults.allDisplays && defaults.applicationMenus && defaults.wallpaperShortcut &&
        defaults.reserveWorkArea && defaults.hideFullscreen && !defaults.autoHide && defaults.material == Material::Frosted,
        "new profiles enable the top bar, disable auto-hide, and use the frosted appearance");
    for (unsigned bits = 0; bits < 256; ++bits) for (const auto material :
        {Material::Automatic, Material::Transparent, Material::Frosted, Material::Liquid}) {
        const Preferences original{(bits&1)!=0, (bits&2)!=0, (bits&4)!=0, (bits&8)!=0, (bits&16)!=0,
            material, (bits&32)!=0, (bits&64)!=0, (bits&128)!=0};
        Preferences out;
        Check(menu_bar::Decode(menu_bar::Encode(original), out) && out == original,
            "every independent switch and material survives a version-5 round trip");
    }
    auto doc = nlohmann::json::parse(menu_bar::Encode({}));
    const auto reject = [&](const std::string& text) {
        Preferences before{true,false,false,false,false}, out = before;
        Check(!menu_bar::Decode(text, out) && out == before, "invalid input must not publish partial preferences");
    };
    Check(doc["version"] == 5 && doc["preferences"]["material"] == "frosted" &&
        doc["preferences"]["wallpaperShortcut"] == true && doc["preferences"]["autoHide"] == false,
        "all newly saved profiles explicitly include shortcuts and autoHide");
    auto newer = doc; newer["version"] = 6; reject(newer.dump());
    auto v4 = doc; v4["version"] = 4; v4["preferences"].erase("autoHide");
    Preferences upgradedV4; upgradedV4.autoHide = true;
    Check(menu_bar::Decode(v4.dump(), upgradedV4) && !upgradedV4.autoHide && upgradedV4.widgetShortcut,
        "v4 migrates cleanly with autoHide disabled");
    auto badAutoHide = doc; badAutoHide["preferences"]["autoHide"] = 1; reject(badAutoHide.dump());
    auto v3 = doc; v3["version"] = 3; v3["preferences"].erase("widgetShortcut"); v3["preferences"].erase("autoHide");
    Preferences upgraded;
    Check(menu_bar::Decode(v3.dump(), upgraded) && upgraded.widgetShortcut && !upgraded.autoHide,
        "v3 enables the new widget shortcut and defaults autoHide off");
    auto badWidget = doc; badWidget["preferences"]["widgetShortcut"] = 1; reject(badWidget.dump());
    auto badShortcut = doc; badShortcut["preferences"]["wallpaperShortcut"] = 1; reject(badShortcut.dump());
    auto v2 = doc; v2["preferences"].erase("wallpaperShortcut"); reject(v2.dump());
    v2["version"] = 2; v2["preferences"].erase("widgetShortcut"); v2["preferences"].erase("autoHide");
    v2["preferences"]["applicationMenus"] = false;
    v2["preferences"]["material"] = "transparent";
    Preferences restored;
    Check(menu_bar::Decode(v2.dump(), restored) && restored.wallpaperShortcut && !restored.autoHide &&
        !restored.applicationMenus && restored.material == Material::Transparent,
        "existing users keep their wallpaper shortcut and other preferences");
    auto floating = doc; floating["version"] = 2.0; reject(floating.dump());
    auto extra = doc; extra["profile"] = "future"; reject(extra.dump());
    auto missing = doc; missing["preferences"].erase("enabled"); reject(missing.dump());
    auto wrong = doc; wrong["preferences"]["enabled"] = "false"; reject(wrong.dump());
    auto noMaterial = doc; noMaterial["preferences"].erase("material"); reject(noMaterial.dump());
    for (const auto& invalid : {nlohmann::json(nullptr), nlohmann::json(false), nlohmann::json(1),
        nlohmann::json::array(), nlohmann::json("unknown"), nlohmann::json("Transparent")}) {
        auto material = doc; material["preferences"]["material"] = invalid; reject(material.dump());
    }
    auto newSwitch = doc; newSwitch["preferences"]["newFeature"] = true; reject(newSwitch.dump());
    reject("{}"); reject("[]"); reject("{"); reject(std::string(8193, ' '));
    auto duplicate = menu_bar::Encode({});
    duplicate.insert(duplicate.find("\"enabled\""), "\"enabled\":true,"); reject(duplicate);
    duplicate = menu_bar::Encode({});
    duplicate.insert(duplicate.find("\"material\""), "\"material\":\"frosted\","); reject(duplicate);
    reject(R"({"version":1,"version":1,"preferences":{}})");
    for (unsigned bits = 0; bits < 32; ++bits) {
        Preferences old{(bits&1)!=0, (bits&2)!=0, (bits&4)!=0, (bits&8)!=0, (bits&16)!=0, Material::Automatic};
        auto legacy = nlohmann::json::parse(menu_bar::Encode(old));
        legacy["preferences"].erase("wallpaperShortcut"); legacy["preferences"].erase("widgetShortcut");
        legacy["preferences"].erase("autoHide");
        legacy["version"] = 1; legacy["preferences"].erase("material");
        Preferences migrated{true,true,true,true,true,Material::Transparent};
        Check(menu_bar::Decode(legacy.dump(), migrated) && migrated == old,
            "version 1 retains all five explicit booleans and migrates to automatic material");
        legacy["preferences"]["material"] = "automatic"; reject(legacy.dump());
        legacy["preferences"].erase("material"); legacy["preferences"]["enabled"] = 0; reject(legacy.dump());
    }
    auto invalid = defaults; invalid.material = static_cast<Material>(99);
    bool threw = false;
    try { (void)menu_bar::Encode(invalid); } catch (const std::invalid_argument&) { threw = true; }
    Check(!menu_bar::Valid(invalid.material) && threw,
        "out-of-range enum values cannot be encoded as a plausible material");
}
void AtomicStorage() {
    Files files; menu_bar::PreferencesStore store(files);
    const std::string path = "isolated.json";
    Check(store.Load(path).state == LoadState::Fresh && files.entries.empty() && !files.writes,
        "loading an absent profile performs no writes");
    Preferences saved{true, false, true, true, false, Material::Transparent};
    Check(store.Save(path, saved) && store.Load(path).preferences == saved, "store persists the complete profile");
    const auto original = files.entries.at(path);
    auto changed = saved; changed.enabled = false;
    files.failRename = true;
    Check(!store.Save(path, changed) && files.entries.at(path) == original && !files.Exists(path + ".tmp"),
        "rename failure leaves the old bytes and removes only the incomplete temporary file");
    files.failRename = false; files.failWrite = true;
    Check(!store.Save(path, changed) && files.entries.at(path) == original, "write failure retains the old profile");
    files.failWrite = false;
    auto invalid = saved; invalid.material = static_cast<Material>(99);
    const auto beforeInvalid = files.writes;
    Check(!store.Save(path, invalid) && files.entries.at(path) == original && files.writes == beforeInvalid,
        "an invalid enum is rejected before any storage write");
    auto legacy = nlohmann::json::parse(original);
    legacy["preferences"].erase("wallpaperShortcut"); legacy["preferences"].erase("widgetShortcut");
    legacy["preferences"].erase("autoHide");
    legacy["version"] = 1; legacy["preferences"].erase("material");
    files.entries[path] = legacy.dump();
    const auto legacyBytes = files.entries.at(path);
    const auto beforeMigration = files.writes;
    auto migrated = saved; migrated.material = Material::Automatic;
    Check(store.Load(path).state == LoadState::Loaded && store.Load(path).preferences == migrated &&
        files.entries.at(path) == legacyBytes && files.writes == beforeMigration,
        "reading a valid old profile migrates in memory without rewriting original bytes");
    migrated.material = Material::Frosted;
    Check(store.Save(path, migrated) && store.Load(path).preferences == migrated &&
        nlohmann::json::parse(files.entries.at(path))["version"] == 5,
        "the first successful user edit writes a complete version-5 migrated profile");
    for (const auto* protectedBytes : {"{broken", "{\"version\":99,\"preferences\":{}}",
        R"({"version":2,"preferences":{"enabled":false,"allDisplays":true,"applicationMenus":true,"reserveWorkArea":true,"hideFullscreen":true,"material":"future"}})"}) {
        files.entries[path] = protectedBytes;
        const auto count = files.writes;
        Check(store.Load(path).state == LoadState::Failed && !store.Save(path, {}) &&
            files.entries.at(path) == protectedBytes && files.writes == count,
            "damaged and future profiles cannot be silently replaced with defaults");
    }
    Check(store.Load("").state == LoadState::Failed && !store.Save("", {}), "empty storage paths are rejected");
}
}
int main() { try { Codec(); AtomicStorage();
    std::cout << "PASS: enabled defaults, three materials, v1/v2 migration, strict v4 schema and atomic storage\n"; return 0;
} catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; } }
