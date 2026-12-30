#pragma once

#include "apps/settings-shell/settings_text.h"
#include "apps/settings-shell/widgets/desktop_widget_component.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <vector>

namespace lume::remake {

enum class Page {
    Account, General, About, Updates, News, Island, Materials, Location, IslandWidgets, IslandFeatures,
    Wallpaper, WallpaperPreview, DesktopWidgets, Todos, Performance, Taskbar, Dock, StageManager, DesktopIcons, MouseAppearance,
    DesktopWidgetTime, DesktopWidgetCalendar, DesktopWidgetWeather, DesktopWidgetTodayTodo,
    DesktopWidgetAlmanac, DesktopWidgetPerformance, DesktopWidgetMusic, DesktopWidgetSpectrum,
    DesktopWidgetPomodoro, DesktopWidgetMoments, DesktopWidgetCountdown, DesktopWidgetOrganizer, Guide, MenuBar,
    WallpaperSettings, UserData
};

// Keep navigation and the catalog in the same order, including the two
// separate Performance pages (application policy and desktop monitor).
constexpr Page PageForWidget(DesktopWidgetComponent component) {
    return static_cast<Page>(static_cast<int>(Page::DesktopWidgetTime) + static_cast<int>(component));
}
static_assert(PageForWidget(DesktopWidgetComponent::Organizer) == Page::DesktopWidgetOrganizer);

constexpr std::optional<DesktopWidgetComponent> WidgetForPage(Page page) {
    if (page < Page::DesktopWidgetTime || page > Page::DesktopWidgetOrganizer) return {};
    return static_cast<DesktopWidgetComponent>(static_cast<int>(page) - static_cast<int>(Page::DesktopWidgetTime));
}

struct SideItem {
    Page page;
    labels::Text title;
    labels::Text terms;
    unsigned color;
};

inline constexpr std::array<SideItem, 14> SideItems{{
    {Page::General, labels::General, labels::GeneralTerms, 0x85858B},
    {Page::Performance, labels::Performance, labels::PerformanceTerms, 0xF08A32},
    {Page::Wallpaper, labels::Wallpaper, labels::WallpaperTerms, 0x179B89},
    {Page::WallpaperSettings, labels::WallpaperSettings, labels::WallpaperSettingsTerms, 0x179B89},
    {Page::MenuBar, labels::MenuBar, labels::MenuBarTerms, 0x5688A4},
    {Page::Island, labels::Island, labels::IslandTerms, 0x1C1C1E},
    {Page::Dock, labels::Dock, labels::DockTerms, 0x8864C7},
    {Page::StageManager, labels::StageManager, labels::StageManagerTerms, 0x0A84FF},
    {Page::Taskbar, labels::Taskbar, labels::TaskbarTerms, 0x4678CF},
    {Page::DesktopIcons, labels::DesktopIcons, labels::DesktopIconsTerms, 0x279D72},
    {Page::MouseAppearance, labels::MouseAppearance, labels::MouseAppearanceTerms, 0x7866D8},
    {Page::DesktopWidgets, labels::DesktopWidgets, labels::DesktopWidgetsTerms, 0x4A72B8},
    {Page::Todos, labels::WidgetTodayTodo, labels::TodoTerms, 0x6463D8},
    {Page::Guide, labels::Guide, labels::GuideTerms, 0x2186EB},
}};
inline constexpr std::array<Page, 3> GeneralPages{Page::About, Page::Updates, Page::News};
inline constexpr SideItem UserDataResult{Page::UserData, labels::UserData, labels::UserDataTerms, 0x85858B};

constexpr Page Section(Page page) {
    if (page == Page::WallpaperPreview) return Page::Wallpaper;
    if (page == Page::IslandWidgets || page == Page::IslandFeatures) return Page::Island;
    if (WidgetForPage(page)) return Page::DesktopWidgets;
    if (page == Page::Materials || page == Page::Location || page == Page::UserData) return Page::General;
    for (auto child : GeneralPages)
        if (page == child) return Page::General;
    return page;
}

constexpr labels::Text PageTitle(Page page) {
    if (page == Page::WallpaperPreview) return labels::wall::Preview;
    if (page == Page::IslandWidgets) return labels::IslandWidgets;
    if (page == Page::IslandFeatures) return labels::IslandFeatures;
    if (const auto widget = WidgetForPage(page)) return WidgetTitle(*widget);
    if (page == Page::Materials) return labels::Materials;
    if (page == Page::UserData) return labels::UserData;
    if (page == Page::Location) return labels::Location;
    if (page == Page::DesktopWidgets) return labels::DesktopWidgets;
    if (page == Page::Account) return labels::Account;
    for (const auto& item : SideItems)
        if (item.page == page) return item.title;
    for (std::size_t i = 0; i < GeneralPages.size(); ++i)
        if (page == GeneralPages[i]) return labels::GeneralTitles[i];
    return labels::Empty;
}

class Navigation {
public:
    Page Current() const { return current_; }
    bool CanGoBack() const { return current_ != Section(current_); }
    bool CanGoForward() const { return forward_.has_value(); }
    bool Back() {
        if (!CanGoBack()) return false;
        forward_ = current_;
        current_ = Section(current_);
        return true;
    }
    bool Forward() {
        if (!CanGoForward()) return false;
        current_ = *forward_;
        forward_.reset();
        return true;
    }
    void RemoveChild(Page child) {
        if (current_ == child) current_ = Section(child);
        if (forward_ == child) forward_.reset();
    }
    bool Visit(Page page) {
        if (page == current_) return false;
        // Sidebar sections are roots. Only their own detail pages can go back.
        if (page == Section(current_)) return Back();
        current_ = page;
        forward_.reset();
        return true;
    }

    void Filter(std::wstring query) {
        visible_.clear();
        std::transform(query.begin(), query.end(), query.begin(), towlower);
        const auto match = [&](const SideItem& item) {
            std::wstring terms;
            for (auto language : labels::LanguageCodes)
                terms.append(item.title.For(language)).append(L" ").append(item.terms.For(language)).append(L" ");
            std::transform(terms.begin(), terms.end(), terms.begin(), towlower);
            if (query.empty() || terms.find(query) != std::wstring::npos) visible_.push_back(&item);
        };
        for (const auto& item : SideItems) match(item);
        // Keep ordinary wallpaper searches on their existing destinations.
        if (!query.empty() && visible_.empty()) match(UserDataResult);
    }
    const std::vector<const SideItem*>& Visible() const { return visible_; }

private:
    Page current_ = Page::Account;
    std::optional<Page> forward_;
    std::vector<const SideItem*> visible_;
};
}
