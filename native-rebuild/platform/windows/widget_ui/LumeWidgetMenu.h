#pragma once
#include <windows.h>
#include <optional>
#include <string>
#include <vector>

namespace lume::spectrum { struct Preferences; }

class LumeWidgetMenu
{
public:
	// A host may present desktop widget roots on its UI thread. Returning zero
	// cancels the menu; nullopt asks for the existing native popup instead.
	enum class Role { Action, Style, Material, Size, Position, Location, Display, Create,
		Settings, Lock, Close, Refresh, Edit, Delete, Separator, Toggle };
	struct Entry {
		std::wstring label;
		UINT command = 0;
		Role role = Role::Action;
		bool checked = false;
		bool enabled = true;
		std::vector<Entry> children{};
		std::optional<unsigned> color{}; // 0xRRGGBB
		bool useActionLabel = false;
		bool liquidRequested = false; // Follow a late fallback while this menu is open.
	};
	using Presenter = std::optional<UINT> (*)(HWND, POINT, const std::vector<Entry>&);
	static void SetWidgetPresenter(Presenter);

	// 共用 Windows 原生菜单交互；返回命令由调用方处理，0 为取消。
	// ShowActions: 11 打开设置，其余命令保持调用方约定。
	// createLabel: "新建天气" and the like, the first entry when given; it returns CreateCommand.
	static constexpr UINT CreateCommand = 1460;
	static constexpr UINT AcrylicCommand = 1461;
	static constexpr UINT PanelColorCommand = 21;
	static constexpr UINT TextColorCommand = 23;
	static constexpr UINT OrganizerRenameCommand = 24;
	static constexpr UINT OrganizerIconsCommand = 25;
	static constexpr UINT OrganizerTextColorCommand = 26;
	static UINT ShowActions(HWND owner, POINT position, bool canRefresh, bool canCreate, bool compact = false, bool list = false, bool frosted = false, bool canMaterial = false, bool locked = false, bool canCalendarTheme = false, int calendarTheme = 0, bool solid = false, const wchar_t* createLabel = nullptr, bool none = false, bool supportsNone = true, bool acrylicAvailable = false, bool acrylic = false,
		std::optional<unsigned> calendarBaseColor = {}, std::optional<unsigned> calendarAccentColor = {}, unsigned panelColor = 0x2c2c2e);
	static UINT Show(HWND owner, POINT position, int x, int y,
		int scalePercent, bool locked, int timeStyle = 0, int material = -1, bool acrylicAvailable = false,
		std::optional<unsigned> color = {}, int positionMode = 0, const std::vector<Entry>& extra = {});
    // Radial popup has no draggable position; command 13 opens shortcut settings.
	static UINT ShowRadial(HWND owner, POINT position, bool frosted, bool none = false, bool acrylicAvailable = false, bool acrylic = false);
    static constexpr UINT OrganizerRemoveIcon=13, OrganizerDeleteIcon=14, OrganizerOpenSystemItem=40, OrganizerMaterialNone=93;
    static UINT ShowOrganizer(HWND, POINT, bool collapsed, bool list, bool frosted, bool locked,
                              bool none = false, bool acrylicAvailable = false, bool acrylic = false,
                              unsigned textColor = 0xffffff);
    static UINT ShowOrganizerSystemItem(HWND, POINT);
    // 50 edit, 51 delete, 52 new task, 53 new checklist; other widget commands unchanged.
    static UINT ShowTodayTodo(HWND, POINT, bool item, bool writable, bool canCreate, bool frosted, bool locked, bool solid = false, bool none = false, bool acrylicAvailable = false, bool acrylic = false, unsigned panelColor = 0x2c2c2e, unsigned textColor = 0xffffff);
    static UINT ShowNotes(HWND owner, POINT position, bool frosted, bool locked, bool acrylic = false);
    static constexpr UINT AddStartMenu = 60;
    static constexpr UINT DockAppearanceCommand = 61, DockAnimationCommand = 62;
    // Material submenu adds "无材质" (command 7) for a Dock without glass.
    static UINT ShowDock(HWND owner, POINT position, bool frosted, bool none = false, bool startPinned = true, bool acrylicAvailable = false, bool acrylic = false);
    // Dynamic island: 8/9 material, 7 none, 11 settings, 12 countdown edit, 1 close.
    static UINT ShowIsland(HWND owner, POINT position, bool frosted, bool none, bool editCountdown, bool acrylicAvailable = false, bool acrylic = false);
    // Dock or launchpad item: 20 pin, 21 unpin, 22 open location, 23 remove from launchpad.
    static UINT ShowDockItem(HWND owner, POINT position, bool pinned, bool removable,
                             bool inCollection = false, bool dockActions = false, bool frosted = false, bool none = false,
                              bool runningItem = false, bool startPinned = true, bool acrylicAvailable = false, bool acrylic = false,
                              bool canReveal = true);
    // Launchpad add button: a single "add files" entry plus "new collection",
    // followed by a small file/folder choice for the add entry.
    static UINT ShowLaunchpadAdd(HWND owner, POINT position);
    static UINT ShowLaunchpadAddKind(HWND owner, POINT position);
    // Launchpad collection tile: 40 rename, 41 delete (contents return to the grid).
    static UINT ShowLaunchpadCollection(HWND owner, POINT position, bool dockActions = false, bool pinned = false);
	struct Action { std::wstring label; UINT command=0; bool enabled=true; };
	// Application menus are explicitly invoked tools (for example the tray),
	// independent of desktop-widget visibility and fullscreen suppression.
	enum class Scope { Desktop, Application };
	// Compact text-only layout for short menus such as the application tray.
	static UINT ShowItems(HWND owner, POINT position, const std::vector<Action>& items, bool compact = false,
		Scope scope = Scope::Desktop);
	static UINT ShowScreenshotPin(HWND owner, POINT position);
	// 天气：样式子菜单返回 WeatherStyleCommand + 0..3，其余同 ShowActions。
	static constexpr UINT WeatherStyleCommand = 1440;
	static constexpr UINT WeatherOpenLocation = 1444;
	static constexpr UINT WeatherRainfallCommand = 1462;
	static constexpr UINT WeatherLocationCommandFirst = 30000;
	static UINT ShowWeather(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr, bool none = false, bool acrylicAvailable = false, bool acrylic = false, const std::string& city = "auto", bool sharedLocation = false, bool offerHourlyCurve = true);
	static std::optional<std::string> WeatherLocationFromCommand(UINT command);
	// 性能：样式子菜单返回 PerformanceStyleCommand + 0..2；样式二、三支持基础色 (IDM_LUME_WIDGET_COLOR)。
	static constexpr UINT PerformanceStyleCommand = 1450;
	// A widget with actions of its own and a list of styles (the tomato timer,
	// the countdown). Returns PanelActionCommand + the entry's index,
	// PanelStyleCommand + the style's index, or the usual 1/8/9/11/12 and
	// CreateCommand.
	static constexpr UINT PanelStyleCommand = 1480;
	static constexpr UINT PanelActionCommand = 1500;  // Styles take 1480..1499.
	static constexpr UINT PanelAccentColorCommand = 1521;
	static constexpr UINT ClockDateCommand=1540, ClockFlipCommand=1542,
		ClockGridCommand=1543, ClockAccentCommand=1544, CountdownEditCommand=1545, CountdownGridCommand=1546,
		Clock12HourCommand=1547, Clock24HourCommand=1548;
	static constexpr UINT ClockSolidCommand=1549, ClockPanelColorCommand=1550;
	enum class PanelIcon { None, Refresh, Reset, Color };
	struct PanelEntry {
		std::wstring label;
		PanelIcon icon = PanelIcon::None;
		UINT command = 0;
		std::optional<unsigned> color{};
		bool checked=false;
	};
	static UINT ShowPanel(HWND owner, POINT position, const std::vector<PanelEntry>& actions, const wchar_t* styleTitle,
		const std::vector<std::wstring>& styles, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr, bool none = false, bool acrylicAvailable = false, bool acrylic = false, int scalePercent = 0);
	// 日历样式五..八 (the square styles): CalendarSquareCommand + 0..3.
	static constexpr UINT CalendarSquareCommand = 1470;
	static UINT ShowPerformance(HWND owner, POINT position, int style, bool frosted, bool locked, const wchar_t* createLabel = nullptr,
		bool none = false, bool acrylicAvailable = false, bool acrylic = false, unsigned color = 0xffffffu);
	static constexpr UINT SpectrumWidthBase = 1600, SpectrumGapBase = 1630;
	static UINT ShowSpectrum(HWND owner, POINT position, const lume::spectrum::Preferences& preferences,
		int scalePercent, int x, int y, const wchar_t* createLabel = nullptr);
};
