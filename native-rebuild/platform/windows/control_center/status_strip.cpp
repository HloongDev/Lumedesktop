#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/control_center/input_profiles.h"
#include "platform/windows/control_center/status_glyph.h"
#include "platform/windows/dock/dock_text.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <shellapi.h>
#include <windowsx.h>
#include <cmath>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {
using Icon = StatusStrip::Icon;
using Entry = LumeWidgetMenu::Entry;
using Role = LumeWidgetMenu::Role;
using dock_ui::Text;
thread_local StatusStrip::Menu showMenu = nullptr;
thread_local std::vector<std::pair<const void*, std::vector<RECT>>> topBarRegions;
constexpr wchar_t ClassName[] = L"LumeNativeDesktopStatusIcons";
constexpr int Height = 26;
constexpr UINT RefreshMessage = WM_APP + 0x2d;

std::wstring DateTime(bool full = false) {
    const bool en = dock_ui::English();
    const auto locale = Text(L"zh-CN", L"zh-TW", L"en-US");
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t date[80]{}, time[40]{};
    GetDateFormatEx(locale, 0, &now, en ? (full ? L"dddd, MMMM d, yyyy" : L"ddd MMM d")
        : (full ? L"yyyy年M月d日 dddd" : L"M月d日 ddd"), date, 80, nullptr);
    GetTimeFormatEx(locale, 0, &now, L"HH:mm", time, 40);
    return std::wstring(date) + L"  " + time;
}
UINT Choose(HWND owner, RECT anchor, const std::vector<Entry>& entries) {
    const POINT at{anchor.left, anchor.bottom + MulDiv(5, GetDpiForWindow(owner), 96)};
    if (showMenu) {
        if (const auto selected = showMenu(owner, at, entries, StatusStrip::MenuKind::Standard)) return *selected;
        if (!IsWindow(owner)) return 0;
    }
    const auto menu = CreatePopupMenu();
    if (!menu) return 0;
    for (const auto& item : entries)
        AppendMenuW(menu, item.role == Role::Separator ? MF_SEPARATOR :
            (MF_STRING | (item.checked ? MF_CHECKED : 0) | (item.enabled ? 0 : MF_GRAYED)),
            item.command, item.label.c_str());
    const auto command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, owner, nullptr);
    DestroyMenu(menu);
    return command;
}
void Settings(HWND owner, const wchar_t* uri) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(owner, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
}
}

void StatusStrip::SetMenu(Menu menu) { showMenu = menu; }
std::optional<UINT> StatusStrip::PresentMenu(HWND owner, POINT point, const std::vector<Entry>& entries, MenuKind kind) {
    return showMenu ? showMenu(owner, point, entries, kind) : std::nullopt;
}

void StatusStrip::InputMenu(HWND owner, RECT anchor, HWND targetWindow) {
    const auto target = input_profiles::Identify(targetWindow?targetWindow:GetForegroundWindow());
    const auto profiles = input_profiles::Read(target.window);
    std::vector<Entry> entries;
    if(const auto native=input_profiles::ChineseMode(target.window)) {
        entries.push_back({Text(L"中文输入",L"中文輸入",L"Chinese input"),2,Role::Action,*native,true});
        entries.push_back({Text(L"英文输入",L"英文輸入",L"English input"),3,Role::Action,!*native,true});
        entries.push_back({L"",0,Role::Separator});
    }
    unsigned profileIndex=0;
    for (const auto& profile : profiles)
        entries.push_back({profile.name, 100 + profileIndex++,
            Role::Action, profile.checked, target.thread != 0});
    if (!entries.empty()) entries.push_back({L"", 0, Role::Separator});
    entries.push_back({Text(L"键盘设置…", L"鍵盤設定…", L"Keyboard settings…"), 1, Role::Settings});
    const UINT id = Choose(owner, anchor, entries);
    if (!IsWindow(owner)) return;
    if(id==2||id==3) {
        if(input_profiles::SetChineseMode(target,id==2)!=input_profiles::RequestResult::Requested)
            MessageBeep(MB_ICONWARNING);
        return;
    }
    if (id == 1) Settings(owner, L"ms-settings:typing");
    if (id >= 100 && id - 100 < profiles.size() && target.thread &&
        input_profiles::RequestActivation(profiles[id - 100], target) != input_profiles::RequestResult::Requested)
        Settings(owner, L"ms-settings:regionlanguage");
}

void StatusStrip::ClockMenu(HWND owner, RECT anchor) {
    const UINT id = Choose(owner, anchor, {
        {DateTime(true), 0, Role::Action, false, false}, {L"", 0, Role::Separator},
        {Text(L"日期和时间…", L"日期與時間…", L"Date and time…"), 1, Role::Settings},
        {Text(L"通知设置…", L"通知設定…", L"Notification settings…"), 2, Role::Settings}});
    if (id && IsWindow(owner)) Settings(owner, id == 1 ? L"ms-settings:dateandtime" : L"ms-settings:notifications");
}

