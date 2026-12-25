#include "core/dynamic_island/custom_widget.h"
#include "platform/windows/dynamic_island/custom_widget_source.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}

void WriteTextFile(const std::filesystem::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    Require(out.is_open(), "open temp file for write");
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
}

}  // namespace

int main() {
    using lume::dynamic_island::CustomWidgetLevel;
    using lume::dynamic_island::ParseCustomWidgetJson;
    using lume::platform::windows::CustomWidgetSource;

    // 1. Valid multi-item JSON with levels, alwaysVisible, and pollMs clamping.
    const auto parsed = ParseCustomWidgetJson(R"({
        "alwaysVisible": false,
        "pollMs": 120,
        "items": [
            { "label": "  Alpha\t", "text": "83%\nok", "level": "ok" },
            { "label": "Beta", "text": "18%", "level": "WARN" },
            { "label": "Gamma", "text": "7%", "level": "alert" },
            { "label": "", "text": "   " },
            { "label": "Delta", "text": "42%", "level": "unknown" }
        ]
    })");
    Require(!parsed.Empty(), "valid json should parse");
    Require(!parsed.alwaysVisible, "alwaysVisible false should be respected");
    Require(parsed.pollMs == 500, "pollMs below min should clamp to 500");
    Require(parsed.items.size() == 4, "blank item should be skipped");
    Require(parsed.items[0].label == "Alpha", "label should trim whitespace");
    Require(parsed.items[0].text == "83% ok", "text should normalize newline to space");
    Require(parsed.items[0].level == CustomWidgetLevel::Ok, "ok level");
    Require(parsed.items[1].level == CustomWidgetLevel::Warn, "warn level case-insensitive");
    Require(parsed.items[2].level == CustomWidgetLevel::Alert, "alert level");
    Require(parsed.items[3].level == CustomWidgetLevel::Ok, "unknown level defaults to ok");

    // 2. PollMs upper clamp & max items cap (6).
    const auto capped = ParseCustomWidgetJson(R"({
        "pollMs": 999999,
        "items": [
            {"label":"1"},{"label":"2"},{"label":"3"},
            {"label":"4"},{"label":"5"},{"label":"6"},{"label":"7"}
        ]
    })");
    Require(capped.alwaysVisible, "alwaysVisible defaults to true");
    Require(capped.pollMs == 60000, "pollMs above max should clamp to 60000");
    Require(capped.items.size() == 6, "items capped to 6");

    // 3. Invalid, empty, missing items, non-object, oversized inputs.
    Require(ParseCustomWidgetJson("").Empty(), "empty input");
    Require(ParseCustomWidgetJson("{broken").Empty(), "malformed json");
    Require(ParseCustomWidgetJson("[]").Empty(), "array root rejected");
    Require(ParseCustomWidgetJson("{}").Empty(), "missing items rejected");
    Require(ParseCustomWidgetJson(R"({"items":[]})").Empty(), "empty items rejected");
    Require(ParseCustomWidgetJson(std::string(70000, ' ')).Empty(), "oversized payload rejected");

    // 4. UTF-8 safe truncation: a 3-byte label beyond the 64-byte cap must cut
    //    back to a whole-character boundary (21 * 3 = 63 bytes, never mid-char).
    std::string longLabel;
    for (int i = 0; i < 30; ++i) longLabel.append("\xE4\xB8\xAD");  // U+4E2D
    const auto truncated = ParseCustomWidgetJson("{\"items\":[{\"label\":\"" + longLabel + "\"}]}");
    Require(truncated.items.size() == 1, "truncation sample parses");
    Require(truncated.items[0].label.size() == 63, "utf-8 truncation lands on a character boundary");

    // 5. File polling lifecycle: missing -> valid -> updated -> invalid -> deleted.
    const auto tempDir = std::filesystem::temp_directory_path() / "lume_custom_widget_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);  // start clean even after a failed run
    std::filesystem::create_directories(tempDir);
    const auto tempFile = tempDir / "custom-widget.json";
    std::filesystem::remove(tempFile, ec);

    CustomWidgetSource source;
    source.SetPath(tempFile.wstring());
    Require(!source.Poll(true), "missing file initially produces no change");
    Require(!source.Active(), "missing file stays hidden");

    WriteTextFile(tempFile, R"({"items":[{"label":"Node","text":"OK","level":"ok"}]})");
    Require(source.Poll(true), "creating valid file triggers change");
    Require(source.Active(), "source becomes active");
    Require(source.State().items.size() == 1 && source.State().items[0].label == "Node", "parsed item matches");

    WriteTextFile(tempFile, R"({"items":[{"label":"Node","text":"LOW","level":"alert"}]})");
    Require(source.Poll(true), "updating file triggers change");
    Require(source.Active() && source.State().items[0].level == CustomWidgetLevel::Alert, "updated level matches");

    WriteTextFile(tempFile, "{invalid");
    Require(source.Poll(true), "corrupting file clears active state");
    Require(!source.Active(), "invalid json hides widget");

    WriteTextFile(tempFile, R"({"items":[{"label":"Back","text":"99%","level":"ok"}]})");
    Require(source.Poll(true), "restoring valid json reactivates widget");
    Require(source.Active(), "restored widget active");

    // 6. A transient read failure (the file held by an exclusive handle, as during
    //    an atomic rewrite) must preserve the last good state, not hide the widget.
    HANDLE lock = CreateFileW(tempFile.wstring().c_str(), GENERIC_READ, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Require(lock != INVALID_HANDLE_VALUE, "lock file for transient-failure test");
    Require(!source.Poll(true), "locked read is reported as no change");
    Require(source.Active() && source.State().items[0].label == "Back",
            "transient read failure preserves the previous state");
    CloseHandle(lock);

    std::filesystem::remove(tempFile, ec);
    Require(source.Poll(true), "deleting file triggers change");
    Require(!source.Active(), "deleted file hides widget");
    std::filesystem::remove_all(tempDir, ec);

    std::printf("PASS: lume-custom-widget-test\n");
    return 0;
}
