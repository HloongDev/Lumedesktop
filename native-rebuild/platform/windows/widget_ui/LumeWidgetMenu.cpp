#include "StdAfx.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/material/liquid_support.h"
#include "platform/windows/material/material_fallback.h"
#include "LumeWidgetMenu.h"
#include "platform/windows/organizer/shell_menu_appearance.h"
#include <commctrl.h>
#include "core/calendar/calendar_types.h"
#include "core/dock/dock_model.h"
#include "core/spectrum/spectrum.h"
#include "platform/windows/dock/dock_text.h"
#include "platform/windows/widget_ui/direct_write_text.h"
#include "platform/windows/widget_ui/icon_art.h"
#include "platform/windows/widget_ui/windows_theme.h"
#include "vendor/nlohmann/json.hpp"

#include "resource.h"

#include <vector>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <unordered_map>

namespace
{
constexpr const wchar_t* kWindowClass = lume::window_ids::WidgetMenuClass;
constexpr int kRootWidth = 250;
constexpr int kSubmenuWidth = 170;
constexpr int kRootRowHeight = 42;
constexpr int kSubmenuRowHeight = 32;
constexpr int kPadding = 8;
constexpr UINT kSubmenuCloseTimer = 2;
constexpr UINT kParentHoverTimer = 3;
constexpr UINT kSubmenuCloseDelayMs = 3000;
constexpr int kSubmenuOverlap = 10;
constexpr int kSubmenuKeepAlivePadding = 48;
thread_local LumeWidgetMenu::Presenter widgetPresenter = nullptr;
UINT ShowLaunchpadMenu(HWND owner, POINT position, const std::vector<LumeWidgetMenu::Action>& items);

enum class MenuKind
{
	Root,
	Size,
	Position,
	Material,
	CalendarTheme,
	OrganizerDisplay,
	OrganizerExpansion,
	OrganizerLayout,
	TimeStyle,
	SpectrumStyle,
	SpectrumBar,
	WeatherStyle,
	WeatherProvince,
	WeatherCity,
	WeatherDistrict,
	PerformanceStyle,
	PanelStyle,
	Choices
};

enum class MenuIcon
{
	None,
	Size,
	Position,
	Color,
	Lock,
	Close,
	Center,
	Refresh,
	Create,
	Material,
	Settings,
	Reset,
	Pin
};

struct MenuItem
{
	std::wstring label;
	UINT command = 0;
	MenuKind submenu = MenuKind::Root;
	MenuIcon icon = MenuIcon::None;
	bool separator = false;
	bool checked = false;
	bool enabled = true;
	std::vector<MenuItem> children{};
	std::optional<unsigned> color{};
};

struct WeatherMenuDistrict { std::wstring label; std::string id; };
struct WeatherMenuCity {
	std::wstring label;
	std::string id;
	std::vector<WeatherMenuDistrict> districts;
};
struct WeatherMenuProvince {
	std::wstring label;
	std::string id;
	std::vector<WeatherMenuCity> cities;
};
struct WeatherMenuDirectory {
	bool loaded = false;
	std::vector<WeatherMenuProvince> provinces;
};
std::unordered_map<UINT, std::string> weatherMenuLocationCommands;

std::optional<std::wstring> WeatherMenuWide(std::string_view value)
{
	if (value.empty()) return std::wstring{};
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
		static_cast<int>(value.size()), nullptr, 0);
	if (length <= 0) return {};
	std::wstring result(static_cast<std::size_t>(length), L'\0');
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
		static_cast<int>(value.size()), result.data(), length) != length) return {};
	return result;
}

bool WeatherMenuLess(const std::wstring& left, const std::wstring& right)
{
	const int result = CompareStringEx(L"zh-CN", 0, left.c_str(), static_cast<int>(left.size()),
		right.c_str(), static_cast<int>(right.size()), nullptr, nullptr, 0);
	return result == CSTR_LESS_THAN || (result == 0 && left < right);
}

WeatherMenuDirectory& WeatherLocations()
{
	static WeatherMenuDirectory directory;
	if (directory.loaded) return directory;
	directory.loaded = true;
	std::filesystem::path image;
	std::wstring executable(32768, L'\0');
	const DWORD written = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
	if (written && written < executable.size()) {
		executable.resize(written);
		auto folder = std::filesystem::path(executable).parent_path();
		for (int depth = 0; depth < 5 && !folder.empty(); ++depth, folder = folder.parent_path()) {
			const auto candidate = folder / L"ui" / L"assets" / L"weather" / L"locations.json";
			std::error_code error;
			if (std::filesystem::is_regular_file(candidate, error)) { image = candidate; break; }
		}
	}
	if (image.empty()) {
		std::error_code currentError;
		const auto folder = std::filesystem::current_path(currentError);
		if (!currentError) {
			const auto candidate = folder / L"ui" / L"assets" / L"weather" / L"locations.json";
			std::error_code error;
			if (std::filesystem::is_regular_file(candidate, error)) image = candidate;
		}
	}
	if (image.empty()) return directory;
	std::error_code sizeError;
	const auto bytes = std::filesystem::file_size(image, sizeError);
	if (sizeError || !bytes || bytes > 2 * 1024 * 1024) return directory;
	try {
		std::ifstream input(image, std::ios::binary);
		const auto json = nlohmann::json::parse(input, nullptr, false);
		if (!input || !json.is_array() || json.size() > 10000) return directory;
		std::unordered_map<std::wstring, std::size_t> provinceIndices;
		std::unordered_map<std::wstring, std::size_t> cityIndices;
		for (const auto& row : json) {
			if (!row.is_array() || row.size() != 7) continue;
			const auto id = row[0].is_string() ? row[0].get<std::string>() : std::string{};
			const auto name = row[1].is_string() ? row[1].get<std::string>() : std::string{};
			const auto provinceName = row[4].is_string() ? row[4].get<std::string>() : std::string{};
			const auto cityName = row[5].is_string() ? row[5].get<std::string>() : std::string{};
			const auto level = row[6].is_string() ? row[6].get<std::string>() : std::string{};
			if (id.rfind("geo-", 0) != 0 || name.empty() || provinceName.empty()) continue;
			const auto wideName = WeatherMenuWide(name);
			const auto wideProvince = WeatherMenuWide(provinceName);
			if (!wideName || !wideProvince) continue;
			if (!provinceIndices.count(*wideProvince)) {
				provinceIndices.emplace(*wideProvince, directory.provinces.size());
				directory.provinces.push_back({*wideProvince, {}, {}});
			}
			auto& province = directory.provinces[provinceIndices.at(*wideProvince)];
			if (level == "province") { province.id = id; continue; }
			if (cityName.empty()) continue;
			const auto wideCity = WeatherMenuWide(cityName);
			if (!wideCity) continue;
			const std::wstring cityKey = *wideProvince + L"\n" + *wideCity;
			if (!cityIndices.count(cityKey)) {
				cityIndices.emplace(cityKey, province.cities.size());
				province.cities.push_back({*wideCity, {}, {}});
			}
			auto& city = province.cities[cityIndices.at(cityKey)];
			if (level == "city") city.id = id;
			else if (level == "district") city.districts.push_back({*wideName, id});
		}
		for (auto& province : directory.provinces) {
			std::sort(province.cities.begin(), province.cities.end(), [](const auto& a, const auto& b) {
				return WeatherMenuLess(a.label, b.label);
			});
			for (auto& city : province.cities)
				std::sort(city.districts.begin(), city.districts.end(), [](const auto& a, const auto& b) {
					return WeatherMenuLess(a.label, b.label);
				});
		}
		std::sort(directory.provinces.begin(), directory.provinces.end(), [](const auto& a, const auto& b) {
			return WeatherMenuLess(a.label, b.label);
		});
	} catch (...) {
		directory.provinces.clear();
	}
	return directory;
}

UINT WeatherMenuCommand(const std::string& id)
{
	const UINT command = LumeWidgetMenu::WeatherLocationCommandFirst +
		static_cast<UINT>(weatherMenuLocationCommands.size());
	weatherMenuLocationCommands.emplace(command, id);
	return command;
}

MenuItem WeatherMenuChoice(const std::wstring& label, const std::string& id, const std::string& selected)
{
	return {label, WeatherMenuCommand(id), MenuKind::Root, MenuIcon::None, false, id == selected};
}

std::vector<MenuItem> WeatherProvinceItems(const std::string& selected)
{
	std::vector<MenuItem> items;
	for (const auto& province : WeatherLocations().provinces) {
		MenuItem provinceItem{province.label, 0, MenuKind::WeatherCity};
		if (!province.id.empty())
			provinceItem.children.push_back(WeatherMenuChoice(L"全省", province.id, selected));
		for (const auto& city : province.cities) {
			if (city.districts.empty()) {
				if (!city.id.empty()) provinceItem.children.push_back(WeatherMenuChoice(city.label, city.id, selected));
				continue;
			}
			MenuItem cityItem{city.label, 0, MenuKind::WeatherDistrict};
			if (!city.id.empty()) cityItem.children.push_back(WeatherMenuChoice(L"全市", city.id, selected));
			for (const auto& district : city.districts)
				cityItem.children.push_back(WeatherMenuChoice(district.label, district.id, selected));
			provinceItem.children.push_back(std::move(cityItem));
		}
		if (provinceItem.children.empty()) {
			if (!province.id.empty()) items.push_back(WeatherMenuChoice(province.label, province.id, selected));
		} else items.push_back(std::move(provinceItem));
	}
	return items;
}

std::string WeatherMenuSelectedId(const std::string& city)
{
	if (city.rfind("geo-", 0) == 0) return city;
	static const std::unordered_map<std::string, std::string> legacy{
		{"beijing", "geo-1816670"}, {"shanghai", "geo-1796236"},
		{"guangzhou", "geo-1809858"}, {"shenzhen", "geo-1795565"},
		{"hangzhou", "geo-1808926"}, {"chengdu", "geo-1815286"},
		{"wuhan", "geo-1791247"}, {"nanjing", "geo-1799962"},
		{"zhengzhou", "geo-1784658"}
	};
	const auto found = legacy.find(city);
	return found == legacy.end() ? std::string{} : found->second;
}

struct OrganizerMenuOptions {
	bool collapsed = false;
	bool list = false;
};