struct StatusStrip::Strip : std::enable_shared_from_this<Strip> {
    struct Hit { Icon icon; int x, width; };
    HWND window = nullptr;
    RECT work{};
    Activate activate;
    std::vector<Hit> hits;
    WidgetCanvas canvas;
    LayeredSurface surface;
    std::wstring date, input;
    int hover = -1, pressed = -1, battery = -1;
    NetworkStatus networkStatus;
    NetworkLink network = NetworkLink::Offline;
    bool contrast = false;
    static std::vector<std::weak_ptr<Strip>>& Instances() {
        static thread_local std::vector<std::weak_ptr<Strip>> values;
        return values;
    }
    bool Suppressed() const {
        POINT anchor{work.right - 1, work.top};
        for (const auto& lease : topBarRegions)
            for (const auto& area : lease.second)
                if (PtInRect(&area, anchor)) return true;
        return false;
    }
    void ApplyVisibility() {
        if (!window) return;
        if (Suppressed()) {
            networkStatus.Reset();
            window_layer::WantHidden(window);
            ShowWindow(window, SW_HIDE);
        } else {
            Update(true);
            window_layer::WantVisible(window);
            desktop_level::Place(window, true);
        }
    }
    UINT dpi = 96;
    int Px(int value) const { return MulDiv(value, dpi, 96); }

    void Glyph(Icon icon, float x, std::uint32_t ink, std::uint32_t paper) {
        DrawStatusGlyph(canvas,icon,x,Height,ink,paper,battery,input,network);
    }

    bool Paint() {
        const int available = MulDiv(work.right-work.left,96,dpi);
        if (available < 32) return false;
        // Reserve a stable slot across minute and date changes. Measuring a
        // WidgetCanvas before Begin() would yield zero and clip the clock.
        const int clockWidth = dock_ui::English() ? 142 : 150;
        const int clock = available >= clockWidth+40 ? clockWidth : 0;
        const int slots = std::min(available/32, (available-clock-4)/32);
        std::vector<Icon> icons{Icon::Tray, Icon::Focus, Icon::Wifi, Icon::Bluetooth, Icon::Sound};
        if (battery >= 0) icons.push_back(Icon::Battery);
        icons.insert(icons.end(), {Icon::Input, Icon::Search, Icon::Center});
        // Leave the control center available even on a very narrow work area.
        if (static_cast<int>(icons.size()) > slots)
            icons.erase(icons.begin(), icons.end() - std::max(1,slots));
        const int width = std::min(available, static_cast<int>(icons.size())*32 + clock + 4);
        if (!canvas.Begin(static_cast<float>(width),Height,dpi)) return false;
        auto rgb = [](int index) {
            const auto c = GetSysColor(index);
            return static_cast<unsigned>(RGB(GetBValue(c),GetGValue(c),GetRValue(c)));
        };
        const auto ink = contrast ? rgb(COLOR_WINDOWTEXT) : 0x181d23u;
        const auto paper = contrast ? rgb(COLOR_WINDOW) : 0xeff6fcu;
        canvas.Rounded({0,0,static_cast<float>(width),Height},0,paper,contrast ? 1.f : .91f);
        hits.clear();
        int left = 2;
        auto row = [&](Icon icon, int size) {
            const int index = static_cast<int>(hits.size());
            hits.push_back({icon,left,size});
            const float x = static_cast<float>(left), w = static_cast<float>(size);
            if (index == pressed || index == hover)
                canvas.Rounded({x+1,1,w-2,Height-2},8,ink,index==pressed?.22f:.11f);
            if (icon==Icon::Clock)
                canvas.Text(date,{x,0,w,Height},13,ink,1,true,WidgetTextAlign::Center);
            else Glyph(icon,x+w/2,ink,paper);
            left += size;
        };
        for (const auto icon : icons) row(icon,32);
        if (clock) row(Icon::Clock,clock);
        if (!canvas.Finish(surface)) return false;
        POINT pos{work.right-static_cast<LONG>(surface.Width()),work.top};
        return surface.PresentFrame(window,&pos);
    }
    bool Update(bool force) {
        if (!window) return false;
        if (Suppressed()) { window_layer::WantHidden(window); ShowWindow(window, SW_HIDE); return true; }
        const auto target = GetForegroundWindow();
        const auto badge = input_profiles::Badge(target), now = DateTime();
        SYSTEM_POWER_STATUS state{};
        const int level = GetSystemPowerStatus(&state) && !(state.BatteryFlag & 128) &&
            state.BatteryLifePercent<=100 ? state.BatteryLifePercent : -1;
        const UINT scale = GetDpiForWindow(window);
        const auto nextNetwork = networkStatus.Read();
        if (!force && level==battery && scale==dpi && date==now && input==badge && network==nextNetwork) return true;
        HIGHCONTRASTW hc{sizeof(hc)};
        contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON);
        dpi = scale ? scale : 96;
        battery = level;
        network = nextNetwork;
        input = badge;
        date = now;
        return Paint();
    }
    int HitAt(LPARAM lp) const {
        const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
        if (y >= 0 && y < Px(Height))
            for (int i=0; i<static_cast<int>(hits.size()); ++i)
                if (x>=Px(hits[i].x) && x<Px(hits[i].x+hits[i].width)) return i;
        return -1;
    }
    static LRESULT CALLBACK Proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        if (msg==WM_NCCREATE) {
            auto* self = static_cast<Strip*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        auto* ptr = reinterpret_cast<Strip*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if (!ptr) return DefWindowProcW(hwnd,msg,wp,lp);
        auto self = ptr->shared_from_this();
        if (msg==desktop_level::Message() || msg==window_layer::RestackMessage()) {
            if (self->Suppressed()) { window_layer::WantHidden(hwnd); ShowWindow(hwnd, SW_HIDE); }
            else desktop_level::Place(hwnd,false);
            return 0;
        }
        if (msg==window_layer::ContentVisibilityMessage()) {
            if (window_layer::ContentVisible(hwnd)) self->Update(false);
            return 0;
        }
        switch(msg) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_PRINTCLIENT:
            if (wp && self->surface.Dc())
                BitBlt(reinterpret_cast<HDC>(wp),0,0,self->surface.Width(),self->surface.Height(),
                    self->surface.Dc(),0,0,SRCCOPY);
            return 0;
        case WM_DPICHANGED: case WM_SETTINGCHANGE: case WM_TIMECHANGE: case WM_POWERBROADCAST:
            PostMessageW(hwnd,RefreshMessage,0,0);
            return TRUE;
        case RefreshMessage: self->Update(true); return 0;
        case WM_MOUSEMOVE: {
            const int index=self->HitAt(lp);
            if (index!=self->hover) {
                TRACKMOUSEEVENT tm{sizeof(tm),TME_LEAVE,hwnd,0};
                TrackMouseEvent(&tm);
                self->hover=index;
                self->Paint();
            }
            return 0;
        }
        case WM_MOUSELEAVE: case WM_CANCELMODE: case WM_CAPTURECHANGED:
            if (self->hover!=-1 || self->pressed!=-1) {
                self->hover=self->pressed=-1;
                if (IsWindowVisible(hwnd)) self->Paint();
            }
            return 0;
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
            self->pressed=self->HitAt(lp);
            self->Paint();
            return 0;
        case WM_LBUTTONUP: case WM_RBUTTONUP: {
            const int index=self->HitAt(lp);
            const int down=std::exchange(self->pressed,-1);
            self->Paint();
            if (index<0 || index!=down || !self->activate) return 0;
            const auto hit=self->hits[index];
            RECT bounds{};
            if (!GetWindowRect(hwnd,&bounds)) return 0;
            bounds.left+=self->Px(hit.x);
            bounds.right=bounds.left+self->Px(hit.width);
            auto callback=self->activate;
            callback(hit.icon,bounds,msg==WM_RBUTTONUP);
            return 0;
        }
        case WM_CLOSE: return 0;
        case WM_NCDESTROY:
            desktop_level::Forget(hwnd);
            self->window=nullptr;
            SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
            break;
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
};

