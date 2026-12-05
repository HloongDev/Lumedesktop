#include "core/calendar/calendar_preferences_codec.h"
#include "core/settings/json_settings_codec.h"
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
using namespace lume::calendar;
void Expect(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
std::string Replace(std::string text, const std::string& from, const std::string& to) {
    const auto position = text.find(from);
    Expect(position != std::string::npos, "mutation fixture exists");
    text.replace(position,from.size(),to);
    return text;
}
void RoundTripAndKeyOrder() {
    CalendarPreferencesCodec codec;
    Preferences p; p.enabled = true; p.theme = Theme::Split; p.locked = true; p.boardView = BoardView::Week;
    p.ActiveAppearance() = {Material::FrostedGlass,{0x123abc,16},{0xaabbcc,0},{0x101112,255}};
    p.appearances[2] = {Material::LiquidGlass,{0x102030,180},{0xbbaa00,255},{0x112233,100}};
    p.appearances[3] = {Material::LiquidGlass,{0xff0000,255},{0x00ff00,255},{0x0000ff,255}};
    p.profiles[0] = {-32768,32767,320,240,true}; p.profiles[1] = {400,-200,1440,720,true};
    p.profiles[2] = {90,120,560,300,true}; p.profiles[3] = {30,40,320,320,true};
    std::string encoded;
    Expect(codec.Encode(p,encoded), "valid preferences encode");
    Expect(encoded.find("\"version\":6") != std::string::npos && encoded.find("schemaVersion") == std::string::npos,
        "calendar owns independent version 6 format");
    {
        Preferences original;
        original.profiles[0] = {1,2,820,500,true};
        original.profiles[1] = {3,4,640,400,true};
        original.profiles[2] = {5,6,480,260,true};
        original.appearances[2].material = Material::FrostedGlass;
        std::string current; Expect(codec.Encode(original,current), "old sizes encode");
        Preferences upgraded, kept;
        Expect(codec.Decode(Replace(current,"\"version\":6","\"version\":3"),upgraded) &&
            upgraded.profiles[0].width == 320 && upgraded.profiles[0].height == 152 &&
            upgraded.profiles[0].x == 1 && upgraded.profiles[1].width == 640 && upgraded.profiles[3].width == 820,
            "version 3 calendars retain their 1.1.5 display geometry");
        Expect(codec.Decode(Replace(current,"\"version\":6","\"version\":4"),upgraded) &&
            upgraded.profiles[2].width == 320 && upgraded.profiles[2].height == 152 &&
            upgraded.profiles[2].x == 5 && upgraded.appearances[2].material == Material::FrostedGlass,
            "version 4 calendars retain their 1.1.5 display geometry and material");
        Expect(codec.Decode(current,kept) && kept.profiles[0].width == 820, "explicit current sizes are kept");
    }
    {
        Preferences saved;
        saved.enabled = true;
        saved.theme = Theme::Tile;
        saved.profiles[0] = {24,80,320,152,true};
        saved.profiles[4] = {-500,50,152,152,true};
        saved.ActiveAppearance().material = Material::Solid;
        std::string bytes;
        Preferences restored;
        Expect(codec.Encode(saved,bytes) && codec.Decode(bytes,restored) && restored.enabled &&
            restored.profiles[0].width == 320 && restored.profiles[0].height == 152 &&
            restored.Active()->width == 152 && restored.Active()->height == 152 &&
            restored.Active()->x == -500 && restored.Active()->y == 50 &&
            restored.MaterialChoice() == Material::Solid,
            "1.1.5 saved strip and square sizes remain valid with the larger new defaults");
    }
    Expect(encoded.find("#123abc10") != std::string::npos && encoded.find("#aabbcc00") != std::string::npos,
        "colors persist in canonical RGBA format");
    Preferences decoded;
    Expect(codec.Decode(encoded,decoded) && decoded.enabled && decoded.theme == p.theme &&
        decoded.MaterialChoice() == p.MaterialChoice() && decoded.locked && decoded.boardView == p.boardView &&
        decoded.TextColor().alpha == 16 && decoded.HighlightColor().alpha == 0 &&
        decoded.profiles[0].x == -32768 && decoded.profiles[0].height == 240 &&
        decoded.Active()->width == 1440 && decoded.Active()->height == 720, "round trip preserves independent preferences");
    decoded.theme = Theme::Island;
    Expect(decoded.Active()->width == 560 && decoded.MaterialChoice() == Material::LiquidGlass &&
        decoded.TextColor().alpha == 180 && decoded.HighlightColor().rgb == 0xbbaa00 && decoded.PanelColor().alpha == 100,
        "island geometry and colors survive reopen independently");
    decoded.theme = Theme::Todo;
    Expect(decoded.Active()->height == 320 && decoded.PanelColor().rgb == 0x0000ff &&
        decoded.MaterialChoice() == Material::LiquidGlass, "new to-do profile retains its own square geometry and appearance");
}
void LegacyMigration() {
    CalendarPreferencesCodec codec;
    Preferences decoded;
    const std::string ordered = R"({"profiles":{"split":{"hasPosition":true,"height":700,"width":900,"y":-1,"x":3},"spacious":{"width":820,"height":500,"x":1,"y":2,"hasPosition":false}},"locked":true,"highlightColor":"#0A84ffFF","textColor":"#AbCdEf08","material":"frosted-glass","theme":"split","enabled":false,"version":1})";
    Expect(codec.Decode(ordered,decoded) && decoded.Active()->x == 3 && decoded.TextColor().rgb == 0xabcdef &&
        decoded.TextColor().alpha == 8 && decoded.HighlightColor().alpha == 255, "all object keys accept reordered input");
    Expect(decoded.profiles[2].width==320&&decoded.profiles[2].height==152&&decoded.appearances[2].highlightColor.rgb==0xff453a,
        "legacy two-profile files retain their old island defaults");
    Expect(decoded.profiles[4].width==152&&decoded.profiles[4].height==152,
        "profiles absent from a legacy file retain their 1.1.5 display defaults");
    const std::string squareV1 = R"({"version":1,"enabled":true,"theme":"spacious","material":"solid","textColor":"#ffffff","highlightColor":"#0a84ff","locked":false,"profiles":{"spacious":{"x":10,"y":20,"width":320,"height":320,"hasPosition":true},"split":{"x":30,"y":40,"width":640,"height":320,"hasPosition":true}}})";
    Expect(codec.Decode(squareV1,decoded) && decoded.profiles[0].width == 320 && decoded.profiles[0].height == 240 &&
        decoded.profiles[1].height == 320 && decoded.profiles[3].height == 320,
        "v1 minimum square migrates once while unrelated sizes stay unchanged");
    const std::string v2 = R"({"version":2,"enabled":true,"theme":"island","material":"liquid-glass","textColor":"#123abc10","highlightColor":"#aabbcc00","panelColor":"#010203","islandTextColor":"#102030b4","islandHighlightColor":"#bbaa00","islandPanelColor":"#11223364","locked":true,"boardView":"month","profiles":{"spacious":{"x":10,"y":20,"width":320,"height":320,"hasPosition":true},"split":{"x":30,"y":40,"width":640,"height":420,"hasPosition":true},"island":{"x":90,"y":120,"width":560,"height":300,"hasPosition":true}}})";
    Expect(codec.Decode(v2,decoded) && decoded.theme == Theme::Island && decoded.boardView == BoardView::Month &&
        decoded.profiles[0].height == 320 && decoded.profiles[3].x == 30 && decoded.profiles[3].height == 420 &&
        decoded.Active()->width == 560 && decoded.TextColor().alpha == 180 &&
        decoded.HighlightColor().rgb == 0xbbaa00 && decoded.PanelColor().alpha == 100,
        "v2 keeps island colors and intentionally square geometry, and copies split geometry for to-do");
    for (std::size_t i = 0; i < 4; ++i) { const auto& appearance = decoded.appearances[i];
        Expect(appearance.material == Material::LiquidGlass,"the styles of that time inherit the legacy material"); }
    for (const auto theme : {Theme::Spacious,Theme::Split,Theme::Todo}) {
        decoded.theme = theme;
        Expect(decoded.TextColor().rgb == 0x123abc && decoded.TextColor().alpha == 16 &&
            decoded.HighlightColor().rgb == 0xaabbcc && decoded.HighlightColor().alpha == 0 &&
            decoded.PanelColor().rgb == 0x010203, "the three other styles inherit the legacy shared colors");
    }
    std::string migrated;
    Expect(codec.Encode(decoded,migrated) && migrated.find("\"version\":6") != std::string::npos &&
        codec.Decode(migrated,decoded) && decoded.theme == Theme::Todo && decoded.PanelColor().rgb == 0x010203,
        "legacy migration is written and read in version 6");
    Expect(codec.Decode(ordered + std::string(8192-ordered.size(),' '),decoded), "exactly 8192 bytes accepted");
}
void StrictRejectionAndPreservedOutput() {
    CalendarPreferencesCodec codec; std::string valid;
    Preferences fixture; fixture.ActiveAppearance().material = Material::FrostedGlass;
    fixture.profiles[0].width = 320;
    fixture.profiles[0].height = 152;
    Expect(codec.Encode(fixture,valid), "encode default fixture");
    std::vector<std::string> invalid = {
        valid.substr(0,valid.size()-1), valid + "x", "x" + valid, valid + ",", "{}", "[]",
        valid + std::string(8193-valid.size(),' '),
        Replace(valid,"\"version\":6","\"version\":7"),
        Replace(valid,"\"version\":6","\"schemaVersion\":1"),
        Replace(valid,"\"version\":6","\"version\":6,\"version\":6"),
        Replace(valid,"\"version\":6,",""),
        Replace(valid,"\"enabled\":false","\"enabled\":\"false\""),
        Replace(valid,"\"enabled\":false,",""),
        Replace(valid,"\"theme\":\"spacious\"","\"theme\":\"other\""),
        Replace(valid,"\"profiles\":","\"islandTextColor\":\"#ffffff\",\"profiles\":"),
        Replace(valid,"\"theme\":\"spacious\",",""),
        Replace(valid,"\"material\":\"frosted-glass\"","\"material\":\"frostedGlass\""),
        Replace(valid,"\"material\":\"frosted-glass\",",""),
        Replace(valid,"\"textColor\":\"#ffffff\"","\"textColor\":123"),
        Replace(valid,"\"textColor\":\"#ffffff\",",""),
        Replace(valid,"\"highlightColor\":\"#0a84ff\",",""),
        Replace(valid,",\"panelColor\":\"#2c2c2e\"",""),
        Replace(valid,"\"locked\":false,",""),
        Replace(valid,"\"boardView\":\"all\"","\"boardView\":\"year\""),
        Replace(valid,"\"locked\":false","\"locked\":0"),
        Replace(valid,"\"x\":0","\"x\":2147483648"),
        Replace(valid,"\"x\":0","\"x\":-2147483649"),
        Replace(valid,"\"x\":0","\"x\":32768"),
        Replace(valid,"\"y\":0","\"y\":-32769"),
        Replace(valid,"\"width\":320","\"width\":1441"),
        Replace(valid,"\"height\":152","\"height\":151"),
        Replace(valid,"\"x\":0","\"x\":00"),
        Replace(valid,"\"x\":0","\"x\":1.0"),
        Replace(valid,"\"x\":0","\"x\":1e2"),
        Replace(valid,"\"x\":0","\"x\":true"),
        Replace(valid,"\"x\":0","\"x\":0,\"x\":0"),
        Replace(valid,"\"x\":0,",""),
        Replace(valid,"\"hasPosition\":false","\"hasPosition\":false,\"extra\":0"),
        Replace(valid,",\"hasPosition\":false",""),
        Replace(valid,"\"split\":","\"spacious\":"),
        Replace(valid,"\"split\":","\"other\":"),
        Replace(valid,"\"profiles\":{","\"profiles\":{\"other\":{},"),
        Replace(valid,"\"version\":6","\"version\":6,\"extra\":0"),
        Replace(valid,"#ffffff","#fff"),
        Replace(valid,"#ffffff","#ffffffzz"),
        Replace(valid,"#ffffff","#ffff\\u0066f")
    };
    const auto profileStart = valid.find(",\"split\":");
    auto missingProfile = valid.substr(0,profileStart) + "}}";
    invalid.push_back(missingProfile);
    for (const auto& text : invalid) {
        Preferences out; out.enabled = true; out.profiles[0].x = 123;
        Expect(!codec.Decode(text,out), "malformed, unsupported, incomplete or oversized JSON rejected");
        Expect(out.enabled && out.profiles[0].x == 123, "decode failure leaves output untouched");
    }
    for (int kind = 0; kind < 5; ++kind) {
        Preferences p;
        if (kind == 0) p.theme = static_cast<Theme>(-1);
        if (kind == 1) p.appearances[3].material = static_cast<Material>(9);
        if (kind == 2) p.appearances[2].textColor.alpha = -1;
        if (kind == 3) p.profiles[1].height = 721;
        if (kind == 4) p.appearances[1].highlightColor.rgb = 0x1000000;
        std::string out = "keep";
        Expect(!codec.Encode(p,out) && out == "keep", "encode failure preserves output");
    }
}
void ClockSchemaRegression() {
    lume::settings::JsonSettingsCodec codec;
    lume::settings::SettingsSnapshot p;
    std::string encoded;
    Expect(codec.Encode(p,encoded) && encoded.rfind("{\"schemaVersion\":3,\"clock\":",0) == 0,
        "clock encoder remains schema 3");
    Expect(codec.Decode(encoded,p), "clock schema 3 still decodes");
    Expect(!codec.Decode(Replace(encoded,"\"schemaVersion\":3","\"schemaVersion\":3,\"schemaVersion\":3"),p),
        "clock parser still rejects duplicate keys");
    Expect(codec.Decode(R"({"schemaVersion":2,"clock":{"enabled":true,"x":-3,"y":2,"opacity":50,"style":"mond"},"widgets":[]})",p)
        && p.clock.Active().x == -3 && p.clock.Active().alpha == 128, "clock legacy migration behavior preserved");
}
}
int main() { RoundTripAndKeyOrder(); LegacyMigration(); StrictRejectionAndPreservedOutput(); ClockSchemaRegression(); }
