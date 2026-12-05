#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace lume::calendar {
// The last four are 190x190 squares by default that show today and are not browsed;
// their 152x152 minimum remains available for manual shrinking:
// Tile (weekday, month and a large day), Grid (the month), Countdown (large
// day and the days left until the Spring Festival) and Remaining (large day
// and how much of today is left).
enum class Theme { Spacious, Split, Todo, Island, Tile, Grid, Countdown, Remaining };
inline constexpr std::size_t kThemeCount = 8;
constexpr bool IsSquare(Theme theme) noexcept {
    return theme == Theme::Tile || theme == Theme::Grid || theme == Theme::Countdown || theme == Theme::Remaining;
}
constexpr int ThemeProfileIndex(Theme theme) noexcept {
    switch (theme) {
    case Theme::Spacious: return 0;
    case Theme::Split: return 1;
    case Theme::Island: return 2;
    case Theme::Todo: return 3;
    case Theme::Tile: return 4;
    case Theme::Grid: return 5;
    case Theme::Countdown: return 6;
    case Theme::Remaining: return 7;
    }
    return -1;
}
// The theme stored at a profile index.
constexpr Theme ProfileTheme(std::size_t index) noexcept {
    constexpr Theme themes[kThemeCount]{Theme::Spacious, Theme::Split, Theme::Island, Theme::Todo,
        Theme::Tile, Theme::Grid, Theme::Countdown, Theme::Remaining};
    return themes[index < kThemeCount ? index : 0];
}
// Views of the todo theme: everything, one day, one week, one month.
enum class BoardView { All, Day, Week, Month };

constexpr std::string_view BoardViewName(BoardView view) noexcept {
    switch (view) {
    case BoardView::All: return "all";
    case BoardView::Day: return "day";
    case BoardView::Week: return "week";
    case BoardView::Month: return "month";
    }
    return {};
}
constexpr std::optional<BoardView> ParseBoardView(std::string_view name) noexcept {
    if (name == "all") return BoardView::All;
    if (name == "day") return BoardView::Day;
    if (name == "week") return BoardView::Week;
    if (name == "month") return BoardView::Month;
    return std::nullopt;
}

constexpr std::string_view ThemeName(Theme theme) noexcept {
    switch (theme) {
    case Theme::Spacious: return "spacious";
    case Theme::Split: return "split";
    case Theme::Todo: return "todo";
    case Theme::Island: return "island";
    case Theme::Tile: return "tile";
    case Theme::Grid: return "grid";
    case Theme::Countdown: return "countdown";
    case Theme::Remaining: return "remaining";
    }
    return {};
}

constexpr std::optional<Theme> ParseTheme(std::string_view name) noexcept {
    if (name == "spacious") return Theme::Spacious;
    if (name == "split") return Theme::Split;
    if (name == "todo") return Theme::Todo;
    if (name == "island") return Theme::Island;
    if (name == "tile") return Theme::Tile;
    if (name == "grid") return Theme::Grid;
    if (name == "countdown") return Theme::Countdown;
    if (name == "remaining") return Theme::Remaining;
    return std::nullopt;
}

// Original names: spacious is the classic Monday-first theme; split starts Sunday.
constexpr int WeekStartsOn(Theme theme) noexcept {
    switch (theme) {
    case Theme::Spacious: case Theme::Island: return 1;
    case Theme::Split: case Theme::Todo: return 0;
    case Theme::Tile: case Theme::Grid: case Theme::Countdown: case Theme::Remaining: return 0;
    }
    return -1;
}
}  // namespace lume::calendar
