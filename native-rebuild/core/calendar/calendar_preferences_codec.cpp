#include "core/calendar/calendar_preferences_codec.h"
#include "core/settings/fixed_json_reader.h"
#include <initializer_list>
#include <utility>

namespace lume::calendar {
namespace {
using settings::Reader;
constexpr std::array kProfileThemes{Theme::Spacious, Theme::Split, Theme::Island, Theme::Todo,
    Theme::Tile, Theme::Grid, Theme::Countdown, Theme::Remaining};
// Profiles a file had before version 6, which added the square themes.
constexpr std::size_t kProfilesBeforeSquares = 4;
constexpr unsigned kGeometryFields = 31;
constexpr unsigned kProfileFields = 511;
constexpr unsigned kCommonFields = 1 | 2 | 4 | 64 | 128;
constexpr unsigned kLegacyRequiredFields = kCommonFields | 8 | 16 | 32;
constexpr unsigned kLegacyAppearanceFields = 8 | 16 | 32 | 512 | 1024 | 2048 | 4096;

bool ReadColor(Reader& reader, Rgba& color) {
    std::string text;
    return reader.String(text) && ParseRgba(text,color);
}
bool ReadMaterial(Reader& reader, Material& out) {
    std::string name;
    if (!reader.String(name)) return false;
    const auto material = ParseMaterial(name);
    if (!material) return false;
    out = *material;
    return true;
}
bool ReadProfile(Reader& reader, Profile& profile, Appearance& appearance, unsigned& seen) {
    if (!reader.Take('{')) return false;
    do {
        std::string key;
        if (!reader.String(key) || !reader.Take(':')) return false;
        unsigned flag = 0;
        if (key == "x") { flag = 1; if (!reader.Integer(profile.x)) return false; }
        else if (key == "y") { flag = 2; if (!reader.Integer(profile.y)) return false; }
        else if (key == "width") { flag = 4; if (!reader.Integer(profile.width)) return false; }
        else if (key == "height") { flag = 8; if (!reader.Integer(profile.height)) return false; }
        else if (key == "hasPosition") { flag = 16; if (!reader.Boolean(profile.hasPosition)) return false; }
        else if (key == "material") { flag = 32; if (!ReadMaterial(reader,appearance.material)) return false; }
        else if (key == "textColor") { flag = 64; if (!ReadColor(reader,appearance.textColor)) return false; }
        else if (key == "highlightColor") { flag = 128; if (!ReadColor(reader,appearance.highlightColor)) return false; }
        else if (key == "panelColor") { flag = 256; if (!ReadColor(reader,appearance.panelColor)) return false; }
        else return false;
        if (seen & flag) return false;
        seen |= flag;
    } while (reader.Take(','));
    return reader.Take('}') && (seen == kGeometryFields || seen == kProfileFields) && ValidProfile(profile);
}
bool ReadProfiles(Reader& reader, Preferences& value, std::array<unsigned,kThemeCount>& fields) {
    if (!reader.Take('{')) return false;
    do {
        std::string key;
        if (!reader.String(key) || !reader.Take(':')) return false;
        const auto theme = ParseTheme(key);
        if (!theme) return false;
        const auto index = static_cast<std::size_t>(ThemeProfileIndex(*theme));
        if (fields[index] || !ReadProfile(reader,value.profiles[index],value.appearances[index],fields[index])) return false;
    } while (reader.Take(','));
    return reader.Take('}');
}
}  // namespace

bool CalendarPreferencesCodec::Decode(const std::string& text, Preferences& out) const {
    if (text.size() > 8192) return false;
    Reader reader(text);
    Preferences parsed;
    Appearance legacyShared;
    Appearance legacyIsland = parsed.appearances[ThemeProfileIndex(Theme::Island)];
    std::array<unsigned,kThemeCount> profileFields{};
    int schemaVersion = 0;
    unsigned seen = 0;
    if (!reader.Take('{')) return false;
    do {
        std::string key;
        if (!reader.String(key) || !reader.Take(':')) return false;
        unsigned flag = 0;
        if (key == "version") {
            flag = 1;
            if (!reader.Integer(schemaVersion) || schemaVersion < 1 || schemaVersion > 6) return false;
        } else if (key == "enabled") {
            flag = 2;
            if (!reader.Boolean(parsed.enabled)) return false;
        } else if (key == "theme") {
            flag = 4;
            std::string name;
            if (!reader.String(name)) return false;
            const auto theme = ParseTheme(name);
            if (!theme) return false;
            parsed.theme = *theme;
        } else if (key == "material") {
            flag = 8;
            if (!ReadMaterial(reader,legacyShared.material)) return false;
        } else if (key == "textColor") {
            flag = 16;
            if (!ReadColor(reader,legacyShared.textColor)) return false;
        } else if (key == "highlightColor") {
            flag = 32;
            if (!ReadColor(reader,legacyShared.highlightColor)) return false;
        } else if (key == "locked") {
            flag = 64;
            if (!reader.Boolean(parsed.locked)) return false;
        } else if (key == "profiles") {
            flag = 128;
            if (!ReadProfiles(reader,parsed,profileFields)) return false;
        } else if (key == "panelColor") {
            flag = 512;  // Optional, like boardView.
            if (!ReadColor(reader,legacyShared.panelColor)) return false;
        } else if (key == "islandTextColor") {
            flag = 1024;
            if (!ReadColor(reader,legacyIsland.textColor)) return false;
        } else if (key == "islandHighlightColor") {
            flag = 2048;
            if (!ReadColor(reader,legacyIsland.highlightColor)) return false;
        } else if (key == "islandPanelColor") {
            flag = 4096;
            if (!ReadColor(reader,legacyIsland.panelColor)) return false;
        } else if (key == "boardView") {
            // Optional: files written before the todo theme's views lack it.
            flag = 256;
            std::string name;
            if (!reader.String(name)) return false;
            const auto view = ParseBoardView(name);
            if (!view) return false;
            parsed.boardView = *view;
        } else return false;
        if (seen & flag) return false;
        seen |= flag;
    } while (reader.Take(','));
    if (!reader.Take('}') || !reader.End() || (seen & kCommonFields) != kCommonFields) return false;
    if (schemaVersion >= 3) {
        if (seen & kLegacyAppearanceFields) return false;
        // A file from before the square themes has no profile for them and
        // they take their defaults.
        for (std::size_t i = 0; i < profileFields.size(); ++i) {
            const bool optional = schemaVersion < 6 && i >= kProfilesBeforeSquares;
            if (profileFields[i] != kProfileFields && !(optional && profileFields[i] == 0)) return false;
        }
    } else {
        if ((seen & kLegacyRequiredFields) != kLegacyRequiredFields) return false;
        for (std::size_t i = 0; i < profileFields.size(); ++i)
            if (profileFields[i] && (i >= kProfilesBeforeSquares || profileFields[i] != kGeometryFields)) return false;
        const auto split = ThemeProfileIndex(Theme::Split);
        const auto todo = ThemeProfileIndex(Theme::Todo);
        const auto island = ThemeProfileIndex(Theme::Island);
        if (!profileFields[ThemeProfileIndex(Theme::Spacious)] ||
            static_cast<bool>(profileFields[split]) == static_cast<bool>(profileFields[todo])) return false;
        // Split and Todo used one geometry profile. Either name was accepted.
        const Profile sharedProfile = parsed.profiles[profileFields[split] ? split : todo];
        parsed.profiles[split] = sharedProfile;
        parsed.profiles[todo] = sharedProfile;
        legacyIsland.material = legacyShared.material;
        for (std::size_t i = 0; i < kProfilesBeforeSquares; ++i) parsed.appearances[i] = legacyShared;
        parsed.appearances[island] = legacyIsland;
    }
    // Keep the geometry that older files displayed in 1.1.5. The larger
    // defaults in Preferences are for newly created calendars.
    constexpr int previousCompactWidth = 320;
    constexpr int previousCompactHeight = 152;
    constexpr int previousSquareSize = 152;
    const auto island = ThemeProfileIndex(Theme::Island);
    if (profileFields[island] == 0) {
        parsed.profiles[island].width = previousCompactWidth;
        parsed.profiles[island].height = previousCompactHeight;
    }
    for (std::size_t i = kProfilesBeforeSquares; i < profileFields.size(); ++i) {
        if (profileFields[i] != 0) continue;
        parsed.profiles[i].width = previousSquareSize;
        parsed.profiles[i].height = previousSquareSize;
    }
    if (schemaVersion == 1) {
        for (auto& profile : parsed.profiles) {
            if (profile.hasPosition && profile.width == 320 && profile.height == 320)
                profile.height = kBoardMinimumHeight;  // 240, the minimum of that time.
        }
    }
    if (schemaVersion < 4) {
        // Preserve the historical 1.1.5 mapping of the old 820x500 start.
        for (const auto theme : {Theme::Spacious, Theme::Split}) {
            auto& profile = parsed.profiles[static_cast<std::size_t>(ThemeProfileIndex(theme))];
            if (profile.width == 820 && profile.height == 500) {
                profile.width = previousCompactWidth;
                profile.height = previousCompactHeight;
            }
        }
    }
    if (schemaVersion < 5) {
        // Keep the strip size that 1.1.5 showed for the version 4 default.
        for (const auto theme : {Theme::Spacious, Theme::Split, Theme::Island}) {
            auto& profile = parsed.profiles[static_cast<std::size_t>(ThemeProfileIndex(theme))];
            if (profile.width == 480 && profile.height == 260) {
                profile.width = previousCompactWidth;
                profile.height = previousCompactHeight;
            }
        }
    }
    if (!ValidPreferences(parsed)) return false;
    out = std::move(parsed);
    return true;
}
bool CalendarPreferencesCodec::Encode(const Preferences& value, std::string& out) const {
    if (!ValidPreferences(value)) return false;
    std::string text = "{\"version\":6,\"enabled\":";
    text += value.enabled ? "true" : "false";
    text += ",\"theme\":\"" + std::string(ThemeName(value.theme)) + "\",\"locked\":";
    text += value.locked ? "true" : "false";
    text += ",\"boardView\":\"" + std::string(BoardViewName(value.boardView)) + "\"";
    text += ",\"profiles\":{";
    for (std::size_t i = 0; i < value.profiles.size(); ++i) {
        if (i) text += ',';
        const auto& p = value.profiles[i];
        const auto& a = value.appearances[i];
        text += "\"" + std::string(ThemeName(kProfileThemes[i])) + "\":{\"x\":" +
            std::to_string(p.x) + ",\"y\":" + std::to_string(p.y) + ",\"width\":" + std::to_string(p.width) +
            ",\"height\":" + std::to_string(p.height) + ",\"hasPosition\":" + (p.hasPosition ? "true" : "false") +
            ",\"material\":\"" + std::string(MaterialName(a.material)) + "\",\"textColor\":\"" + FormatRgba(a.textColor) +
            "\",\"highlightColor\":\"" + FormatRgba(a.highlightColor) + "\",\"panelColor\":\"" + FormatRgba(a.panelColor) + "\"}";
    }
    text += "}}";
    out = std::move(text);
    return true;
}
}
