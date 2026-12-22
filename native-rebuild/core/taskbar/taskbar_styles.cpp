#include "core/taskbar/taskbar_styles.h"
#include <algorithm>
#include <string_view>

namespace lume::taskbar {
namespace {
using Json = nlohmann::json;
struct State {
    const char* key;
    const char* appearance;
    Style Styles::*style;
};
constexpr State States[] = {
    {"desktop", "desktop_appearance", &Styles::desktop},
    {"visible", "visible_window_appearance", &Styles::visible},
    {"maximized", "maximized_window_appearance", &Styles::maximized},
    {"start", "start_opened_appearance", &Styles::start},
    {"search", "search_opened_appearance", &Styles::search},
    {"taskView", "task_view_opened_appearance", &Styles::taskView},
    {"battery", "battery_saver_appearance", &Styles::battery},
    {"fullscreen", nullptr, &Styles::fullscreen}
};
constexpr std::string_view Accents[] = {"normal", "opaque", "clear", "blur", "acrylic"};

bool ReadStyle(const Json& row, Style& style, bool desktop) {
    if (!row.is_object() || row.size() != 6) return false;
    const auto number = [&](const char* key, unsigned max) {
        const auto it = row.find(key);
        return it != row.end() && it->is_number_unsigned() && it->get<std::uint64_t>() <= max;
    };
    if (!number("opacity", 100) || !number("blurRadius", 750) ||
        !row.contains("color") || !row["color"].is_string() || !row.contains("accent") || !row["accent"].is_string() ||
        !row.contains("showPeek") || !row["showPeek"].is_boolean() || !row.contains("showLine") || !row["showLine"].is_boolean())
        return false;
    style = {row["accent"], row["color"], row["opacity"], row["blurRadius"], row["showPeek"], row["showLine"]};
    return style.color.size() == 7 && style.color.front() == '#' &&
        style.color.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos &&
        ((!desktop && style.accent == "inherit") ||
         std::find(std::begin(Accents), std::end(Accents), style.accent) != std::end(Accents));
}
}  // namespace

Json EncodeStyles(const Styles& settings) {
    Json result{{"enabled", settings.enabled}};
    for (const auto& state : States) {
        const auto& style = settings.*state.style;
        result[state.key] = {{"accent", style.accent}, {"color", style.color}, {"opacity", style.opacity},
            {"blurRadius", style.blurRadius}, {"showPeek", style.showPeek}, {"showLine", style.showLine}};
    }
    return result;
}

bool DecodeStyles(const Json& data, Styles& out) {
    if (!data.is_object() || data.size() != std::size(States) + 1 ||
        !data.contains("enabled") || !data["enabled"].is_boolean()) return false;
    Styles next;
    next.enabled = data["enabled"];
    for (const auto& state : States) {
        const auto row = data.find(state.key);
        if (row == data.end() || !ReadStyle(*row, next.*state.style, state.style == &Styles::desktop)) return false;
    }
    out = std::move(next);
    return true;
}

std::string TranslucentTBSettings(const Styles& settings, bool fullscreen) {
    Json config{{"hide_tray", true}, {"disable_saving", true}, {"verbosity", "off"}, {"copy_dlls", false}};
    for (const auto& state : States) {
        if (!state.appearance) continue;
        // TTB categorises windows using IsZoomed. A foreground F11 window
        // can instead match visible, or sit above another maximized window.
        const bool windowState = state.style == &Styles::visible || state.style == &Styles::maximized;
        const auto& style = fullscreen && windowState && settings.fullscreen.accent != "inherit"
            ? settings.fullscreen : settings.*state.style;
        const bool enabled = style.accent != "inherit";
        constexpr char Hex[] = "0123456789ABCDEF";
        const unsigned alpha = (std::min(style.opacity, 100u) * 255 + 50) / 100;
        // TranslucentTB uses #RRGGBBAA, including for acrylic tint.
        auto& row = config[state.appearance];
        row = {{"accent", enabled ? style.accent : "clear"}, {"color", style.color + Hex[alpha >> 4] + Hex[alpha & 15]},
               {"show_peek", style.showPeek}, {"show_line", style.showLine}, {"blur_radius", style.blurRadius}};
        if (state.style != &Styles::desktop) row["enabled"] = enabled;
    }
    return config.dump(2);
}
}  // namespace lume::taskbar