struct MaterialMenu {
    UINT selected = 8;
    UINT noneCommand = 0;
    bool offersSolid = false;
    bool offersAcrylic = false;
    const wchar_t* noneLabel = nullptr;
    MaterialMenu WithAcrylic(bool available, bool acrylic) const {
        auto result = *this;
#ifdef LUME_NATIVE_WIDGETS_NO_ACRYLIC
        available = false;
#endif
        result.offersAcrylic = available;
        if (available && acrylic) result.selected = LumeWidgetMenu::AcrylicCommand;
        return result;
    }
    static MaterialMenu Glass(bool frosted) { return {frosted ? 9u : 8u}; }
    static MaterialMenu Widget(bool frosted, bool none, UINT command = 7) {
        return {none ? command : frosted ? 9u : 8u, command};
    }
    static MaterialMenu Calendar(bool frosted, bool solid, bool none) {
        return {none ? 7u : solid ? 20u : frosted ? 9u : 8u, 7, true};
    }
};

struct MenuState
{
	HWND window = nullptr;
	HWND owner = nullptr;
	MenuKind kind = MenuKind::Root;
	LumeWidgetMenu::Scope scope = LumeWidgetMenu::Scope::Desktop;
	std::vector<MenuItem> items;
	int hover = -1;
	int pressed = -1;
	int scrollOffset = 0;
	int visibleRows = 0;
	int rowHeight = kRootRowHeight;
	int width = kRootWidth;
	int height = 0;
	double scale = 1.0;
	UINT result = 0;
	bool done = false;
	bool keepOwnerFocus = false;
	bool compact = false;
	int x = 0;
	int y = 0;
	int scalePercent = 100;
	bool locked = false;
	MaterialMenu material{};
	int calendarTheme = 0;
	int timeStyle = 0;
	// The time widget's material (0 none, 1 liquid, 2 frosted); -1 elsewhere.
	int clockMaterial = -1;
	bool dockText = false;
	OrganizerMenuOptions organizer;
	bool childOpen = false;
	bool parentHoverArmed = false;
};

int Scale(const MenuState* state, int value)
{
	return static_cast<int>(std::lround(value * state->scale));
}

void AddRootItems(MenuState* state)
{
	state->items =
	{
		{ L"新建时间", LumeWidgetMenu::CreateCommand, MenuKind::Root, MenuIcon::Create },
		{ L"\u65f6\u95f4\u6837\u5f0f", 0, MenuKind::TimeStyle, MenuIcon::Color },
		{ L"材质设置", 0, MenuKind::Material, MenuIcon::Material },
		// 大小, 位置 and 组件颜色 are on the settings page.
		{ L"", 0, MenuKind::Root, MenuIcon::None, true },
		{ L"\u6253\u5f00\u8bbe\u7f6e", 11,
			MenuKind::Root, MenuIcon::Settings },
		{ L"\u9501\u5b9a\u4f4d\u7f6e", IDM_LUME_WIDGET_LOCK,
			MenuKind::Root, MenuIcon::Lock, false, state->locked },
		{ L"", 0, MenuKind::Root, MenuIcon::None, true },
		{ L"\u5173\u95ed\u7ec4\u4ef6", IDM_CLOSESKIN,
			MenuKind::Root, MenuIcon::Close }
	};
}

void AddSizeItems(MenuState* state)
{
	for (int percent = 50; percent <= 300; percent += 10)
	{
		WCHAR label[16];
		_snwprintf_s(label, _TRUNCATE, L"%i%%", percent);
		state->items.push_back(
		{
			label,
			static_cast<UINT>(IDM_LUME_WIDGET_SIZE_FIRST + (percent - 50) / 10),
			MenuKind::Size,
			MenuIcon::None,
			false,
			percent == state->scalePercent
		});
	}
}

void AddPositionItems(MenuState* state)
{
	WCHAR xLabel[32];
	WCHAR yLabel[32];
	_snwprintf_s(xLabel, _TRUNCATE, L"X: %i", state->x);
	_snwprintf_s(yLabel, _TRUNCATE, L"Y: %i", state->y);
	state->items =
	{
		{ xLabel, IDM_LUME_WIDGET_POSITION, MenuKind::Position },
		{ yLabel, IDM_LUME_WIDGET_POSITION, MenuKind::Position },
		{ L"", 0, MenuKind::Position, MenuIcon::None, true },
		{ L"\u5c45\u4e2d", IDM_LUME_WIDGET_CENTER,
			MenuKind::Position, MenuIcon::Center },
		{ L"\u6c34\u5e73\u5c45\u4e2d", IDM_LUME_WIDGET_CENTER_HORIZONTAL,
			MenuKind::Position, MenuIcon::Center }
	};
}

constexpr UINT kMaterialNoneCommand = 7;
constexpr UINT kMaterialSolidCommand = 20;

void AddMaterialItems(MenuState* state)
{
	state->items.clear();
	const bool allowLiquid = lume::platform::windows::SupportsLiquidGlass();
	// Notes and the radial menu use the native popup directly. Resolve their
	// check marks here as well as those of the settings-shell presenter.
	if (!allowLiquid) {
		if (state->clockMaterial == 1) state->clockMaterial = 2;
		if (state->material.selected == 8) state->material.selected = 9;
	}
	if (state->clockMaterial >= 0)
	{
		state->items.push_back({L"普通",LumeWidgetMenu::ClockSolidCommand,MenuKind::Material,MenuIcon::None,false,state->clockMaterial==4});
		state->items.push_back({ L"无材质", kMaterialNoneCommand, MenuKind::Material, MenuIcon::None, false, state->clockMaterial == 0 });
		if (allowLiquid) state->items.push_back({ L"液态玻璃", 8, MenuKind::Material, MenuIcon::None, false, state->clockMaterial == 1 });
		state->items.push_back({ L"磨砂玻璃", 9, MenuKind::Material, MenuIcon::None, false, state->clockMaterial == 2 });
        if (state->material.offersAcrylic) state->items.push_back({L"亚克力材质", LumeWidgetMenu::AcrylicCommand, MenuKind::Material, MenuIcon::None, false, state->clockMaterial == 3});
		return;
	}
    const auto& material = state->material;
    const auto add = [&](const wchar_t* label, UINT command) {
        state->items.push_back({label, command, MenuKind::Material, MenuIcon::None, false, material.selected == command});
    };
    const auto text = [&](const wchar_t* simplified, const wchar_t* traditional, const wchar_t* english) {
        return state->dockText ? lume::platform::windows::dock_ui::Text(simplified, traditional, english) : simplified;
    };
    if (material.offersSolid) add(text(L"普通", L"一般", L"Solid"), kMaterialSolidCommand);
    if (allowLiquid) add(text(L"液态玻璃", L"液態玻璃", L"Liquid glass"), 8);
    add(text(L"磨砂玻璃", L"磨砂玻璃", L"Frosted glass"), 9);
    if (material.offersAcrylic) add(text(L"亚克力材质", L"壓克力材質", L"Acrylic"), LumeWidgetMenu::AcrylicCommand);
    if (material.noneCommand)
        add(material.noneLabel ? material.noneLabel : text(L"无材质", L"無材質", L"None"), material.noneCommand);
}

void AddCalendarThemeItems(MenuState* state)
{
	constexpr const wchar_t* names[]{L"样式一", L"样式二", L"样式三", L"样式四", L"样式五", L"样式六", L"样式七", L"样式八", L"日期进度"};
	constexpr auto square = LumeWidgetMenu::CalendarSquareCommand;
	constexpr UINT commands[]{13, 14, 15, 16, square, square + 1, square + 2, square + 3, square + 4};
	// Only the remake registers a widget presenter. Its native fallback must
	// offer the same choices, with stable command IDs and contiguous labels.
	for (int theme = 0; theme < static_cast<int>(std::size(commands)); ++theme) {
		if (widgetPresenter && theme == static_cast<int>(lume::calendar::Theme::Todo)) continue;
		state->items.push_back({theme==8?L"日期进度":names[state->items.size()], commands[theme], MenuKind::CalendarTheme,
			MenuIcon::None, false, state->calendarTheme == theme});
	}
}

void AddTimeStyleItems(MenuState* state)
{
	state->items =
	{
		{ L"\u6837\u5f0f\u4e00", 15, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 0 },
		{ L"\u6837\u5f0f\u4e8c", 16, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 1 },
		{ L"\u6837\u5f0f\u4e09", 17, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 2 },
		// Commands stay 15 + clock::Style; the two retired styles (18, 19) are not listed.
		{ L"\u6837\u5f0f\u56db", 20, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 5 },
		{ L"\u6837\u5f0f\u4e94", 21, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 6 },
		{ L"时钟·经典", 22, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 7 },
		{ L"时钟·数字", 23, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 8 },
		{ L"时钟·简约", 24, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 9 },
		{ L"时钟·方形", 25, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 10 },
		{ L"时钟·城市", 26, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 11 },
		{ L"时钟·翻页", 27, MenuKind::TimeStyle, MenuIcon::None, false, state->timeStyle == 12 },
	};
}

void AddSpectrumStyleItems(MenuState* state)
{
	state->items =
	{
		{ L"样式一", 30, MenuKind::SpectrumStyle, MenuIcon::None, false, state->timeStyle == 0 },
		{ L"样式二", 31, MenuKind::SpectrumStyle, MenuIcon::None, false, state->timeStyle == 1 },
		{ L"样式三", 32, MenuKind::SpectrumStyle, MenuIcon::None, false, state->timeStyle == 2 }
	};
}

std::vector<MenuItem> WeatherStyleItems(int style, bool offerHourlyCurve)
{
	const UINT first = LumeWidgetMenu::WeatherStyleCommand;
	std::vector<MenuItem> choices =
	{
		{ L"样式一", first, MenuKind::WeatherStyle, MenuIcon::None, false, style == 1 },
		{ L"样式二", first + 1, MenuKind::WeatherStyle, MenuIcon::None, false, style == 2 },
		{ L"样式三", first + 2, MenuKind::WeatherStyle, MenuIcon::None, false, style == 3 }
	};
	if (offerHourlyCurve)
		choices.push_back({L"样式四", first + 3, MenuKind::WeatherStyle, MenuIcon::None, false, style == 4});
	choices.push_back({L"降水趋势",LumeWidgetMenu::WeatherRainfallCommand,MenuKind::WeatherStyle,MenuIcon::None,false,style==5});
	return choices;
}

