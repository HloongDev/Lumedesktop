#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::stage_manager {

inline constexpr int MinStripWidth = 140;
inline constexpr int MaxStripWidth = 320;
inline constexpr int DefaultStripWidth = 196;

inline constexpr int MinMaxCards = 3;
inline constexpr int MaxMaxCards = 8;
inline constexpr int DefaultMaxCards = 5;

inline constexpr int DefaultCardGap = 12;
inline constexpr int MaxScreenIndex = 64;
inline constexpr std::size_t MaxPreferencesBytes = 64 * 1024;
inline constexpr std::size_t MaxExcludedExecutables = 64;
inline constexpr std::size_t MaxExcludedEntryLength = 260;

enum class Side { Left, Right };
enum class Grouping { ByApp, ByWindow };

constexpr const char* SideName(Side side) noexcept {
    return side == Side::Right ? "right" : "left";
}
constexpr const char* GroupingName(Grouping grouping) noexcept {
    return grouping == Grouping::ByWindow ? "window" : "app";
}

struct Preferences {
    bool enabled = false;
    Side side = Side::Left;
    int stripWidth = DefaultStripWidth;
    int maxCards = DefaultMaxCards;
    Grouping grouping = Grouping::ByApp;
    bool minimizeInactive = true;
    bool autoHideOnOverlap = true;
    bool livePreview = false;
    int screen = 0;  // 0 = primary display; 1..64 = specific connected display
    std::string screenIdentity;
    std::vector<std::string> excludedExecutables;
};

struct WindowEntry {
    std::uint64_t handle = 0;
    std::string executable;
    std::string title;
    bool minimized = false;
};

struct StageGroup {
    std::string id;
    std::string executable;
    std::string label;
    std::vector<WindowEntry> windows;
    std::uint64_t representativeHandle = 0;
    std::uint64_t lastActiveTick = 0;
    bool active = false;
};

struct TransitionPlan {
    std::string targetGroupId;
    std::vector<std::uint64_t> activateHandles;
    std::vector<std::uint64_t> minimizeHandles;
};

bool Valid(const Preferences& preferences) noexcept;
std::string NormalizeExecutableKey(std::string_view executable);
std::string ExecutableDisplayName(std::string_view executable);
bool IsExcludedExecutable(std::string_view executable, const std::vector<std::string>& excluded);

bool EncodePreferences(const Preferences& preferences, std::string& output);
bool DecodePreferences(const std::string& input, Preferences& output);

class StageManagerModel final {
public:
    void SyncWindows(std::uint64_t foregroundHandle,
                     const std::vector<WindowEntry>& windows,
                     std::uint64_t nowTick,
                     const Preferences& preferences);

    TransitionPlan PlanActivation(const std::string& groupId, bool minimizeInactive) const;
    std::optional<std::string> GroupIdForWindow(std::uint64_t handle) const;

    const std::vector<StageGroup>& Groups() const noexcept { return groups_; }
    std::vector<StageGroup> SidebarGroups(std::size_t scrollOffset = 0, std::size_t limit = 0) const;
    std::size_t SidebarCount() const noexcept;
    const std::string& ActiveGroupId() const noexcept { return activeGroupId_; }

    void Clear() noexcept;

private:
    std::vector<StageGroup> groups_;
    std::string activeGroupId_;
    std::uint64_t sequence_ = 0;
};

}  // namespace lume::stage_manager
