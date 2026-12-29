#include "core/dock/dock_model.h"
#include <string_view>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
void Expect(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

std::string PathKey(std::string_view value) {
    std::string key(value);
    for (auto& c : key)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return key;
}

const lume::dock::Item* Find(const std::vector<lume::dock::Item>& items, lume::dock::Kind kind) {
    const auto found = std::find_if(items.begin(), items.end(),
        [kind](const auto& item) { return item.kind == kind; });
    return found == items.end() ? nullptr : &*found;
}

void TestExplorerFoldersShareOneIcon() {
    using namespace lume;
    const std::string explorerExe = R"(C:\Windows\explorer.exe)";
    const auto pathKey = PathKey;
    // RunningApps() collapses every open folder into one Explorer program
    // group. Each folder stays a separate handle in that group.
    const dock::RunningApp explorer{explorerExe, "Windows Explorer", false, 0x300, {0x100, 0x200, 0x300}};
    const auto items = dock::DockItems({explorerExe}, {explorerExe}, {explorer}, pathKey,
                                       false, 0, {}, false, false, false);
    const auto* pinned = Find(items, dock::Kind::Pinned);
    Expect(pinned && pinned->running, "a pinned File Explorer icon represents the folder group");
    Expect(pinned->windowCount == 3, "the pinned icon carries the number of open folder windows");
    Expect(pinned->window == 0, "the pinned icon keeps showing its own icon instead of a window");
}

void TestPinIdentityStillMatchesExplorerGroup() {
    using namespace lume;
    const std::string explorerExe = R"(C:\Windows\explorer.exe)";
    const auto pathKey = PathKey;
    // Explorer has no process AppUserModelID once folders are resolved; pins
    // that carry the shell ID fall back to the executable.
    const dock::RunningApp explorer{explorerExe, "Windows Explorer", false, 0x300, {0x100, 0x200}};
    const auto items = dock::DockItems({explorerExe}, {explorerExe}, {explorer}, pathKey,
                                       false, 0, {}, false, false, false, {"Microsoft.Windows.Explorer"});
    const auto* pinned = Find(items, dock::Kind::Pinned);
    Expect(pinned && pinned->running, "the shell-ID pin still joins the anonymous Explorer group");
    Expect(pinned->windowCount == 2, "the shell-ID pin carries the folder count");
    Expect(pinned->runningProgram == explorerExe, "the matched group reports its running program");
}

void TestRunningExplorerIconCarriesCount() {
    using namespace lume;
    const std::string explorerExe = R"(C:\Windows\explorer.exe)";
    const auto pathKey = PathKey;
    const dock::RunningApp explorer{explorerExe, "Windows Explorer", false, 0x300, {0x100, 0x200, 0x300}};
    const auto items = dock::DockItems({}, {}, {explorer}, pathKey, false, 0, {}, false, true, true);
    const auto* running = Find(items, dock::Kind::Running);
    Expect(running && running->running, "unpinned Explorer appears once in the running section");
    Expect(running->windowCount == 3, "the running icon carries the folder count");
    Expect(running->window == 0x300, "running preview uses the front window");
}

void TestSingleWindowAndAnimationTargets() {
    using namespace lume;
    const std::string explorerExe = R"(C:\Windows\explorer.exe)";
    const auto pathKey = PathKey;
    const dock::RunningApp single{explorerExe, "Windows Explorer", false, 0x100, {0x100}};
    const auto singleItems = dock::DockItems({explorerExe}, {explorerExe}, {single}, pathKey,
                                             false, 0, {}, false, false, false);
    const auto* pinned = Find(singleItems, dock::Kind::Pinned);
    Expect(pinned && pinned->running && pinned->windowCount == 1, "one open folder counts as one window");

    dock::Preferences prefs;
    prefs.pinned = {explorerExe};
    prefs.lumeVisible = false;
    prefs.showRunning = false;
    prefs.animation = true;
    const dock::RunningApp group{explorerExe, "Windows Explorer", false, 0x300, {0x100, 0x200, 0x300}};
    const auto items = dock::DockItemsFor(prefs, {explorerExe}, {group}, pathKey);
    pinned = Find(items, dock::Kind::Pinned);
    Expect(pinned && pinned->animationWindows.size() == 3, "every folder window participates in minimize animation");
    Expect(pinned->windowCount == 3, "the count survives DockItemsFor");
}
}

int main() {
    TestExplorerFoldersShareOneIcon();
    TestPinIdentityStillMatchesExplorerGroup();
    TestRunningExplorerIconCarriesCount();
    TestSingleWindowAndAnimationTargets();
    std::cout << "dock explorer group tests passed\n";
    return 0;
}