// The performance widget's current style while its menu is open.
int performanceMenuStyle = 0;
void AddPerformanceStyleItems(MenuState* state)
{
	const UINT first = LumeWidgetMenu::PerformanceStyleCommand;
	state->items =
	{
		{ L"样式一", first, MenuKind::PerformanceStyle, MenuIcon::None, false, performanceMenuStyle == 1 },
		{ L"样式二", first + 1, MenuKind::PerformanceStyle, MenuIcon::None, false, performanceMenuStyle == 2 },
		{ L"样式三", first + 2, MenuKind::PerformanceStyle, MenuIcon::None, false, performanceMenuStyle == 3 }
	};
}

// The styles of the widget whose ShowPanel menu is open, and the one in use (from 1).
std::vector<std::wstring> panelMenuStyles;
int panelMenuStyle = 0;
void AddPanelStyleItems(MenuState* state)
{
	state->items.clear();
	for (std::size_t index = 0; index < panelMenuStyles.size(); ++index)
		state->items.push_back({ panelMenuStyles[index], LumeWidgetMenu::PanelStyleCommand + static_cast<UINT>(index),
			MenuKind::PanelStyle, MenuIcon::None, false, panelMenuStyle == static_cast<int>(index) + 1 });
}

// Populate both presentations from the same command IDs and checked states.
void BuildMenu(MenuState& state, MenuKind kind)
{
	state.items.clear();
	switch (kind) {
	case MenuKind::Root: AddRootItems(&state); break;
	case MenuKind::Size: AddSizeItems(&state); break;
	case MenuKind::Position: AddPositionItems(&state); break;
	case MenuKind::CalendarTheme: AddCalendarThemeItems(&state); break;
	case MenuKind::TimeStyle: AddTimeStyleItems(&state); break;
	case MenuKind::SpectrumStyle: AddSpectrumStyleItems(&state); break;
	case MenuKind::PerformanceStyle: AddPerformanceStyleItems(&state); break;
	case MenuKind::PanelStyle: AddPanelStyleItems(&state); break;
	case MenuKind::OrganizerDisplay:
		state.items = {
			{L"折叠",4,MenuKind::Root,MenuIcon::None,false,state.organizer.collapsed},
			{L"展开",5,MenuKind::Root,MenuIcon::None,false,!state.organizer.collapsed},
			{L"",0,MenuKind::Root,MenuIcon::None,true},
			{L"列表",6,MenuKind::Root,MenuIcon::None,false,state.organizer.list},
			{L"图标",7,MenuKind::Root,MenuIcon::None,false,!state.organizer.list}
		};
		break;
	case MenuKind::OrganizerExpansion:
		state.items = {
			{L"展开",5,MenuKind::Root,MenuIcon::None,false,!state.organizer.collapsed},
			{L"收缩",4,MenuKind::Root,MenuIcon::None,false,state.organizer.collapsed}
		};
		break;
	case MenuKind::OrganizerLayout:
		state.items = {
			{L"图标",7,MenuKind::Root,MenuIcon::None,false,!state.organizer.list},
			{L"列表",6,MenuKind::Root,MenuIcon::None,false,state.organizer.list}
		};
		break;
	case MenuKind::Material: AddMaterialItems(&state); break;
	default: break; // Weather style and location entries already own their descendants.
	}
}

bool IsActionSubmenu(MenuKind kind)
{
	return kind == MenuKind::PanelStyle || kind == MenuKind::PerformanceStyle || kind == MenuKind::WeatherStyle ||
		kind == MenuKind::WeatherProvince || kind == MenuKind::WeatherCity || kind == MenuKind::WeatherDistrict ||
		kind == MenuKind::SpectrumStyle || kind == MenuKind::Material || kind == MenuKind::CalendarTheme ||
		kind == MenuKind::OrganizerDisplay || kind == MenuKind::OrganizerExpansion ||
		kind == MenuKind::OrganizerLayout || kind == MenuKind::TimeStyle;
}

bool IsScrollableMenu(MenuKind kind)
{
	return kind == MenuKind::Size || kind == MenuKind::SpectrumBar || kind == MenuKind::WeatherProvince ||
		kind == MenuKind::WeatherCity || kind == MenuKind::WeatherDistrict;
}

int ItemHeight(const MenuState* state, const MenuItem& item)
{
	return Scale(state, item.separator ? (state->compact ? 7 : 9) : state->rowHeight);
}

int Padding(const MenuState* state) { return state->compact ? 6 : kPadding; }

int ContentHeight(const MenuState* state)
{
	int height = Scale(state, Padding(state) * 2);
	const int end = min(static_cast<int>(state->items.size()),
		state->scrollOffset + state->visibleRows);
	for (int index = state->scrollOffset; index < end; ++index)
		height += ItemHeight(state, state->items[index]);
	return height;
}

RECT ItemRect(const MenuState* state, int wanted)
{
	RECT rect = { 0, 0, 0, 0 };
	int top = Scale(state, Padding(state));
	const int end = min(static_cast<int>(state->items.size()),
		state->scrollOffset + state->visibleRows);
	for (int index = state->scrollOffset; index < end; ++index)
	{
		const int height = ItemHeight(state, state->items[index]);
		if (index == wanted)
		{
			SetRect(&rect, Scale(state, 5), top,
				state->width - Scale(state, 5), top + height);
			return rect;
		}
		top += height;
	}
	return rect;
}

int HitTest(const MenuState* state, POINT point)
{
	const int end = min(static_cast<int>(state->items.size()),
		state->scrollOffset + state->visibleRows);
	for (int index = state->scrollOffset; index < end; ++index)
	{
		const RECT rect = ItemRect(state, index);
		if (PtInRect(&rect, point))
			return state->items[index].separator || !state->items[index].enabled ? -1 : index;
	}
	return -1;
}

bool CursorInside(HWND window)
{
	RECT rect;
	if (!GetWindowRect(window, &rect)) return false;
	POINT cursor;
	if (!GetCursorPos(&cursor)) return false;
	return PtInRect(&rect, cursor) != FALSE;
}

bool CursorNear(HWND window)
{
	RECT rect;
	if (!GetWindowRect(window, &rect)) return false;
	InflateRect(&rect, kSubmenuKeepAlivePadding, kSubmenuKeepAlivePadding);
	POINT cursor;
	if (!GetCursorPos(&cursor)) return false;
	return PtInRect(&rect, cursor) != FALSE;
}

void ArmSubmenuClose(MenuState* state)
{
	if (IsActionSubmenu(state->kind))
		SetTimer(state->window, kSubmenuCloseTimer, kSubmenuCloseDelayMs, nullptr);
}

void AddRoundedRect(Gdiplus::GraphicsPath& path, Gdiplus::RectF rect, float radius)
{
	const float diameter = radius * 2.0f;
	path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
	path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
	path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter,
		diameter, diameter, 0.0f, 90.0f);
	path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
	path.CloseFigure();
}

void DrawIcon(Gdiplus::Graphics& graphics, MenuIcon icon, float x, float y, bool enabled, std::uint32_t rgb)
{
    const Gdiplus::Color ink(enabled ? 255 : 105, static_cast<BYTE>((rgb >> 16) & 255),
        static_cast<BYTE>((rgb >> 8) & 255), static_cast<BYTE>(rgb & 255));
    using lume::platform::windows::icon_art::Icon;
    Icon art;
    switch (icon)
    {
    case MenuIcon::Size: art = Icon::Size; break;
    case MenuIcon::Position: art = Icon::Position; break;
    case MenuIcon::Color: art = Icon::Color; break;
    case MenuIcon::Lock: art = Icon::Lock; break;
    case MenuIcon::Close: art = Icon::Close; break;
    case MenuIcon::Center: art = Icon::Center; break;
    case MenuIcon::Refresh: art = Icon::Refresh; break;
    case MenuIcon::Create: art = Icon::Create; break;
    case MenuIcon::Material: art = Icon::Material; break;
    case MenuIcon::Settings: art = Icon::Settings; break;
    case MenuIcon::Reset: art = Icon::Reset; break;
    case MenuIcon::Pin: art = Icon::Pin; break;
    default: return;
    }
    lume::platform::windows::icon_art::Draw(graphics, art, x, y, 18.0f, ink);
}
void DrawMenu(MenuState* state, HDC hdc)
{
	RECT client;
	GetClientRect(state->window, &client);
	Gdiplus::Bitmap buffer(client.right, client.bottom, PixelFormat32bppPARGB);
	Gdiplus::Graphics graphics(&buffer);
	graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	graphics.ScaleTransform(static_cast<Gdiplus::REAL>(state->scale),
		static_cast<Gdiplus::REAL>(state->scale));

	const auto theme = lume::platform::windows::WindowsTheme();
	const auto color = [](std::uint32_t rgb, BYTE alpha = 255) {
		return Gdiplus::Color(alpha, static_cast<BYTE>((rgb >> 16) & 255),
			static_cast<BYTE>((rgb >> 8) & 255), static_cast<BYTE>(rgb & 255));
	};
	Gdiplus::SolidBrush background(color(theme.panel));
	graphics.FillRectangle(&background, Gdiplus::RectF(0.0f, 0.0f,
		static_cast<Gdiplus::REAL>(client.right / state->scale),
		static_cast<Gdiplus::REAL>(client.bottom / state->scale)));

	lume::platform::windows::direct_write::Style textStyle;
	textStyle.size = state->compact ? 13.0f : 14.0f;
	textStyle.flags |= DT_END_ELLIPSIS;
	Gdiplus::SolidBrush hoverBrush(color(theme.hover, theme.dark ? 28 : 18));
	Gdiplus::Pen divider(color(theme.divider, theme.dark ? 42 : 32), 1.0f);

	const int end = min(static_cast<int>(state->items.size()),
		state->scrollOffset + state->visibleRows);
	for (int index = state->scrollOffset; index < end; ++index)
	{
		const MenuItem& item = state->items[index];
		const RECT physical = ItemRect(state, index);
		Gdiplus::RectF rect(
			static_cast<Gdiplus::REAL>(physical.left / state->scale),
			static_cast<Gdiplus::REAL>(physical.top / state->scale),
			static_cast<Gdiplus::REAL>((physical.right - physical.left) / state->scale),
			static_cast<Gdiplus::REAL>((physical.bottom - physical.top) / state->scale));
		if (item.separator)
		{
			const float lineY = rect.Y + rect.Height / 2.0f;
			graphics.DrawLine(&divider, rect.X + 4, lineY, rect.GetRight() - 4, lineY);
			continue;
		}
		if (index == state->hover)
		{
			Gdiplus::GraphicsPath path;
			AddRoundedRect(path, rect, 5.0f);
			graphics.FillPath(&hoverBrush, &path);
		}

		const float iconX = rect.X + 12.0f;
		const float iconY = rect.Y + (rect.Height - 18.0f) / 2.0f;
		const auto ink = theme.foreground;
		DrawIcon(graphics, item.icon, iconX, iconY, item.enabled, ink);
		const float textInset = state->compact ? 12.0f : 42.0f;
		Gdiplus::RectF textRect(rect.X + textInset, rect.Y,
			rect.Width - textInset - (state->compact ? 12.0f : 26.0f), rect.Height);
		lume::platform::windows::direct_write::Draw(graphics, item.label, textRect,
			item.enabled ? color(ink) : color(theme.secondary), textStyle);
		if (item.color) {
			Gdiplus::SolidBrush swatch(color(*item.color));
			Gdiplus::Pen border(color(theme.divider, theme.dark ? 210 : 190), 1.0f);
			const float side = 14.0f;
			Gdiplus::RectF sample(rect.GetRight() - 22.0f, rect.Y + (rect.Height - side) / 2.0f, side, side);
			graphics.FillEllipse(&swatch, sample);
			graphics.DrawEllipse(&border, sample);
		}

		Gdiplus::Pen markPen(color(theme.foreground, theme.dark ? 220 : 180), 1.5f);
		if (item.command == 0 && item.submenu != MenuKind::Root)
		{
			const float arrowX = rect.GetRight() - 17.0f;
			const float arrowY = rect.Y + rect.Height / 2.0f;
			graphics.DrawLine(&markPen, arrowX - 2, arrowY - 4, arrowX + 2, arrowY);
			graphics.DrawLine(&markPen, arrowX + 2, arrowY, arrowX - 2, arrowY + 4);
		}
		if (item.checked)
		{
			const float checkX = rect.GetRight() - 21.0f;
			const float checkY = rect.Y + rect.Height / 2.0f;
			graphics.DrawLine(&markPen, checkX - 4, checkY, checkX - 1, checkY + 3);
			graphics.DrawLine(&markPen, checkX - 1, checkY + 3, checkX + 5, checkY - 4);
		}
	}

	Gdiplus::Graphics target(hdc);
	target.SetPageUnit(Gdiplus::UnitPixel);
	target.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
	target.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
	target.DrawImage(&buffer, Gdiplus::Rect(0, 0, client.right, client.bottom),
		0, 0, client.right, client.bottom, Gdiplus::UnitPixel);
}

