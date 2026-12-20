#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::start_menu {

struct StartMenuAppItem {
    std::wstring id;       // Stable lowercase key (AUMID, normalized path, or URI)
    std::wstring name;     // Display label
    std::wstring target;   // Launchable AUMID, .lnk / .exe / URI
    bool pinned = false;
    bool systemBuiltin = false;
    bool isAppsFolder = false;
    std::shared_ptr<const WidgetBitmap> icon;
};

// Returns true for noisy helper shortcuts (uninstallers, debug/safe-mode,
// activation wizards, developer command prompts, docs/readme links, etc.).
bool ShouldFilterStartMenuNoise(const std::wstring& name);

// Scans Windows AppsFolder (Win32 + UWP/Store apps) with crisp arrow-free icons,
// falling back to Start Menu Programs folders if needed. Safe on a worker thread.
std::vector<StartMenuAppItem> ScanStartMenuCatalog(bool english = false);

// Pure filtering & ranking helper for instant search and Pinned/All views.
std::vector<StartMenuAppItem> FilterStartMenuApps(const std::vector<StartMenuAppItem>& all,
                                                  const std::wstring& query,
                                                  bool pinnedOnly = true);

// Pinned app ID persistence (<UserDataRoot>/start_menu_pins.json).
std::vector<std::wstring> LoadPinnedAppIds();
bool SavePinnedAppIds(const std::vector<std::wstring>& ids);
bool ParsePinnedAppIdsJson(const std::string& jsonText, std::vector<std::wstring>& out);
std::string SerializePinnedAppIdsJson(const std::vector<std::wstring>& ids);

// Launches an item (optionally elevated as administrator).
bool LaunchStartMenuApp(const StartMenuAppItem& item, bool runAsAdmin = false);
bool RevealStartMenuAppLocation(const StartMenuAppItem& item);

}  // namespace lume::platform::windows::start_menu
