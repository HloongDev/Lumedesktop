#include "core/stage_manager/stage_manager_model.h"
#include "vendor/nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace lume::stage_manager {
namespace {
using Json = nlohmann::json;

std::string LowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string_view BasenameView(std::string_view path) noexcept {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool ParseSide(std::string_view value, Side& out) noexcept {
    if (value == "left") { out = Side::Left; return true; }
    if (value == "right") { out = Side::Right; return true; }
    return false;
}

bool ParseGrouping(std::string_view value, Grouping& out) noexcept {
    if (value == "app") { out = Grouping::ByApp; return true; }
    if (value == "window") { out = Grouping::ByWindow; return true; }
    return false;
}
}  // namespace

std::string NormalizeExecutableKey(std::string_view executable) {
    std::string normalized;
    normalized.reserve(executable.size());
    for (const unsigned char ch : executable) {
        if (ch == '/') normalized.push_back('\\');
        else normalized.push_back(static_cast<char>(std::tolower(ch)));
    }
    return normalized;
}

std::string ExecutableDisplayName(std::string_view executable) {
    std::string_view base = BasenameView(executable);
    if (base.size() > 4) {
        const std::string tail = LowerAscii(base.substr(base.size() - 4));
        if (tail == ".exe") base.remove_suffix(4);
    }
    return std::string(base);
}

bool IsExcludedExecutable(std::string_view executable, const std::vector<std::string>& excluded) {
    if (excluded.empty() || executable.empty()) return false;
    const std::string fullKey = NormalizeExecutableKey(executable);
    const std::string baseKey = LowerAscii(BasenameView(fullKey));
    for (const auto& pattern : excluded) {
        if (pattern.empty()) continue;
        const std::string normalizedPattern = NormalizeExecutableKey(pattern);
        if (normalizedPattern == fullKey || normalizedPattern == baseKey) return true;
    }
    return false;
}

bool Valid(const Preferences& preferences) noexcept {
    if (preferences.side != Side::Left && preferences.side != Side::Right) return false;
    if (preferences.stripWidth < MinStripWidth || preferences.stripWidth > MaxStripWidth) return false;
    if (preferences.maxCards < MinMaxCards || preferences.maxCards > MaxMaxCards) return false;
    if (preferences.grouping != Grouping::ByApp && preferences.grouping != Grouping::ByWindow) return false;
    if (preferences.screen < 0 || preferences.screen > MaxScreenIndex) return false;
    if (preferences.screenIdentity.size() > 256) return false;
    if (preferences.excludedExecutables.size() > MaxExcludedExecutables) return false;
    for (const auto& item : preferences.excludedExecutables) {
        if (item.empty() || item.size() > MaxExcludedEntryLength || item.find('\0') != std::string::npos) return false;
    }
    return true;
}

bool EncodePreferences(const Preferences& preferences, std::string& output) {
    if (!Valid(preferences)) return false;
    try {
        Json value = {
            {"version", 1},
            {"enabled", preferences.enabled},
            {"side", SideName(preferences.side)},
            {"stripWidth", preferences.stripWidth},
            {"maxCards", preferences.maxCards},
            {"grouping", GroupingName(preferences.grouping)},
            {"minimizeInactive", preferences.minimizeInactive},
            {"autoHideOnOverlap", preferences.autoHideOnOverlap},
            {"livePreview", preferences.livePreview},
            {"screen", preferences.screen},
            {"screenIdentity", preferences.screenIdentity},
            {"excludedExecutables", preferences.excludedExecutables},
        };
        output = value.dump();
        return true;
    } catch (...) {
        return false;
    }
}

bool DecodePreferences(const std::string& input, Preferences& output) {
    if (input.empty() || input.size() > MaxPreferencesBytes || input.find('\0') != std::string::npos) return false;
    try {
        std::set<std::string> topKeys;
        const auto json = Json::parse(input, [&](int depth, Json::parse_event_t event, Json& value) {
            if (depth > 2) throw std::invalid_argument("too deeply nested stage manager preferences");
            if (depth == 1 && event == Json::parse_event_t::key) {
                if (!topKeys.insert(value.get<std::string>()).second) {
                    throw std::invalid_argument("duplicate stage manager preference key");
                }
            }
            return true;
        });
        if (!json.is_object()) return false;
        if (!json.contains("version") || !json.at("version").is_number_integer() || json.at("version").get<int>() != 1) {
            return false;
        }
        Preferences parsed;
        if (!json.contains("enabled") || !json.at("enabled").is_boolean()) return false;
        parsed.enabled = json.at("enabled").get<bool>();

        if (!json.contains("side") || !json.at("side").is_string() ||
            !ParseSide(json.at("side").get<std::string>(), parsed.side)) return false;

        if (!json.contains("stripWidth") || !json.at("stripWidth").is_number_integer()) return false;
        parsed.stripWidth = json.at("stripWidth").get<int>();

        if (!json.contains("maxCards") || !json.at("maxCards").is_number_integer()) return false;
        parsed.maxCards = json.at("maxCards").get<int>();

        if (!json.contains("grouping") || !json.at("grouping").is_string() ||
            !ParseGrouping(json.at("grouping").get<std::string>(), parsed.grouping)) return false;

        if (!json.contains("minimizeInactive") || !json.at("minimizeInactive").is_boolean()) return false;
        parsed.minimizeInactive = json.at("minimizeInactive").get<bool>();

        if (json.contains("autoHideOnOverlap")) {
            if (!json.at("autoHideOnOverlap").is_boolean()) return false;
            parsed.autoHideOnOverlap = json.at("autoHideOnOverlap").get<bool>();
        }
        if (json.contains("livePreview")) {
            if (!json.at("livePreview").is_boolean()) return false;
            parsed.livePreview = json.at("livePreview").get<bool>();
        }

        if (json.contains("screen")) {
            if (!json.at("screen").is_number_integer()) return false;
            parsed.screen = json.at("screen").get<int>();
        }
        if (json.contains("screenIdentity")) {
            if (!json.at("screenIdentity").is_string()) return false;
            parsed.screenIdentity = json.at("screenIdentity").get<std::string>();
        }
        if (json.contains("excludedExecutables")) {
            const auto& excluded = json.at("excludedExecutables");
            if (!excluded.is_array() || excluded.size() > MaxExcludedExecutables) return false;
            for (const auto& entry : excluded) {
                if (!entry.is_string()) return false;
                parsed.excludedExecutables.push_back(entry.get<std::string>());
            }
        }
        if (!Valid(parsed)) return false;
        output = std::move(parsed);
        return true;
    } catch (...) {
        return false;
    }
}

void StageManagerModel::SyncWindows(std::uint64_t foregroundHandle,
                                    const std::vector<WindowEntry>& windows,
                                    std::uint64_t nowTick,
                                    const Preferences& preferences) {
    std::map<std::string, std::uint64_t> previousTicks;
    for (const auto& group : groups_) {
        previousTicks.emplace(group.id, group.lastActiveTick);
    }

    std::map<std::string, std::size_t> groupIndex;
    std::vector<StageGroup> nextGroups;
    std::set<std::uint64_t> seenHandles;

    for (const auto& entry : windows) {
        if (entry.handle == 0 || !seenHandles.insert(entry.handle).second) continue;
        if (IsExcludedExecutable(entry.executable, preferences.excludedExecutables)) continue;

        std::string groupId;
        if (preferences.grouping == Grouping::ByWindow) {
            groupId = "win:" + std::to_string(entry.handle);
        } else {
            const std::string key = NormalizeExecutableKey(entry.executable);
            groupId = key.empty() ? ("win:" + std::to_string(entry.handle)) : ("app:" + key);
        }

        auto found = groupIndex.find(groupId);
        if (found == groupIndex.end()) {
            StageGroup group;
            group.id = groupId;
            group.executable = entry.executable;
            if (preferences.grouping == Grouping::ByWindow) {
                group.label = entry.title.empty() ? ExecutableDisplayName(entry.executable) : entry.title;
            } else {
                const std::string appName = ExecutableDisplayName(entry.executable);
                group.label = appName.empty() ? entry.title : appName;
            }
            const auto prev = previousTicks.find(groupId);
            group.lastActiveTick = prev != previousTicks.end() ? prev->second : ++sequence_;
            groupIndex.emplace(groupId, nextGroups.size());
            nextGroups.push_back(std::move(group));
            found = groupIndex.find(groupId);
        }

        auto& group = nextGroups[found->second];
        group.windows.push_back(entry);
        if (group.representativeHandle == 0 || entry.handle == foregroundHandle ||
            (!entry.minimized && group.windows.front().minimized)) {
            group.representativeHandle = entry.handle;
        }
    }

    std::string nextActive;
    if (foregroundHandle != 0) {
        for (auto& group : nextGroups) {
            for (const auto& win : group.windows) {
                if (win.handle == foregroundHandle) {
                    nextActive = group.id;
                    group.representativeHandle = foregroundHandle;
                    group.lastActiveTick = std::max(nowTick, ++sequence_);
                    break;
                }
            }
            if (!nextActive.empty()) break;
        }
    }

    // Keep previous active group when foreground belongs to desktop, taskbar, or Lume itself,
    // provided that group still exists and still has at least one non-minimized window.
    if (nextActive.empty() && !activeGroupId_.empty()) {
        for (const auto& group : nextGroups) {
            if (group.id == activeGroupId_) {
                const bool hasVisible = std::any_of(group.windows.begin(), group.windows.end(),
                                                    [](const WindowEntry& w) { return !w.minimized; });
                if (hasVisible) nextActive = group.id;
                break;
            }
        }
    }

    for (auto& group : nextGroups) {
        group.active = (!nextActive.empty() && group.id == nextActive);
        if (group.representativeHandle == 0 && !group.windows.empty()) {
            group.representativeHandle = group.windows.front().handle;
        }
    }

    std::stable_sort(nextGroups.begin(), nextGroups.end(),
                     [](const StageGroup& a, const StageGroup& b) {
                         if (a.active != b.active) return a.active;
                         if (a.lastActiveTick != b.lastActiveTick) return a.lastActiveTick > b.lastActiveTick;
                         return a.id < b.id;
                     });

    groups_ = std::move(nextGroups);
    activeGroupId_ = std::move(nextActive);
}

TransitionPlan StageManagerModel::PlanActivation(const std::string& groupId, bool minimizeInactive) const {
    TransitionPlan plan;
    const auto targetIt = std::find_if(groups_.begin(), groups_.end(),
                                       [&](const StageGroup& g) { return g.id == groupId; });
    if (targetIt == groups_.end()) return plan;

    plan.targetGroupId = targetIt->id;
    // Order target windows so representativeHandle is activated last (lands on top).
    for (const auto& win : targetIt->windows) {
        if (win.handle != targetIt->representativeHandle) {
            plan.activateHandles.push_back(win.handle);
        }
    }
    if (targetIt->representativeHandle != 0) {
        plan.activateHandles.push_back(targetIt->representativeHandle);
    }

    if (minimizeInactive) {
        for (const auto& group : groups_) {
            if (group.id == targetIt->id) continue;
            for (const auto& win : group.windows) {
                if (!win.minimized) {
                    plan.minimizeHandles.push_back(win.handle);
                }
            }
        }
    }

    return plan;
}

std::optional<std::string> StageManagerModel::GroupIdForWindow(std::uint64_t handle) const {
    for (const auto& group : groups_) {
        for (const auto& win : group.windows) {
            if (win.handle == handle) return group.id;
        }
    }
    return std::nullopt;
}

std::vector<StageGroup> StageManagerModel::SidebarGroups(std::size_t scrollOffset, std::size_t limit) const {
    std::vector<StageGroup> all;
    all.reserve(groups_.size());
    for (const auto& group : groups_) {
        if (!group.active) all.push_back(group);
    }
    if (scrollOffset >= all.size()) return {};
    const std::size_t remaining = all.size() - scrollOffset;
    const std::size_t count = limit == 0 ? remaining : std::min(limit, remaining);
    return std::vector<StageGroup>(all.begin() + static_cast<std::ptrdiff_t>(scrollOffset),
                                   all.begin() + static_cast<std::ptrdiff_t>(scrollOffset + count));
}

std::size_t StageManagerModel::SidebarCount() const noexcept {
    std::size_t count = 0;
    for (const auto& group : groups_) {
        if (!group.active) ++count;
    }
    return count;
}

void StageManagerModel::Clear() noexcept {
    groups_.clear();
    activeGroupId_.clear();
    sequence_ = 0;
}

}  // namespace lume::stage_manager