UINT GetMenuWindowDpi(HWND window)
{
	return window ? GetDpiForWindow(window) : 0;
}

UINT ShowPopup(HWND owner, POINT position, MenuKind kind,
	int x, int y, int scalePercent, bool locked,
	const std::vector<MenuItem>* rootItems = nullptr, MaterialMenu material = {},
	int calendarTheme = 0, int timeStyle = 0, bool compact = false,
	LumeWidgetMenu::Scope scope = LumeWidgetMenu::Scope::Desktop, OrganizerMenuOptions organizer = {}, int clockMaterial = -1, bool dockText = false);

void OpenSubmenu(MenuState* state, int index)
{
	if (state->childOpen || index < 0 || index >= static_cast<int>(state->items.size())) return;
	const auto& item = state->items[index];
	if (item.command || item.submenu == MenuKind::Root) return;
	state->childOpen = true;
	RECT row = ItemRect(state, index);
	POINT child = { state->width - Scale(state, kSubmenuOverlap), row.top };
	ClientToScreen(state->window, &child);
	const UINT command = ShowPopup(state->window, child, item.submenu,
		state->x, state->y, state->scalePercent, state->locked, item.children.empty() ? nullptr : &item.children,
		state->material, state->calendarTheme, state->timeStyle, false, state->scope, state->organizer, state->clockMaterial, state->dockText);
	state->childOpen = false;
	if (command)
	{
		state->result = command;
		state->done = true;
	}
	SetCapture(state->window);
	SetForegroundWindow(state->window);
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
	MenuState* state = reinterpret_cast<MenuState*>(
		GetWindowLongPtr(window, GWLP_USERDATA));
	if (message == WM_NCCREATE)
	{
		const CREATESTRUCT* create = reinterpret_cast<const CREATESTRUCT*>(lParam);
		state = reinterpret_cast<MenuState*>(create->lpCreateParams);
		state->window = window;
		SetWindowLongPtr(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
	}
	if (!state) return DefWindowProc(window, message, wParam, lParam);

	switch (message)
	{
	case WM_MOUSEACTIVATE:
		if (state->keepOwnerFocus) return MA_NOACTIVATE;
		break;
	case WM_CAPTURECHANGED:
		if (state->keepOwnerFocus && reinterpret_cast<HWND>(lParam) != window) state->done = true;
		break;
	case WM_ACTIVATEAPP:
		if (!wParam) state->done = true;
		break;
	case WM_CANCELMODE:
	case WM_DESTROY:
		state->done = true;
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_PRINTCLIENT:
		DrawMenu(state, reinterpret_cast<HDC>(wParam));
		return 0;
	case WM_PAINT:
	{
		PAINTSTRUCT paint;
		HDC hdc = BeginPaint(window, &paint);
		DrawMenu(state, hdc);
		EndPaint(window, &paint);
		return 0;
	}
	case WM_MOUSEMOVE:
	{
		TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, window, 0 };
		TrackMouseEvent(&track);
		POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		const int hover = HitTest(state, point);
		if (IsActionSubmenu(state->kind))
		{
			KillTimer(window, kSubmenuCloseTimer);
			// The submenu holds capture, so moves over the parent arrive here.
			// Arm the hand-off once: re-arming on every move kept the submenu
			// open for as long as the pointer kept moving.
			bool leaving = false;
			if (hover < 0)
			{
				POINT parentPoint = point;
				MapWindowPoints(window, state->owner, &parentPoint, 1);
				auto* parent = reinterpret_cast<MenuState*>(
					GetWindowLongPtr(state->owner, GWLP_USERDATA));
				RECT rect;
				GetClientRect(state->owner, &rect);
				leaving = parent && PtInRect(&rect, parentPoint) &&
					HitTest(parent, parentPoint) != parent->hover;
			}
			if (!leaving && state->parentHoverArmed)
			{
				KillTimer(window, kParentHoverTimer);
				state->parentHoverArmed = false;
			}
			else if (leaving && !state->parentHoverArmed)
			{
				SetTimer(window, kParentHoverTimer, 90, nullptr);
				state->parentHoverArmed = true;
			}
		}
		if (hover != state->hover)
		{
			state->hover = hover;
			InvalidateRect(window, nullptr, FALSE);
			KillTimer(window, 1);
			if (hover >= 0 && state->items[hover].command == 0 &&
				IsActionSubmenu(state->items[hover].submenu))
				SetTimer(window, 1, 180, nullptr);
		}
		return 0;
	}
	case WM_MOUSELEAVE:
		if (state->childOpen) return 0;
		if (IsActionSubmenu(state->kind))
		{
			ArmSubmenuClose(state);
			return 0;
		}
		KillTimer(window, 1);
		state->hover = -1;
		InvalidateRect(window, nullptr, FALSE);
		return 0;
	case WM_TIMER:
		if (wParam == kParentHoverTimer)
		{
			KillTimer(window, kParentHoverTimer);
			state->parentHoverArmed = false;
			POINT point;
			GetCursorPos(&point);
			ScreenToClient(state->owner, &point);
			auto* parent = reinterpret_cast<MenuState*>(
				GetWindowLongPtr(state->owner, GWLP_USERDATA));
			RECT rect;
			GetClientRect(state->owner, &rect);
			if (parent && !CursorInside(window) && PtInRect(&rect, point) &&
				HitTest(parent, point) != parent->hover)
			{
				state->done = true;
				PostMessage(state->owner, WM_MOUSEMOVE, 0, MAKELPARAM(point.x, point.y));
			}
		}
		if (wParam == 1)
		{
			KillTimer(window, 1);
			OpenSubmenu(state, state->hover);
		}
		if (wParam == kSubmenuCloseTimer)
		{
			KillTimer(window, kSubmenuCloseTimer);
			if (!CursorNear(window) && !CursorNear(state->owner)) state->done = true;
		}
		return 0;
	case WM_MOUSEWHEEL:
		if (IsScrollableMenu(state->kind) &&
			static_cast<int>(state->items.size()) > state->visibleRows)
		{
			const int direction = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -1 : 1;
			state->scrollOffset = min(
				max(0, state->scrollOffset + direction),
				static_cast<int>(state->items.size()) - state->visibleRows);
			state->hover = -1;
			InvalidateRect(window, nullptr, FALSE);
		}
		return 0;
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	{
		POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		RECT client;
		GetClientRect(window, &client);
		if (!PtInRect(&client, point))
		{
			state->done = true;
			if (IsActionSubmenu(state->kind))
			{
				POINT screenPoint = point;
				ClientToScreen(window, &screenPoint);
				RECT parentRect;
				GetWindowRect(state->owner, &parentRect);
				if (!PtInRect(&parentRect, screenPoint))
					PostMessage(state->owner, WM_CLOSE, 0, 0);
			}
		}
		else if (message == WM_LBUTTONDOWN)
			state->pressed = HitTest(state, point);
		return 0;
	}
	case WM_LBUTTONUP:
	{
		POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
		const int index = HitTest(state, point);
		if (state->pressed != index)
		{
			state->pressed = -1;
			return 0;
		}
		state->pressed = -1;
		if (index < 0) return 0;
		const MenuItem& item = state->items[index];
		if (item.command)
		{
			state->result = item.command;
			state->done = true;
			return 0;
		}
		if (!item.command && item.submenu != MenuKind::Root)
			OpenSubmenu(state, index);
		return 0;
	}
	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE)
		{
			state->done = true;
			return 0;
		}
		if (wParam == VK_UP || wParam == VK_DOWN || wParam == VK_HOME || wParam == VK_END)
		{
			const int count = static_cast<int>(state->items.size());
			const int direction = wParam == VK_UP || wParam == VK_END ? -1 : 1;
			int next = state->hover;
			if (wParam == VK_HOME || wParam == VK_END || next < 0) next = direction > 0 ? -1 : 0;
			for (int step = 0; step < count; ++step) {
				next = (next + direction + count) % count;
				if (state->items[next].separator || !state->items[next].enabled) continue;
				state->hover = next;
				if (next < state->scrollOffset) state->scrollOffset = next;
				if (next >= state->scrollOffset + state->visibleRows) state->scrollOffset = next - state->visibleRows + 1;
				InvalidateRect(window, nullptr, FALSE);
				break;
			}
			return 0;
		}
		if ((wParam == VK_RETURN || wParam == VK_SPACE || wParam == VK_RIGHT) && state->hover >= 0)
		{
			const auto& item = state->items[state->hover];
			if (item.enabled && !item.separator) {
				if (item.command && wParam != VK_RIGHT) { state->result = item.command; state->done = true; }
				else if (!item.command && item.submenu != MenuKind::Root) OpenSubmenu(state, state->hover);
			}
			return 0;
		}
		break;
	case WM_CLOSE:
		state->done = true;
		return 0;
	}
	return DefWindowProc(window, message, wParam, lParam);
}

