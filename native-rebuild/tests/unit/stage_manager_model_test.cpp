#include "core/stage_manager/stage_manager_model.h"
#include "core/stage_manager/stage_manager_store.h"
#include "core/ui/page_bridge.h"

#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

namespace {

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

class MemoryFileStore final : public lume::settings::IFileStore {
public:
    bool Read(const std::string& path, std::string& out) const override {
        const auto it = files_.find(path);
        if (it == files_.end()) return false;
        out = it->second;
        return true;
    }
    bool ReadBounded(const std::string& path, std::size_t limit, std::string& out) const override {
        const auto it = files_.find(path);
        if (it == files_.end() || it->second.size() > limit) return false;
        out = it->second;
        return true;
    }
    bool Exists(const std::string& path) const override {
        return files_.find(path) != files_.end();
    }
    bool Write(const std::string& path, const std::string& value) override {
        files_[path] = value;
        return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        const auto it = files_.find(from);
        if (it == files_.end()) return false;
        files_[to] = std::move(it->second);
        files_.erase(it);
        return true;
    }
    bool Remove(const std::string& path) override {
        files_.erase(path);
        return true;
    }

private:
    std::map<std::string, std::string> files_;
};

void TestPreferencesCodec() {
    using namespace lume::stage_manager;
    Preferences prefs;
    prefs.enabled = true;
    prefs.side = Side::Right;
    prefs.stripWidth = 220;
    prefs.maxCards = 6;
    prefs.grouping = Grouping::ByWindow;
    prefs.minimizeInactive = false;
    prefs.autoHideOnOverlap = false;
    prefs.livePreview = true;
    prefs.screen = 2;
    prefs.screenIdentity = "DISPLAY-2";
    prefs.excludedExecutables = {"notepad.exe", "C:\\Games\\Demo.exe"};

    std::string encoded;
    Check(EncodePreferences(prefs, encoded), "encode valid preferences");

    Preferences decoded;
    Check(DecodePreferences(encoded, decoded), "decode valid preferences");
    Check(decoded.enabled == true, "decoded enabled");
    Check(decoded.side == Side::Right, "decoded side");
    Check(decoded.stripWidth == 220, "decoded stripWidth");
    Check(decoded.maxCards == 6, "decoded maxCards");
    Check(decoded.grouping == Grouping::ByWindow, "decoded grouping");
    Check(decoded.minimizeInactive == false, "decoded minimizeInactive");
    Check(decoded.autoHideOnOverlap == false, "decoded autoHideOnOverlap");
    Check(decoded.livePreview == true, "decoded livePreview");
    Check(decoded.screen == 2, "decoded screen");
    Check(decoded.screenIdentity == "DISPLAY-2", "decoded screenIdentity");
    Check(decoded.excludedExecutables.size() == 2, "decoded excludedExecutables");

    Preferences invalid = prefs;
    invalid.stripWidth = 80;
    Check(!Valid(invalid), "reject out-of-range stripWidth");

    Preferences rejected;
    Check(!DecodePreferences("{bad json", rejected), "reject corrupted json");
    Check(!DecodePreferences("{\"version\":2,\"enabled\":true}", rejected), "reject wrong version");

    // Legacy v1 keys (material, reserveWorkArea) should be ignored gracefully without failing decode.
    Preferences legacyDecoded;
    Check(DecodePreferences(
              "{\"version\":1,\"enabled\":true,\"side\":\"left\",\"stripWidth\":204,\"maxCards\":4,"
              "\"grouping\":\"app\",\"minimizeInactive\":true,\"material\":\"liquid-glass\",\"reserveWorkArea\":true}",
              legacyDecoded),
          "decode legacy preferences safely");
    Check(legacyDecoded.enabled == true && legacyDecoded.stripWidth == 204 && legacyDecoded.maxCards == 4 &&
              legacyDecoded.autoHideOnOverlap == true && legacyDecoded.livePreview == false,
          "preserve valid fields when ignoring legacy keys");
}

void TestGroupingAndTransitions() {
    using namespace lume::stage_manager;
    Preferences prefs;
    prefs.enabled = true;
    prefs.grouping = Grouping::ByApp;
    prefs.excludedExecutables = {"ignored.exe"};

    StageManagerModel model;
    std::vector<WindowEntry> windows = {
        {101, "C:\\Apps\\Code.exe", "VS Code - A", false},
        {102, "C:\\Apps\\Code.exe", "VS Code - B", false},
        {201, "C:\\Apps\\Edge.exe", "Docs", false},
        {301, "C:\\Apps\\Spotify.exe", "Music", true},
        {401, "C:\\Apps\\Ignored.exe", "Hidden App", false},
    };

    model.SyncWindows(101, windows, 1000, prefs);
    Check(model.ActiveGroupId() == "app:c:\\apps\\code.exe", "active group is Code");
    Check(model.Groups().size() == 3, "excluded app removed and Code windows grouped");
    Check(model.SidebarCount() == 2, "sidebar has Edge and Spotify");

    const auto planClassic = model.PlanActivation("app:c:\\apps\\edge.exe", true);
    Check(planClassic.activateHandles.size() == 1 && planClassic.activateHandles[0] == 201, "activate Edge");
    Check(planClassic.minimizeHandles.size() == 2, "minimize both non-minimized Code windows");

    const auto planFocusOnly = model.PlanActivation("app:c:\\apps\\edge.exe", false);
    Check(planFocusOnly.activateHandles.size() == 1 && planFocusOnly.activateHandles[0] == 201, "focus Edge");
    Check(planFocusOnly.minimizeHandles.empty(), "do not minimize when minimizeInactive=false");

    // Switching to ByWindow splits Code into two separate groups.
    prefs.grouping = Grouping::ByWindow;
    model.SyncWindows(101, windows, 2000, prefs);
    Check(model.Groups().size() == 4, "ByWindow creates 4 groups");
    Check(model.SidebarCount() == 3, "ByWindow leaves 3 sidebar cards");

    // Closing Edge removes it cleanly.
    windows.erase(windows.begin() + 2);
    model.SyncWindows(101, windows, 3000, prefs);
    Check(model.Groups().size() == 3, "closed window pruned");
}

void TestStoreRecovery() {
    using namespace lume::stage_manager;
    MemoryFileStore files;
    StageManagerStore store("stage-manager.json", files);

    Preferences initial;
    Check(store.Load(initial) == LoadStatus::Fresh, "fresh store");

    initial.enabled = true;
    initial.side = Side::Right;
    Check(store.Save(initial), "save first snapshot");

    // Corrupt primary after saving a second snapshot so backup exists.
    initial.stripWidth = 240;
    Check(store.Save(initial), "save second snapshot creating backup");
    files.Write("stage-manager.json", "{corrupted");

    Preferences recovered;
    Check(store.Load(recovered) == LoadStatus::Recovered, "recover from backup");
    Check(recovered.enabled && recovered.side == Side::Right, "recovered previous valid preferences");
}

void TestPageBridgeCommands() {
    using lume::ui::PageCommand;
    using lume::ui::ParsePageCommand;
    Check(ParsePageCommand(L"v1|stageManager|enabled|true") == PageCommand::StageManagerEnable, "parse enable");
    Check(ParsePageCommand(L"v1|stageManager|enabled|false") == PageCommand::StageManagerDisable, "parse disable");
    Check(ParsePageCommand(L"v1|stageManager|side|right") == PageCommand::StageManagerSideRight, "parse side");
    Check(ParsePageCommand(L"v1|stageManager|grouping|window") == PageCommand::StageManagerGroupByWindow, "parse grouping");
    Check(ParsePageCommand(L"v1|stageManager|minimizeInactive|false") == PageCommand::StageManagerMinimizeInactiveOff, "parse minimizeInactive");
    Check(ParsePageCommand(L"v1|stageManager|autoHideOnOverlap|false") == PageCommand::StageManagerAutoHideOff, "parse autoHideOnOverlap");
    Check(ParsePageCommand(L"v1|stageManager|livePreview|true") == PageCommand::StageManagerLivePreviewOn, "parse livePreview");
    Check(ParsePageCommand(L"v1|stageManager|width|200") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::StageManagerWidthFirst) + 60),
          "parse width");
    Check(ParsePageCommand(L"v1|stageManager|width|999") == PageCommand::Invalid, "reject invalid width");
    Check(ParsePageCommand(L"v1|stageManager|maxCards|5") ==
              static_cast<PageCommand>(static_cast<int>(PageCommand::StageManagerMaxCardsFirst) + 2),
          "parse maxCards");
    Check(ParsePageCommand(L"v1|stageManager|maxCards|9") == PageCommand::Invalid, "reject invalid maxCards");
    Check(ParsePageCommand(L"v1|stageManager|reset") == PageCommand::StageManagerReset, "parse reset");
}

}  // namespace

int main() {
    TestPreferencesCodec();
    TestGroupingAndTransitions();
    TestStoreRecovery();
    TestPageBridgeCommands();
    return 0;
}
