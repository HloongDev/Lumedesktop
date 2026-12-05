#pragma once

#include <array>
#include <cstddef>
#include <string_view>

namespace lume::clock {
// From AnalogClassic on they are square card clocks. CityCard shows the time,
// the time zone's city and the date.
// SevenSegment and Pixel are retired: their slots stay so that saved profiles
// keep their places, and a clock still set to one of them shows Simple.
enum class Style { Welfare, Mond, InsideDream, SevenSegment, Pixel, Simple, LargeDate,
                   AnalogClassic, DigitalCard, AnalogMinimal, AnalogSquare, CityCard };
constexpr std::size_t kStyleCount = 12;
constexpr int kMaterialNone = 0;
constexpr int kMaterialLiquid = 1;
constexpr int kMaterialFrosted = 2;
struct Appearance {
    int x = 789;
    int y = 348;
    int scale = 100;
    int color = 0xffffff;
    int alpha = 255;
    bool customColor = false;
    bool locked = false;
    int material = kMaterialNone;
    bool legacySize = false;
};
// Create asks for another time widget; like OpenSettings it is answered by
// the widget's session, not its controller.
enum class ActionType { Enable, SelectStyle, Scale, Position, Color, Lock, Reset, Center, OpenSettings, Material, CenterHorizontal, Create };
struct Action { ActionType type; int value = 0; int secondary = 0; };
using Profiles = std::array<Appearance, kStyleCount>;
constexpr std::size_t Index(Style style) { return static_cast<std::size_t>(style); }
constexpr bool IsCard(Style style) { return Index(style) >= Index(Style::AnalogClassic) && Index(style) < kStyleCount; }
constexpr bool Retired(Style style) { return style == Style::SevenSegment || style == Style::Pixel; }
// The style shown for a saved one. Names still parse to their own slot: the
// settings file lists a profile under every name, retired ones included.
constexpr Style Shown(Style style) { return Retired(style) ? Style::Simple : style; }
constexpr bool ShowsSeconds(Style style) {
    return style == Style::Simple || style == Style::LargeDate ||
        style == Style::AnalogClassic || style == Style::AnalogMinimal || style == Style::AnalogSquare;
}
constexpr bool ValidMaterial(Style style, int material) {
    return Index(style) < kStyleCount && material >= kMaterialNone && material <= kMaterialFrosted;
}
inline bool ValidStyle(std::string_view value) {
    return value == "welfare" || value == "mond" || value == "insideDream" || value == "sevenSegment" ||
        value == "pixel" || value == "simple" || value == "largeDate" || value == "analogClassic" ||
        value == "digitalCard" || value == "analogMinimal" || value == "analogSquare" || value == "cityCard";
}
inline Profiles DefaultProfiles() {
    return {{{789,348,100,0xffffff,255,false,false,kMaterialLiquid}, {532,288,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,220,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}, {660,348,100,0xffffff,255,false,false,kMaterialLiquid},
             {660,348,100,0xffffff,255,false,false,kMaterialLiquid}}};
}
inline Style ParseStyle(std::string_view value) {
    return value == "mond" ? Style::Mond : value == "insideDream" ? Style::InsideDream :
        value == "sevenSegment" ? Style::SevenSegment : value == "pixel" ? Style::Pixel :
        value == "simple" ? Style::Simple : value == "largeDate" ? Style::LargeDate :
        value == "analogClassic" ? Style::AnalogClassic : value == "digitalCard" ? Style::DigitalCard :
        value == "analogMinimal" ? Style::AnalogMinimal : value == "analogSquare" ? Style::AnalogSquare :
        value == "cityCard" ? Style::CityCard : Style::Welfare;
}
inline const char* StyleName(Style style) {
    return style == Style::Mond ? "mond" : style == Style::InsideDream ? "insideDream" :
        style == Style::SevenSegment ? "sevenSegment" : style == Style::Pixel ? "pixel" :
        style == Style::Simple ? "simple" : style == Style::LargeDate ? "largeDate" :
        style == Style::AnalogClassic ? "analogClassic" : style == Style::DigitalCard ? "digitalCard" :
        style == Style::AnalogMinimal ? "analogMinimal" : style == Style::AnalogSquare ? "analogSquare" :
        style == Style::CityCard ? "cityCard" : "welfare";
}
inline bool ValidAppearance(const Appearance& value) {
    return value.x >= -32768 && value.x <= 32767 && value.y >= -32768 && value.y <= 32767 &&
        value.scale >= 50 && value.scale <= 300 && value.scale % 10 == 0 &&
        value.color >= 0 && value.color <= 0xffffff && value.alpha >= 0 && value.alpha <= 255 &&
        value.material >= kMaterialNone && value.material <= kMaterialFrosted;
}
}  // namespace lume::clock