bool RegisterWindowClass()
{
	static bool registered = false;
	if (registered) return true;
	WNDCLASSEX windowClass{};
	windowClass.cbSize = sizeof(windowClass);
	windowClass.style = CS_DROPSHADOW;
	windowClass.lpfnWndProc = WindowProc;
	windowClass.hInstance = GetModuleHandle(nullptr);
	windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
	windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
	windowClass.lpszClassName = kWindowClass;
	registered = RegisterClassEx(&windowClass) != 0 ||
		GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
	return registered;
}

UINT ShowPopup(HWND owner, POINT position, MenuKind kind,
	int x, int y, int scalePercent, bool locked,
	const std::vector<MenuItem>* rootItems, MaterialMenu material, int calendarTheme, int timeStyle, bool compact,
	LumeWidgetMenu::Scope scope, OrganizerMenuOptions organizer, int clockMaterial, bool dockText)
{
	if (!RegisterWindowClass()) return 0;
	// Own the graphics lifetime as well as the modal window. Some callers
	// render their widget with DirectWrite and have no GDI+ session of their own.
	struct GraphicsSession {
		ULONG_PTR token = 0;
		GraphicsSession() {
			Gdiplus::GdiplusStartupInput input;
			if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) token = 0;
		}
		~GraphicsSession() { if (token) Gdiplus::GdiplusShutdown(token); }
	} graphicsSession;
	if (!graphicsSession.token) return 0;
	MenuState state;
	state.owner = owner;
	wchar_t ownerClass[32]{};
	GetClassNameW(owner, ownerClass, 32);
	state.keepOwnerFocus = lstrcmpiW(ownerClass, L"EDIT") == 0;
	state.kind = kind;
	state.scope = scope;
	state.x = x;
	state.y = y;
	state.scalePercent = scalePercent;
	state.locked = locked;
	state.material = material;
	state.calendarTheme = calendarTheme;
	state.timeStyle = timeStyle;
	state.clockMaterial = clockMaterial;
	state.dockText = dockText;
	state.organizer = organizer;
	state.compact = compact && kind == MenuKind::Root;
	state.rowHeight = state.compact ? 30 : kind == MenuKind::Root ? kRootRowHeight : kSubmenuRowHeight;
	state.width = state.compact ? 176 : kind == MenuKind::Root ? kRootWidth :
		IsActionSubmenu(kind) ? 190 : kSubmenuWidth;
	if (rootItems) state.items = *rootItems;
	else BuildMenu(state, kind);

	HDC dpiContext = GetDC(owner);
	const UINT windowDpi = GetMenuWindowDpi(owner);
	const UINT dpi = windowDpi ? windowDpi :
		(dpiContext ? GetDeviceCaps(dpiContext, LOGPIXELSX) : 96);
	if (dpiContext) ReleaseDC(owner, dpiContext);
	state.scale = dpi ? dpi / 96.0 : 1.0;
	MONITORINFO monitorInfo{};
	monitorInfo.cbSize = sizeof(monitorInfo);
	const HMONITOR monitor = MonitorFromPoint(position, MONITOR_DEFAULTTONEAREST);
	GetMonitorInfo(monitor, &monitorInfo);
	const int maximumRows = max(5,
		(monitorInfo.rcWork.bottom - monitorInfo.rcWork.top - Scale(&state, Padding(&state) * 2)) /
		Scale(&state, state.rowHeight));
	state.visibleRows = min(static_cast<int>(state.items.size()), maximumRows);
	if (kind == MenuKind::Size)
	{
		const int selected = min(25, max(0, (scalePercent - 50) / 10));
		state.scrollOffset = min(max(0, selected - state.visibleRows / 2),
			static_cast<int>(state.items.size()) - state.visibleRows);
	}
	state.width = Scale(&state, state.width);
	state.height = ContentHeight(&state);

	if (IsActionSubmenu(kind) && position.x + state.width > monitorInfo.rcWork.right)
	{
		RECT parentRect;
		GetWindowRect(owner, &parentRect);
		position.x = parentRect.left - state.width + Scale(&state, kSubmenuOverlap);
	}
	position.x = min(position.x, monitorInfo.rcWork.right - state.width);
	position.y = min(position.y, monitorInfo.rcWork.bottom - state.height);
	position.x = max(position.x, monitorInfo.rcWork.left);
	position.y = max(position.y, monitorInfo.rcWork.top);

	state.window = CreateWindowEx(
		WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (state.keepOwnerFocus ? WS_EX_NOACTIVATE : 0),
		kWindowClass,
		L"",
		WS_POPUP,
		position.x,
		position.y,
		state.width,
		state.height,
		owner,
		nullptr,
		GetModuleHandle(nullptr),
		&state);
	if (!state.window) return 0;
    using lume::platform::windows::window_layer::Kind;
    lume::platform::windows::window_layer::Register(state.window,
        scope == LumeWidgetMenu::Scope::Application ? Kind::ExplicitTool : Kind::Popup, owner);

	const DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
	DwmSetWindowAttribute(state.window, DWMWA_WINDOW_CORNER_PREFERENCE,
		&corner, sizeof(corner));
	const int backdrop = 3;
	DwmSetWindowAttribute(state.window, static_cast<DWMWINDOWATTRIBUTE>(38),
		&backdrop, sizeof(backdrop));
	SetWindowRgn(state.window, CreateRoundRectRgn(0, 0,
		state.width + 1, state.height + 1, Scale(&state, 10), Scale(&state, 10)), TRUE);
	ShowWindow(state.window, state.keepOwnerFocus ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
	if (!state.keepOwnerFocus) SetForegroundWindow(state.window);
	SetCapture(state.window);

	MSG message{};
    bool quit=false;
    // A popup created with a child EDIT is owned by its top-level ancestor.
    // Destroying that EDIT therefore does not necessarily destroy the popup.
    // Stop after the dispatched callback if the original owner has gone away.
    while (!state.done && IsWindow(state.owner) && IsWindow(state.window))
	{
        const int got=GetMessage(&message,nullptr,0,0);
        if(got<=0){quit=got==0;break;}
		if (state.keepOwnerFocus && message.message >= WM_KEYFIRST && message.message <= WM_KEYLAST)
			message.hwnd = state.window;
		TranslateMessage(&message);
		DispatchMessage(&message);
	}
	if (GetCapture() == state.window)
		ReleaseCapture();
	DestroyWindow(state.window);
    if(quit)PostQuitMessage(static_cast<int>(message.wParam));
	return state.result;
}

using Role = LumeWidgetMenu::Role;
using Entry = LumeWidgetMenu::Entry;

Role WidgetRole(const MenuItem& item)
{
	if (item.separator) return Role::Separator;
	switch (item.submenu) {
	case MenuKind::Material: return Role::Material;
	case MenuKind::Size: return Role::Size;
	case MenuKind::Position: return Role::Position;
	case MenuKind::WeatherProvince: return Role::Location;
	case MenuKind::OrganizerDisplay: case MenuKind::OrganizerExpansion:
	case MenuKind::OrganizerLayout: return Role::Display;
	case MenuKind::TimeStyle: case MenuKind::CalendarTheme: case MenuKind::WeatherStyle:
	case MenuKind::SpectrumStyle: case MenuKind::PerformanceStyle: case MenuKind::PanelStyle:
		return Role::Style;
	default: break;
	}
	switch (item.command) {
	case 1: case IDM_CLOSESKIN: return Role::Close;
	case 2: return Role::Refresh;
	case LumeWidgetMenu::WeatherOpenLocation: return Role::Location;
	case 3: case LumeWidgetMenu::CreateCommand: return Role::Create;
	case 11: return Role::Settings;
	case 12: case IDM_LUME_WIDGET_LOCK: return Role::Lock;
	case 50: return Role::Edit;
	case 51: return Role::Delete;
	case LumeWidgetMenu::ClockDateCommand: case LumeWidgetMenu::ClockFlipCommand:
	case LumeWidgetMenu::ClockGridCommand: case LumeWidgetMenu::CountdownGridCommand: return Role::Toggle;
	default: return Role::Action;
	}
}

std::vector<Entry> WidgetChoices(const std::vector<MenuItem>& items)
{
	std::vector<Entry> result;
	result.reserve(items.size());
	for (const auto& item : items) {
		result.push_back({item.label, item.command, item.separator ? Role::Separator : Role::Action,
			item.checked, item.enabled, WidgetChoices(item.children)});
	}
	return result;
}

struct WidgetMenuOptions {
	std::optional<unsigned> color;
	std::optional<unsigned> highlightColor;
	std::optional<unsigned> panelColor;
	UINT colorCommand = IDM_LUME_WIDGET_COLOR;
	std::optional<int> positionMode;
};
MenuItem ExtraEntry(const Entry& entry) {
    const auto kind=entry.role==Role::Size?MenuKind::Size:entry.children.empty()?MenuKind::Root:MenuKind::Choices;
    MenuItem item{entry.label,entry.command,kind,
        entry.role==Role::Size?MenuIcon::Size:MenuIcon::None,false,entry.checked,entry.enabled,{},entry.color};
    for(const auto& child:entry.children)item.children.push_back(ExtraEntry(child));
    return item;
}