void StatusStrip::SetTopBarRegions(const void* owner, const std::vector<RECT>& regions) {
    if (!owner) return;
    auto lease = std::find_if(topBarRegions.begin(), topBarRegions.end(),
        [owner](const auto& item) { return item.first == owner; });
    if (regions.empty()) {
        if (lease != topBarRegions.end()) topBarRegions.erase(lease);
    } else if (lease == topBarRegions.end()) topBarRegions.emplace_back(owner, regions);
    else lease->second = regions;
    auto& instances = Strip::Instances();
    for (auto item = instances.begin(); item != instances.end();) {
        if (const auto strip = item->lock()) { strip->ApplyVisibility(); ++item; }
        else item = instances.erase(item);
    }
}
StatusStrip::StatusStrip() : strip_(std::make_shared<Strip>()) { Strip::Instances().push_back(strip_); }
StatusStrip::~StatusStrip() {
    if (strip_->window) DestroyWindow(strip_->window);
    auto& instances = Strip::Instances();
    instances.erase(std::remove_if(instances.begin(), instances.end(), [&](const auto& item) {
        const auto value = item.lock(); return !value || value == strip_;
    }), instances.end());
}
bool StatusStrip::Show(HINSTANCE instance, RECT work, Activate activate) {
    const auto self=strip_;
    const bool moved=!EqualRect(&work,&self->work);
    self->work=work;
    self->activate=std::move(activate);
    if (!self->window) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance=instance;
        wc.lpfnWndProc=Strip::Proc;
        wc.lpszClassName=ClassName;
        wc.hCursor=LoadCursorW(nullptr,IDC_HAND);
        if (!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        if (!CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED,ClassName,
            L"Lume",WS_POPUP,work.right-1,work.top,1,1,nullptr,nullptr,instance,self.get())) return false;
        if (!window_layer::Register(self->window,window_layer::Kind::Desktop)) {
            DestroyWindow(self->window);
            return false;
        }
    }
    if (moved) SetWindowPos(self->window,nullptr,work.right-1,work.top,1,1,SWP_NOZORDER|SWP_NOACTIVATE);
    if (!self->Update(true)) return false;
    self->ApplyVisibility();
    return true;
}
void StatusStrip::Refresh() {
    if (window_layer::ContentVisible(strip_->window)) strip_->Update(false);
}
}
