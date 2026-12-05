#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "core/clock/clock_types.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <thread>

namespace
{
struct Probe
{
	std::atomic<bool> found = false;
	std::atomic<bool> valid = true;
};

BOOL CALLBACK FindMenu(HWND window, LPARAM data)
{
	auto* probe = reinterpret_cast<Probe*>(data);
	wchar_t className[64]{};
	GetClassNameW(window, className, _countof(className));
	if (std::wcscmp(className, L"LumeWidgetMenuWindow") != 0) return TRUE;

	RECT bounds{};
	if (!GetWindowRect(window, &bounds) ||
		bounds.right <= bounds.left || bounds.bottom <= bounds.top ||
		bounds.right - bounds.left < 170 || bounds.bottom - bounds.top < 40)
		probe->valid = false;
	else
		probe->found = true;

	PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 1);
	return FALSE;
}

void DriveEscape(Probe* probe)
{
	for (int attempt = 0; attempt < 5000 && !probe->found; ++attempt)
	{
		EnumWindows(FindMenu, reinterpret_cast<LPARAM>(probe));
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (!probe->found) probe->valid = false;
}

HWND Owner()
{
	return CreateWindowExW(
		WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
		L"STATIC",
		L"menu-test",
		WS_POPUP,
		0, 0, 1, 1,
		nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}
}

int main()
{
	const HWND owner = Owner();
	if (!owner)
	{
		std::cerr << "FAIL owner creation\n";
		return 1;
	}

	Probe probe;
	std::thread driver(DriveEscape, &probe);
	const UINT result = LumeWidgetMenu::ShowActions(
		owner, POINT{ 32000, 32000 }, true, true, false, false,
		false, true, false, true, false);
	driver.join();

	if (result != 0 || !probe.found || !probe.valid)
	{
		std::cerr << "FAIL custom popup menu smoke\n";
		return 1;
	}
    struct ChildProbe {HWND owner=nullptr,menu=nullptr;};
    const auto findOwned=[](HWND parent){
        ChildProbe menuProbe;menuProbe.owner=parent;
        EnumWindows([](HWND hwnd,LPARAM data)->BOOL{
            auto& current=*reinterpret_cast<ChildProbe*>(data);wchar_t name[64]{};GetClassNameW(hwnd,name,64);
            if(std::wcscmp(name,L"LumeWidgetMenuWindow")==0&&GetWindow(hwnd,GW_OWNER)==current.owner){current.menu=hwnd;return FALSE;}
            return TRUE;
        },reinterpret_cast<LPARAM>(&menuProbe));
        return menuProbe.menu;
    };
    const auto waitForMenu=[&](HWND parent){
        const auto deadline=GetTickCount64()+3000;
        while(GetTickCount64()<deadline){
            if(HWND window=findOwned(parent))return window;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return static_cast<HWND>(nullptr);
    };
    const auto focusRow=[](HWND window,int row){
        PostMessageW(window,WM_KEYDOWN,VK_HOME,1);
        for(int i=0;i<row;++i)PostMessageW(window,WM_KEYDOWN,VK_DOWN,1);
    };
    const auto selectOrganizer=[&](bool canDelete,bool canRemove,int rootRow,int childRow,UINT expected){
        bool openedChild=false;
        std::thread menuDriver([&]{
            HWND root=waitForMenu(owner);
            if(!root)return;
            focusRow(root,rootRow);
            HWND target=root;
            if(childRow>=0){
                PostMessageW(root,WM_KEYDOWN,VK_RIGHT,1);
                target=waitForMenu(root);
                if(!target){PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);return;}
                openedChild=true;
                focusRow(target,childRow);
            }
            PostMessageW(target,WM_KEYDOWN,VK_RETURN,1);
            if(childRow>=0&&expected==0){
                PostMessageW(target,WM_KEYDOWN,VK_ESCAPE,1);
                PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
                return;
            }
            // If a direct row unexpectedly opens a submenu, end the failed case.
            const auto deadline=GetTickCount64()+2000;
            while(IsWindow(root)&&GetTickCount64()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if(HWND child=findOwned(root))PostMessageW(child,WM_KEYDOWN,VK_ESCAPE,1);
            if(IsWindow(root))PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
        });
        const auto selected=LumeWidgetMenu::ShowOrganizer(owner,{200,200},childRow%2==0,childRow>=2,true,false,
            canDelete,canRemove);
        menuDriver.join();
        if(selected==expected&&(childRow<0||openedChild))return true;
        std::cerr<<"FAIL organizer menu row "<<rootRow<<", child "<<childRow<<", opened submenu "<<openedChild
            <<": expected "<<expected<<", got "<<selected<<'\n';
        return false;
    };
    bool organizerMenus=true;
    for(int option=0;option<4;++option)
        organizerMenus=selectOrganizer(false,false,0,option,static_cast<UINT>(4+option))&&organizerMenus;
    organizerMenus=selectOrganizer(false,false,2,0,8)&&organizerMenus;
    organizerMenus=selectOrganizer(false,false,2,2,LumeWidgetMenu::OrganizerMaterialNone)&&organizerMenus;
    organizerMenus=selectOrganizer(false,false,3,0,0)&&organizerMenus; // Both deletion choices are disabled on the background.
    organizerMenus=selectOrganizer(false,false,4,-1,11)&&organizerMenus;
    organizerMenus=selectOrganizer(false,false,5,-1,12)&&organizerMenus;
    organizerMenus=selectOrganizer(false,false,6,-1,1)&&organizerMenus;
    organizerMenus=selectOrganizer(true,true,3,0,LumeWidgetMenu::OrganizerRemoveIcon)&&organizerMenus;
    organizerMenus=selectOrganizer(true,true,3,1,LumeWidgetMenu::OrganizerDeleteIcon)&&organizerMenus;
    // For an icon from outside the desktop, Down skips the disabled recycling action.
    organizerMenus=selectOrganizer(false,true,3,1,LumeWidgetMenu::OrganizerRemoveIcon)&&organizerMenus;

    const auto selectBeforeClose=[&](const char* label,const std::function<UINT()>& show,UINT expected){
        std::atomic<UINT> selected{0};
        std::thread menuDriver([&]{
            HWND root=waitForMenu(owner);
            if(!root)return;
            PostMessageW(root,WM_KEYDOWN,VK_END,1);
            PostMessageW(root,WM_KEYDOWN,VK_UP,1);
            PostMessageW(root,WM_KEYDOWN,VK_RETURN,1);
            const auto deadline=GetTickCount64()+2000;
            while(IsWindow(root)&&GetTickCount64()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if(HWND child=findOwned(root))PostMessageW(child,WM_KEYDOWN,VK_ESCAPE,1);
            if(IsWindow(root))PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
        });
        selected=show();
        menuDriver.join();
        if(selected==expected)return true;
        std::cerr<<"FAIL "<<label<<" menu before-close row: expected "<<expected<<", got "<<selected<<'\n';
        return false;
    };
    bool compactMenus=true;
    // Sample the painted check column, so an unchecked "none" row with the
    // right command cannot pass. WM_PRINTCLIENT works even on a covered desktop.
    const auto checkedMask=[](HWND child,int rows){
        RECT r{};GetClientRect(child,&r);
        const auto scale=[&](int dip){return MulDiv(dip,r.bottom,16+32*rows);};
        HDC screen=GetDC(child),dc=CreateCompatibleDC(screen);
        HBITMAP image=CreateCompatibleBitmap(screen,r.right,r.bottom);
        auto old=SelectObject(dc,image);
        SendMessageW(child,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
        unsigned mask=0;
        for(int i=0;i<rows;++i){
            const int y=scale(24+32*i);
            const auto background=GetPixel(dc,r.right-scale(40),y);
            for(int dy=-scale(7);dy<=scale(7);++dy)for(int dx=scale(18);dx<=scale(34);++dx){
                const auto pixel=GetPixel(dc,r.right-dx,y+dy);
                if(abs(int(GetRValue(pixel))-int(GetRValue(background)))>32)mask|=1u<<i;
            }
        }
        SelectObject(dc,old);DeleteObject(image);DeleteDC(dc);ReleaseDC(child,screen);
        return mask;
    };
    const auto checkMaterialMenu=[&](const char* label,const std::function<UINT()>& show,int rootRow,int rows,int expectedRow,UINT expectedLast){
        unsigned mask=0;
        std::thread driver([&]{
            if(HWND root=waitForMenu(owner)){
                focusRow(root,rootRow);PostMessageW(root,WM_KEYDOWN,VK_RIGHT,1);
                if(HWND child=waitForMenu(root)){
                    mask=checkedMask(child,rows);
                    PostMessageW(child,WM_KEYDOWN,VK_END,1);PostMessageW(child,WM_KEYDOWN,VK_RETURN,1);
                }else PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
            }
        });
        const auto selected=show();driver.join();
        if(selected==expectedLast&&mask==(1u<<expectedRow))return true;
        std::cerr<<"FAIL "<<label<<" material check mask "<<mask<<", last command "<<selected<<'\n';return false;
    };
    compactMenus=checkMaterialMenu("almanac",[&]{return LumeWidgetMenu::ShowActions(owner,{200,200},false,false,false,false,false,true,false,false,0,false,L"新建黄历",true);},1,3,2,7)&&compactMenus;
    compactMenus=checkMaterialMenu("today todo",[&]{return LumeWidgetMenu::ShowTodayTodo(owner,{200,200},false,true,false,true,false,false,true);},1,4,3,7)&&compactMenus;
    compactMenus=checkMaterialMenu("notes",[&]{return LumeWidgetMenu::ShowNotes(owner,{200,200},false,false);},1,2,0,9)&&compactMenus;
    {
        std::thread menuDriver([&]{
            if(HWND root=waitForMenu(owner)){
                focusRow(root,2);PostMessageW(root,WM_KEYDOWN,VK_RIGHT,1);
                if(HWND child=waitForMenu(root)){
                    focusRow(child,0);PostMessageW(child,WM_KEYDOWN,VK_RETURN,1);
                }else PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
            }
        });
        const auto selected=LumeWidgetMenu::Show(owner,{200,200},0,0,100,false,
            static_cast<int>(lume::clock::Style::AnalogSquare),lume::clock::kMaterialFrosted);
        menuDriver.join();
        if(selected!=7){std::cerr<<"FAIL frosted square clock must offer no material\n";compactMenus=false;}
    }
    for(int theme=0;theme<4;++theme){
        std::thread menuDriver([&]{
            if(HWND root=waitForMenu(owner)){
                focusRow(root,2);
                PostMessageW(root,WM_KEYDOWN,VK_RETURN,1);
            }
        });
        const auto selected=LumeWidgetMenu::ShowActions(owner,{200,200},false,false,false,false,false,true,false,true,theme,true);
        menuDriver.join();
        if(selected!=11){std::cerr<<"FAIL calendar settings must follow theme and material without color rows\n";compactMenus=false;}
    }
    {
        std::thread menuDriver([&]{
            if(HWND root=waitForMenu(owner)){
                focusRow(root,0);PostMessageW(root,WM_KEYDOWN,VK_RIGHT,1);
                if(HWND child=waitForMenu(root)){
                    focusRow(child,3);PostMessageW(child,WM_KEYDOWN,VK_RETURN,1);
                }else PostMessageW(root,WM_KEYDOWN,VK_ESCAPE,1);
            }
        });
        const auto selected=LumeWidgetMenu::ShowActions(owner,{200,200},false,false,false,false,false,true,false,true,0,true);
        menuDriver.join();
        if(selected!=16){std::cerr<<"FAIL island calendar theme command\n";compactMenus=false;}
    }
    compactMenus=selectBeforeClose("widget actions",[&]{return LumeWidgetMenu::ShowActions(owner,{200,200},false,false,false,false,false,false,false,false,0,false);},12)&&compactMenus;
    compactMenus=selectBeforeClose("spectrum",[&]{return LumeWidgetMenu::ShowSpectrum(owner,{200,200},0,100,false,0,0);},12)&&compactMenus;
    compactMenus=selectBeforeClose("radial",[&]{return LumeWidgetMenu::ShowRadial(owner,{200,200},false);},11)&&compactMenus;
    compactMenus=selectBeforeClose("notes",[&]{return LumeWidgetMenu::ShowNotes(owner,{200,200},false,false);},12)&&compactMenus;
    compactMenus=selectBeforeClose("today todo",[&]{return LumeWidgetMenu::ShowTodayTodo(owner,{200,200},false,true,true,false,false,false);},12)&&compactMenus;
    DestroyWindow(owner);
    if(!organizerMenus||!compactMenus)return 1;
	std::cout << "PASS organizer display choices, background and icon menus, and desktop-only recycling\n";
	std::cout << "PASS component context menus omit reset and retain their compact trailing actions\n";
	return 0;
}