UINT ShowWidgetRoot(HWND owner, POINT point, MenuState& state,
	WidgetMenuOptions options = {}, std::optional<bool> canCreateChecklist = {},
	bool desktopWidget = true)
{
	// Desktop widgets own the glass on this HWND. The Dock has a separate
	// glass window, so its session supplies the effective selection instead.
	const bool allowLiquid = lume::platform::windows::SupportsLiquidGlass();
	const bool requestedLiquid = allowLiquid && desktopWidget && (state.clockMaterial >= 0
		? state.clockMaterial == 1 : state.material.selected == 8);
	if (requestedLiquid && lume::platform::windows::IsFrostFallback(owner)) {
		if (state.clockMaterial >= 0) state.clockMaterial = 2;
		else state.material.selected = 9;
	}
	const auto select = [&](UINT command) -> UINT {
		if (command == 8 && !allowLiquid) return 0;
		// The preference is already liquid. A retry needs no settings write.
		if (command == 8 && requestedLiquid && lume::platform::windows::RetryLiquid(owner)) return 0;
		return command;
	};
	const auto root = std::move(state.items);
	if (widgetPresenter) {
		std::vector<Entry> entries;
		bool hasCreate = false;
		for (const auto& item : root) {
			const auto role = WidgetRole(item);
			Entry entry{item.label, item.command, role, item.checked, item.enabled};
			entry.liquidRequested = role == Role::Material && requestedLiquid;
			if (!desktopWidget) {
				if (item.command == 12) entry.role = Role::Action;
				entry.useActionLabel = role == Role::Settings || role == Role::Close;
			}
			entry.color = item.color;
			if (!item.children.empty()) entry.children = WidgetChoices(item.children);
			else if (item.submenu != MenuKind::Root) {
				BuildMenu(state, item.submenu);
				entry.children = WidgetChoices(state.items);
			}
			entries.push_back(std::move(entry));
			if (role == Role::Create) hasCreate = true;
			if (role == Role::Material && options.color)
				entries.push_back({L"基础色", options.colorCommand, Role::Action, false, true, {}, options.color});
			if (role == Role::Material && options.highlightColor)
				entries.push_back({L"强调色", 22, Role::Action, false, true, {}, options.highlightColor});
			if (role == Role::Material && state.material.selected == kMaterialSolidCommand && options.panelColor)
				entries.push_back({L"背景基础色", LumeWidgetMenu::PanelColorCommand, Role::Action, false, true, {}, options.panelColor});
			if (role == Role::Material && options.positionMode) {
				const int mode = *options.positionMode;
				entries.push_back({L"位置", 0, Role::Position, false, true, {
					{L"自定义", IDM_LUME_WIDGET_POSITION, Role::Action, mode != 1 && mode != 2},
					{L"居中", IDM_LUME_WIDGET_CENTER, Role::Action, mode == 1},
					{L"水平居中", IDM_LUME_WIDGET_CENTER_HORIZONTAL, Role::Action, mode == 2}
				}});
			}
		}
		if (canCreateChecklist.has_value())
			entries.push_back({L"新建清单", 53, Role::Create, false, *canCreateChecklist});
		else if (desktopWidget && !hasCreate)
			entries.push_back({L"新建组件", LumeWidgetMenu::CreateCommand, Role::Create, false, false});
		if (const auto selected = widgetPresenter(owner, point, entries)) return select(*selected);
	}
	return select(ShowPopup(owner, point, MenuKind::Root, state.x, state.y, state.scalePercent, state.locked,
		&root, state.material, state.calendarTheme, state.timeStyle, false, state.scope, state.organizer, state.clockMaterial, state.dockText));
}
}

void LumeWidgetMenu::SetWidgetPresenter(Presenter presenter)
{
	widgetPresenter = presenter;
}

UINT LumeWidgetMenu::Show(HWND owner, POINT position, int x, int y,
	int scalePercent, bool locked, int timeStyle, int material, bool acrylicAvailable,
	std::optional<unsigned> color, int positionMode, const std::vector<Entry>& extra)
{
	MenuState state;
	state.x = x;
	state.y = y;
	state.scalePercent = scalePercent;
	state.locked = locked;
	state.timeStyle = timeStyle;
	state.clockMaterial = material;
	state.material = MaterialMenu{}.WithAcrylic(acrylicAvailable, material == 3);
	AddRootItems(&state);
	for(auto it=extra.rbegin();it!=extra.rend();++it)
		state.items.insert(state.items.begin()+2,ExtraEntry(*it));
	WidgetMenuOptions options;
	options.color = color.value_or(0xffffffu);
	options.positionMode = positionMode;
	return ShowWidgetRoot(owner, position, state, options);
}

UINT LumeWidgetMenu::ShowActions(HWND owner, POINT position, bool canRefresh,
	bool canCreate, bool compact, bool list, bool frosted, bool canMaterial,
	bool locked, bool canCalendarTheme, int calendarTheme, bool solid, const wchar_t* createLabel, bool none, bool supportsNone, bool acrylicAvailable, bool acrylic,
	std::optional<unsigned> calendarBaseColor, std::optional<unsigned> calendarAccentColor, unsigned panelColor)
{
	MenuState state;
	auto& items = state.items;
	if (createLabel)
		items.push_back({ createLabel, CreateCommand, MenuKind::Root, MenuIcon::Create });
	if (canCalendarTheme)
		items.push_back({ L"\u65e5\u5386\u6837\u5f0f", 0, MenuKind::CalendarTheme, MenuIcon::Color });
	if (canMaterial)
		items.push_back({ L"\u6750\u8d28\u8bbe\u7f6e", 0, MenuKind::Material, MenuIcon::Material });
	if (canRefresh)
		items.push_back({ L"\u5237\u65b0\u5929\u6c14", 2, MenuKind::Root, MenuIcon::Refresh });
	if (canCreate)
	{
		items.push_back({ compact ? L"\u5c55\u5f00\u6a21\u5f0f" : L"\u6536\u7f29\u6a21\u5f0f",
			compact ? 5u : 4u, MenuKind::Root, MenuIcon::Size });
		items.push_back({ list ? L"\u56fe\u6807\u6a21\u5f0f" : L"\u5217\u8868\u6a21\u5f0f",
			list ? 7u : 6u, MenuKind::Root, MenuIcon::Size });
		items.push_back({ L"\u65b0\u5efa\u6536\u7eb3", 3, MenuKind::Root, MenuIcon::Create });
	}
	if (!items.empty())
		items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
	items.push_back({ L"\u6253\u5f00\u8bbe\u7f6e", 11, MenuKind::Root, MenuIcon::Settings });
	items.push_back({ L"\u9501\u5b9a\u4f4d\u7f6e", 12, MenuKind::Root, MenuIcon::Lock, false, locked });
	items.push_back({ L"\u5173\u95ed\u7ec4\u4ef6", 1, MenuKind::Root, MenuIcon::Close });
    const auto material = canCalendarTheme ? MaterialMenu::Calendar(frosted,solid,none) :
        supportsNone ? MaterialMenu::Widget(frosted,none) : MaterialMenu::Glass(frosted);
	state.material = material.WithAcrylic(acrylicAvailable, acrylic);
	state.calendarTheme = calendarTheme;
	WidgetMenuOptions options;
	if (canCalendarTheme) {
		options.color = calendarBaseColor.value_or(0xffffffu);
		options.colorCommand = 23;
		options.highlightColor = calendarAccentColor.value_or(0x0a84ffu);
		options.panelColor = panelColor;
	}
	return ShowWidgetRoot(owner, position, state, options);
}
UINT LumeWidgetMenu::ShowWeather(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel, bool none, bool acrylicAvailable, bool acrylic, const std::string& city, bool sharedLocation, bool offerHourlyCurve)
{
	weatherMenuLocationCommands.clear();
	MenuItem location{L"手动定位", WeatherOpenLocation, MenuKind::Root, MenuIcon::Position};
	if (!sharedLocation) {
		location.command = 0;
		location.submenu = MenuKind::WeatherProvince;
		location.children = WeatherProvinceItems(WeatherMenuSelectedId(city));
		if (location.children.empty())
			location.children.push_back({L"地区列表不可用，打开设置", 11, MenuKind::Root});
	}
	MenuState state;
	auto& items = state.items;
	items = {
		{ L"天气样式", 0, MenuKind::WeatherStyle, MenuIcon::Color, false, false, true, WeatherStyleItems(style, offerHourlyCurve) },
		{ L"材质设置", 0, MenuKind::Material, MenuIcon::Material },
		{ L"刷新天气", 2, MenuKind::Root, MenuIcon::Refresh },
		std::move(location),
		{ L"", 0, MenuKind::Root, MenuIcon::None, true },
		{ L"打开设置", 11, MenuKind::Root, MenuIcon::Settings },
		{ L"锁定位置", 12, MenuKind::Root, MenuIcon::Lock, false, locked },
		{ L"关闭组件", 1, MenuKind::Root, MenuIcon::Close }
	};
	if (createLabel)
		items.insert(items.begin(), { createLabel, CreateCommand, MenuKind::Root, MenuIcon::Create });
	state.material = MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic);
	return ShowWidgetRoot(owner, position, state);
}
std::optional<std::string> LumeWidgetMenu::WeatherLocationFromCommand(UINT command)
{
	const auto found = weatherMenuLocationCommands.find(command);
	return found == weatherMenuLocationCommands.end() ? std::optional<std::string>{} : found->second;
}
UINT LumeWidgetMenu::ShowPerformance(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel,
	bool none, bool acrylicAvailable, bool acrylic, unsigned color)
{
	(void)owner;
	(void)position;
	MenuState state;
	auto& items = state.items;
	items = {
		{ L"性能样式", 0, MenuKind::PerformanceStyle, MenuIcon::Color },
		{ L"材质设置", 0, MenuKind::Material, MenuIcon::Material },
		{ L"", 0, MenuKind::Root, MenuIcon::None, true },
		{ L"打开设置", 11, MenuKind::Root, MenuIcon::Settings },
		{ L"锁定位置", 12, MenuKind::Root, MenuIcon::Lock, false, locked },
		{ L"关闭组件", 1, MenuKind::Root, MenuIcon::Close }
	};
	if (createLabel)
		items.insert(items.begin(), { createLabel, CreateCommand, MenuKind::Root, MenuIcon::Create });
	performanceMenuStyle = style;
	state.material = MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic);
	WidgetMenuOptions options;
	if (style == 2 || style == 3) options.color = color;
	return ShowWidgetRoot(owner, position, state, options);
}
UINT LumeWidgetMenu::ShowPanel(HWND owner, POINT position, const std::vector<PanelEntry>& actions, const wchar_t* styleTitle,
	const std::vector<std::wstring>& styles, int style, bool frosted, bool locked, const wchar_t* createLabel, bool none, bool acrylicAvailable, bool acrylic, int scalePercent)
{
	MenuState state;
	auto& items = state.items;
	std::vector<MenuItem> colorItems;
	if (createLabel) items.push_back({ createLabel, CreateCommand, MenuKind::Root, MenuIcon::Create });
	for (std::size_t index = 0; index < actions.size(); ++index) {
		const auto icon = actions[index].icon == PanelIcon::Refresh ? MenuIcon::Refresh :
			actions[index].icon == PanelIcon::Reset ? MenuIcon::Reset : actions[index].icon == PanelIcon::Color ? MenuIcon::Color : MenuIcon::None;
		const auto command = actions[index].command ? actions[index].command :
			PanelActionCommand + static_cast<UINT>(index);
		MenuItem item{ actions[index].label, command, MenuKind::Root, icon, false, actions[index].checked, true, {}, actions[index].color };
		if (actions[index].color) colorItems.push_back(std::move(item));
		else items.push_back(std::move(item));
	}
	if (!items.empty()) items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
	items.push_back({ styleTitle, 0, MenuKind::PanelStyle, MenuIcon::Color });
	if(scalePercent>0) {
		state.scalePercent=scalePercent;
		items.push_back({L"组件大小",0,MenuKind::Size,MenuIcon::Size});
	}
	items.push_back({ L"材质设置", 0, MenuKind::Material, MenuIcon::Material });
	items.insert(items.end(), std::make_move_iterator(colorItems.begin()), std::make_move_iterator(colorItems.end()));
	items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
	items.push_back({ L"打开设置", 11, MenuKind::Root, MenuIcon::Settings });
	items.push_back({ L"锁定位置", 12, MenuKind::Root, MenuIcon::Lock, false, locked });
	items.push_back({ L"关闭组件", 1, MenuKind::Root, MenuIcon::Close });
	panelMenuStyles = styles;
	panelMenuStyle = style;
	state.material = MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic);
	return ShowWidgetRoot(owner, position, state);
}
UINT LumeWidgetMenu::ShowSpectrum(HWND owner, POINT position, const lume::spectrum::Preferences& preferences,
	int scalePercent, int x, int y, const wchar_t* createLabel)
{
	namespace spectrum = lume::spectrum;
	const auto choices = [](UINT base, int minimum, int maximum, int current) {
		std::vector<MenuItem> values;
		values.reserve(maximum - minimum + 1);
		for (int value = minimum; value <= maximum; ++value)
			values.push_back({std::to_wstring(value) + L" DIP", base + static_cast<UINT>(value),
				MenuKind::Root, MenuIcon::None, false, value == current});
		return values;
	};
	const auto& bars = preferences.Current();
	const bool locked = preferences.window.locked;
	MenuState state;
	auto& items = state.items;
	items = {
		{ L"音频样式", 0, MenuKind::SpectrumStyle, MenuIcon::Color },
		{ L"组件大小", 0, MenuKind::Size, MenuIcon::Size },
		{ L"线条宽度", 0, MenuKind::SpectrumBar, MenuIcon::Size, false, false, true,
			choices(SpectrumWidthBase, spectrum::MinBarWidth, spectrum::MaxBarWidth, bars.barWidth) },
		{ L"线条间距", 0, MenuKind::SpectrumBar, MenuIcon::Size, false, false, true,
			choices(SpectrumGapBase, spectrum::MinBarGap, spectrum::MaxBarGap, bars.barGap) }
	};
	if (preferences.style == spectrum::Style::Blocks)
		items.push_back({L"组件颜色", IDM_LUME_WIDGET_COLOR, MenuKind::Root, MenuIcon::Color,
			false, false, true, {}, static_cast<unsigned>(bars.color)});
	items.insert(items.end(), {
		{ L"位置", 0, MenuKind::Position, MenuIcon::Position },
		{ L"", 0, MenuKind::Root, MenuIcon::None, true },
		{ L"打开设置", 11, MenuKind::Root, MenuIcon::Settings },
		{ L"锁定位置", 12, MenuKind::Root, MenuIcon::Lock, false, locked },
		{ L"关闭组件", 1, MenuKind::Root, MenuIcon::Close }
	});
	if (createLabel)
		items.insert(items.begin(), { createLabel, CreateCommand, MenuKind::Root, MenuIcon::Create });
	state.x = x;
	state.y = y;
	state.scalePercent = scalePercent;
	state.locked = locked;
	state.timeStyle = static_cast<int>(preferences.style);
	state.material = MaterialMenu::Widget(false, true);
	return ShowWidgetRoot(owner, position, state);
}
UINT LumeWidgetMenu::ShowRadial(HWND owner, POINT position, bool frosted, bool none, bool acrylicAvailable, bool acrylic)
{
    std::vector<MenuItem> items {
        { L"\u6750\u8d28\u8bbe\u7f6e", 0, MenuKind::Material, MenuIcon::Material },
        { L"\u81ea\u5b9a\u4e49\u5feb\u6377\u952e", 13, MenuKind::Root, MenuIcon::Settings },
        { L"", 0, MenuKind::Root, MenuIcon::None, true },
        { L"\u6253\u5f00\u8bbe\u7f6e", 11, MenuKind::Root, MenuIcon::Settings },
        { L"\u5173\u95ed\u8f6e\u76d8", 1, MenuKind::Root, MenuIcon::Close }
    };
    return ShowPopup(owner, position, MenuKind::Root, 0, 0, 100, false, &items, MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic));
}
UINT LumeWidgetMenu::ShowOrganizer(HWND owner,POINT position,bool collapsed,bool list,bool frosted,bool locked,bool none, bool acrylicAvailable, bool acrylic,unsigned textColor)
{
    MenuState state;
    state.items = {
        {L"显示方式",0,MenuKind::OrganizerDisplay,MenuIcon::Size},
        {L"新建收纳",3,MenuKind::Root,MenuIcon::Create},
        {L"材质设置",0,MenuKind::Material,MenuIcon::Material},
        {L"",0,MenuKind::Root,MenuIcon::None,true},
        {L"打开设置",11,MenuKind::Root,MenuIcon::Settings},
        {L"锁定位置",12,MenuKind::Root,MenuIcon::Lock,false,locked},
        {L"关闭组件",1,MenuKind::Root,MenuIcon::Close}
    };
	state.material = MaterialMenu::Widget(frosted,none,OrganizerMaterialNone).WithAcrylic(acrylicAvailable, acrylic);
	state.organizer = {collapsed, list};
	WidgetMenuOptions options;
	if (widgetPresenter) {
		state.items.erase(state.items.begin());
		state.items.insert(state.items.begin(), {
			{L"展开方式",0,MenuKind::OrganizerExpansion,MenuIcon::Size},
			{L"显示方式",0,MenuKind::OrganizerLayout,MenuIcon::Size},
			{L"重命名",OrganizerRenameCommand},
			{L"图标设置",OrganizerIconsCommand}
		});
		options.color = textColor;
		options.colorCommand = OrganizerTextColorCommand;
	}
	return ShowWidgetRoot(owner, position, state, options);
}

UINT LumeWidgetMenu::ShowOrganizerSystemItem(HWND owner, POINT position)
{
    const std::vector<MenuItem> items {
        {L"打开", OrganizerOpenSystemItem},
        {L"从收纳移除", OrganizerRemoveIcon, MenuKind::Root, MenuIcon::Close}
    };
    return ShowPopup(owner, position, MenuKind::Root, 0, 0, 100, false, &items, {});
}

UINT LumeWidgetMenu::ShowItems(HWND owner, POINT position, const std::vector<Action>& actions, bool compact, Scope scope)
{
    if (actions.empty()) return 0;
    std::vector<MenuItem> items;
    for (const auto& action : actions)
        items.push_back({action.label, action.command, MenuKind::Root, MenuIcon::None,
            action.label.empty() && !action.command, false, action.enabled});
    return ShowPopup(owner, position, MenuKind::Root, 0, 0, 100, false, &items, {}, 0, 0, compact, scope);
}

UINT LumeWidgetMenu::ShowNotes(HWND owner, POINT position, bool frosted, bool locked, bool acrylic)
{
    std::vector<MenuItem> items {
        { L"新建便签", 3, MenuKind::Root, MenuIcon::Create },
        { L"材质设置", 0, MenuKind::Material, MenuIcon::Material },
        { L"", 0, MenuKind::Root, MenuIcon::None, true },
        { L"打开设置", 11, MenuKind::Root, MenuIcon::Settings },
        { L"锁定位置", 12, MenuKind::Root, MenuIcon::Lock, false, locked },
        { L"关闭便签", 1, MenuKind::Root, MenuIcon::Close }
    };
    return ShowPopup(owner, position, MenuKind::Root, 0, 0, 100, false, &items, MaterialMenu::Glass(frosted).WithAcrylic(true, acrylic));
}

namespace {
using lume::platform::windows::dock_ui::Text;

UINT DockPopup(HWND owner, POINT position, bool frosted, bool none, bool startPinned,
               bool canPin, bool canRemove, bool canCloseWindow, bool acrylicAvailable, bool acrylic)
{
    using M = LumeWidgetMenu;
    std::vector<MenuItem> items {
        { Text(L"新建收纳", L"新增收納", L"New collection"), 40, MenuKind::Root, MenuIcon::Create },
    };
    if (widgetPresenter) {
        items.push_back({Text(L"外观", L"外觀", L"Appearance"), M::DockAppearanceCommand, MenuKind::Root, MenuIcon::Material});
        items.push_back({Text(L"动画", L"動畫", L"Animation"), M::DockAnimationCommand, MenuKind::Root, MenuIcon::Settings});
    }
    items.push_back({Text(L"材质设置", L"材質設定", L"Material settings"), 0, MenuKind::Material, MenuIcon::Material});
    if (canPin) items.push_back({Text(L"固定到 Dock", L"固定至 Dock", L"Pin to Dock"), 20, MenuKind::Root, MenuIcon::Pin});
    if (!startPinned) items.push_back({Text(L"添加开始菜单", L"新增開始功能表", L"Add Start menu"), M::AddStartMenu, MenuKind::Root, MenuIcon::Create});
    items.push_back({L"", 0, MenuKind::Root, MenuIcon::None, true});
    items.push_back({Text(L"打开设置", L"開啟設定", L"Open settings"), 11, MenuKind::Root, MenuIcon::Settings});
    if (canCloseWindow) items.push_back({Text(L"关闭窗口", L"關閉視窗", L"Close window"), 24, MenuKind::Root, MenuIcon::Close});
    if (canRemove) items.push_back({Text(L"移除图标", L"移除圖示", L"Remove icon"), 21, MenuKind::Root, MenuIcon::Close});
    items.push_back({Text(L"关闭 Dock", L"關閉 Dock", L"Close Dock"), 1, MenuKind::Root, MenuIcon::Close});
    MenuState state;
    state.items = std::move(items);
    state.material = MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic);
    state.dockText = true;
    return ShowWidgetRoot(owner, position, state, {}, {}, false);
}
}

UINT LumeWidgetMenu::ShowDock(HWND owner, POINT position, bool frosted, bool none, bool startPinned, bool acrylicAvailable, bool acrylic)
{
    return DockPopup(owner, position, frosted, none, startPinned, false, false, false, acrylicAvailable, acrylic);
}

UINT LumeWidgetMenu::ShowIsland(HWND owner, POINT position, bool frosted, bool none, bool editCountdown, bool acrylicAvailable, bool acrylic)
{
    std::vector<MenuItem> items {
        { L"材质设置", 0, MenuKind::Material, MenuIcon::Material },
        { L"", 0, MenuKind::Root, MenuIcon::None, true },
        { L"打开设置", 11, MenuKind::Root, MenuIcon::Settings },
        { L"关闭组件", 1, MenuKind::Root, MenuIcon::Close }
    };
    if (editCountdown) items.insert(items.begin(), { L"编辑倒数日", 12, MenuKind::Root, MenuIcon::Settings });
    MenuState state;
    state.items = std::move(items);
    state.material = MaterialMenu::Widget(frosted,none).WithAcrylic(acrylicAvailable, acrylic);
    // The island keeps its plain background when glass is off.
    state.material.noneLabel = L"普通材质";
    return ShowWidgetRoot(owner, position, state, {}, {}, false);
}

UINT LumeWidgetMenu::ShowDockItem(HWND owner, POINT position, bool pinned, bool removable,
                                  bool inCollection, bool dockActions, bool frosted, bool none, bool runningItem, bool startPinned, bool acrylicAvailable, bool acrylic,
                                  bool canReveal)
{
    if (dockActions)
        return DockPopup(owner, position, frosted, none, startPinned, !pinned, pinned, runningItem, acrylicAvailable, acrylic);
    wchar_t ownerClass[64]{};
    if (GetClassNameW(owner, ownerClass, 64) &&
        (!wcscmp(ownerClass, lume::window_ids::LaunchpadClass) || !wcscmp(ownerClass, lume::window_ids::CollectionPopupClass))) {
        std::vector<Action> actions;
        actions.push_back({pinned ? Text(L"移除图标", L"移除圖示", L"Remove icon") :
            Text(L"固定到 Dock", L"固定至 Dock", L"Pin to Dock"), pinned ? 21u : 20u});
        if (canReveal) actions.push_back({Text(L"打开所在位置", L"開啟所在位置", L"Open file location"), 22});
        if (inCollection) {
            actions.push_back({L"", 0});
            actions.push_back({Text(L"移出收纳", L"移出收納", L"Remove from collection"), 42});
        } else if (removable) {
            actions.push_back({L"", 0});
            actions.push_back({Text(L"从启动台移除", L"從啟動台移除", L"Remove from Launchpad"), 23});
        }
        if (runningItem) {
            actions.push_back({L"", 0});
            actions.push_back({Text(L"关闭窗口", L"關閉視窗", L"Close window"), 24});
        }
        return ShowLaunchpadMenu(owner, position, actions);
    }
    std::vector<MenuItem> items;
    if (!pinned)
        items.push_back({ Text(L"固定到 Dock", L"固定至 Dock", L"Pin to Dock"), 20, MenuKind::Root, MenuIcon::Pin });
    else
        items.push_back({ Text(L"移除图标", L"移除圖示", L"Remove icon"), 21, MenuKind::Root, MenuIcon::Close });
    if (canReveal) items.push_back({ Text(L"打开所在位置", L"開啟所在位置", L"Open file location"), 22, MenuKind::Root, MenuIcon::Position });
    if (inCollection)
    {
        items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
        items.push_back({ Text(L"移出收纳", L"移出收納", L"Remove from collection"), 42, MenuKind::Root, MenuIcon::Close });
    }
    else if (removable)
    {
        items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
        items.push_back({ Text(L"从启动台移除", L"從啟動台移除", L"Remove from Launchpad"), 23, MenuKind::Root, MenuIcon::Close });
    }
    if (runningItem) {
        items.push_back({ L"", 0, MenuKind::Root, MenuIcon::None, true });
        items.push_back({ Text(L"关闭窗口", L"關閉視窗", L"Close window"), 24, MenuKind::Root, MenuIcon::Close });
    }
    return ShowPopup(owner, position, MenuKind::Root, 0, 0, 100, false, &items);
}

namespace {
LRESULT CALLBACK LaunchpadAddMenuProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                           UINT_PTR, DWORD_PTR data)
{
    auto& appearance = *reinterpret_cast<lume::platform::windows::ShellMenuAppearance*>(data);
    if (message == WM_INITMENUPOPUP) {
        const auto popup = reinterpret_cast<HMENU>(wparam);
        appearance.BeforeInitialize(popup);
        const auto result = DefSubclassProc(window, message, wparam, lparam);
        appearance.AfterInitialize(popup);
        return result;
    }
    LRESULT result = 0;
    if (appearance.HandleMessage(message, wparam, lparam, result)) return result;
    return DefSubclassProc(window, message, wparam, lparam);
}
UINT ShowLaunchpadMenu(HWND owner, POINT position, const std::vector<LumeWidgetMenu::Action>& items)
{
    if (!IsWindow(owner)) return 0;
    const auto menu = CreatePopupMenu();
    if (!menu) return 0;
    for (const auto& item : items) {
        if (!AppendMenuW(menu, item.label.empty() ? MF_SEPARATOR : MF_STRING | (item.enabled ? MF_ENABLED : MF_GRAYED), item.command, item.label.c_str())) {
            DestroyMenu(menu);
            return 0;
        }
    }
    UINT command = 0;
    {
        lume::platform::windows::ShellMenuAppearance appearance(owner, position);
        const auto id = reinterpret_cast<UINT_PTR>(&appearance);
        if (SetWindowSubclass(owner, LaunchpadAddMenuProcedure, id, reinterpret_cast<DWORD_PTR>(&appearance))) {
            SetForegroundWindow(owner);
            command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, position.x, position.y, owner, nullptr);
            if (IsWindow(owner)) {
                RemoveWindowSubclass(owner, LaunchpadAddMenuProcedure, id);
                PostMessageW(owner, WM_NULL, 0, 0);
            }
        }
    }
    DestroyMenu(menu);
    return command;
}
}

UINT LumeWidgetMenu::ShowLaunchpadAdd(HWND owner, POINT position)
{
    return ShowLaunchpadMenu(owner, position, {
        { Text(L"添加文件", L"新增檔案", L"Add files"), 30 },
        { Text(L"新建收纳", L"新增收納", L"New collection"), 40 }
    });
}

UINT LumeWidgetMenu::ShowLaunchpadCollection(HWND owner, POINT position, bool dockActions, bool pinned)
{
    std::vector<Action> items {
        { Text(L"重命名", L"重新命名", L"Rename"), 40 },
        { L"", 0 },
        { Text(L"删除收纳", L"刪除收納", L"Delete collection"), 41 }
    };
    if (dockActions) items.insert(items.begin(), {pinned ? Text(L"从 Dock 移除", L"從 Dock 移除", L"Remove from Dock") : Text(L"添加到 Dock", L"新增至 Dock", L"Add to Dock"), pinned ? 45u : 44u});
    return ShowLaunchpadMenu(owner, position, items);
}

UINT LumeWidgetMenu::ShowLaunchpadAddKind(HWND owner, POINT position)
{
    return ShowLaunchpadMenu(owner, position, {
        { Text(L"文件…", L"檔案…", L"File…"), 30 },
        { Text(L"文件夹…", L"資料夾…", L"Folder…"), 31 }
    });
}

UINT LumeWidgetMenu::ShowScreenshotPin(HWND owner, POINT position)
{
    return ShowItems(owner, position, {{L"复制", 1}, {L"保存", 2}, {L"100% 缩放", 3}, {L"关闭", 4}});
}

UINT LumeWidgetMenu::ShowTodayTodo(HWND owner,POINT position,bool item,bool writable,bool canCreate,bool frosted,bool locked,bool solid,bool none, bool acrylicAvailable, bool acrylic,unsigned panelColor,unsigned textColor){
    MenuState state;
    auto& items = state.items;
    if(item){
        items.push_back({L"编辑待办",50,MenuKind::Root,MenuIcon::Settings,false,false,writable});
        items.push_back({L"删除待办",51,MenuKind::Root,MenuIcon::Close,false,false,writable});
        items.push_back({L"",0,MenuKind::Root,MenuIcon::None,true});
    }
    items.push_back({L"新建待办",52,MenuKind::Root,MenuIcon::Create,false,false,writable});
    items.push_back({L"材质设置",0,MenuKind::Material,MenuIcon::Material});
    items.push_back({L"",0,MenuKind::Root,MenuIcon::None,true});
    items.push_back({L"打开设置",11,MenuKind::Root,MenuIcon::Settings});
    items.push_back({L"锁定位置",12,MenuKind::Root,MenuIcon::Lock,false,locked});
    items.push_back({L"关闭组件",1,MenuKind::Root,MenuIcon::Close});
    state.material = MaterialMenu::Calendar(frosted,solid,none).WithAcrylic(acrylicAvailable, acrylic);
    WidgetMenuOptions options;
    options.color = textColor;
    options.colorCommand = TextColorCommand;
    options.panelColor = panelColor;
    return ShowWidgetRoot(owner, position, state, options, canCreate);
}
