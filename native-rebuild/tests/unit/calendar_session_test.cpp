#include "apps/shell/calendar_session.h"
#include "platform/windows/local_settings_file_store.h"
#include <windows.h>
#include <filesystem>
#include <functional>
#include <iostream>

namespace {
using namespace lume;
using namespace lume::shell;
using P = ui::PageCommand;
bool passed = true;
void Check(bool ok, const char* message) { if (!ok) { passed=false; std::cerr<<"FAIL: "<<message<<'\n'; } }
struct IsolatedDataRoot {
    HKEY user=nullptr,isolated=nullptr;
    bool created=false,overridden=false,environmentChanged=false;
    std::wstring key,original;
    bool Initialize(const std::filesystem::path& local) {
        wchar_t prior[32768]{};const auto length=GetEnvironmentVariableW(L"LOCALAPPDATA",prior,32768);
        if(length>=32768)return false;
        if(length)original.assign(prior,length);
        key=L"Software\\LumeCalendarTest-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
        if(RegOpenCurrentUser(KEY_ALL_ACCESS,&user)!=ERROR_SUCCESS)return false;
        DWORD disposition=0;
        if(RegCreateKeyExW(user,key.c_str(),0,nullptr,REG_OPTION_VOLATILE,KEY_ALL_ACCESS,nullptr,&isolated,&disposition)!=ERROR_SUCCESS)return false;
        created=disposition==REG_CREATED_NEW_KEY;
        if(!created)return false;
        if(RegOverridePredefKey(HKEY_CURRENT_USER,isolated)!=ERROR_SUCCESS)return false;
        overridden=true;
        environmentChanged=SetEnvironmentVariableW(L"LOCALAPPDATA",local.c_str())!=FALSE;
        return environmentChanged;
    }
    ~IsolatedDataRoot(){
        if(environmentChanged)SetEnvironmentVariableW(L"LOCALAPPDATA",original.empty()?nullptr:original.c_str());
        if(overridden)RegOverridePredefKey(HKEY_CURRENT_USER,nullptr);
        if(isolated)RegCloseKey(isolated);
        if(created)RegDeleteTreeW(user,key.c_str());
        if(user)RegCloseKey(user);
    }
};
bool Has(const std::optional<std::wstring>& text, const wchar_t* part) { return text && text->find(part)!=std::wstring::npos; }
void Pump() { MSG m{}; while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) { if(m.message!=WM_QUIT){TranslateMessage(&m);DispatchMessageW(&m);} } }
HWND OwnPicker(HWND owner) {
    struct Search { HWND owner, found=nullptr; } search{owner};
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM data)->BOOL {
        auto& s=*reinterpret_cast<Search*>(data); wchar_t name[80]{}; GetClassNameW(hwnd,name,80);
        if(std::wstring(name)==L"LumeWidgetColorPickerWindow" && GetWindow(hwnd,GW_OWNER)==s.owner) { s.found=hwnd;return FALSE; }return TRUE;
    },reinterpret_cast<LPARAM>(&search)); return search.found;
}
std::function<void(HWND)> editorAction;
HWND editorOwner=nullptr;
ULONGLONG deadline=0;
void CALLBACK EditTimer(HWND,UINT,UINT_PTR id,DWORD) {
    try {
    const HWND picker=OwnPicker(editorOwner);
    if(!picker && GetTickCount64()<deadline) return;
    KillTimer(nullptr,id);
    Check(picker!=nullptr,"real native color picker appeared");
    if(picker) editorAction(picker); else PostQuitMessage(1);
    } catch(const std::exception& error) { Check(false,error.what());PostQuitMessage(1); }
}
std::optional<std::wstring> Edit(CalendarSession& session,HWND owner,P command,std::function<void(HWND)> action) {
    editorOwner=owner; editorAction=std::move(action);deadline=GetTickCount64()+5000;
    Check(SetTimer(nullptr,0,20,EditTimer)!=0,"start isolated modal driver");
    auto result=session.HandlePage(command,owner);editorAction={};return result;
}
void Accept(HWND picker) {
    SetWindowTextW(GetDlgItem(picker,5102),L"17");SetWindowTextW(GetDlgItem(picker,5103),L"34");
    SetWindowTextW(GetDlgItem(picker,5104),L"51");SetWindowTextW(GetDlgItem(picker,5105),L"68");
    SendMessageW(picker,WM_KEYDOWN,VK_RETURN,0);
}
HWND Owner() { return CreateWindowExW(0,L"STATIC",L"isolated calendar session owner",WS_OVERLAPPED,0,0,320,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr); }
}
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
    const auto root=std::filesystem::path(exe).parent_path()/L"calendar-session-artifacts"/std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(root);
    const auto local=root/L"local-app-data";std::filesystem::create_directories(local);
    IsolatedDataRoot isolated;
    if(!isolated.Initialize(local)){Check(false,"isolate user data and registry before any production path is cached");return 1;}
    const auto path=(root/L"calendar-preferences.json").u8string();
    platform::windows::LocalSettingsFileStore files;
    const auto instance=GetModuleHandleW(nullptr);
    int notifications=0,settingsOpened=0;
    {
        CalendarSession session(instance,path,[&](const std::wstring&,bool){++notifications;},[&]{++settingsOpened;});
        Check(session.Restore() && !session.Running(),"fresh disabled session restores");
        Check(!files.Exists(path) && session.LoadStatus()==calendar::LoadStatus::Fresh,"startup never saves defaults");
        Check(Has(session.HandlePage(P::Ready,nullptr),L"\"result\":\"snapshot\""),"ready snapshot");
        Check(!session.HandlePage(P::ClockEnable,nullptr),"clock command is outside calendar boundary");
        Check(Has(session.HandlePage(P::CalendarEnable,nullptr),L"\"saved\":true") && session.Running(),"enable actual native calendar and persist");Pump();
        {
            const auto material=session.Snapshot().MaterialChoice();
            unsigned requests=0;P selected=P::Invalid;HWND source=nullptr;
            session.SetMaterialSelectionHandler([&](P command,HWND owner){++requests;selected=command;source=owner;});
            session.HandleNative({calendar::ActionType::Material,static_cast<int>(calendar::Material::Solid)});
            Check(requests==1&&selected==P::CalendarSolid&&source==session.Handle(),"native material intent reaches the host with its source window");
            Check(session.Snapshot().MaterialChoice()==material,"native material intent does not apply before host consent coordination");
            Check(Has(session.HandlePage(selected,source),L"\"saved\":true")&&session.Snapshot().MaterialChoice()==calendar::Material::Solid&&requests==1,"host replay applies the material without requesting it recursively");
            session.SetMaterialSelectionHandler({});
            session.HandleNative({calendar::ActionType::Material,static_cast<int>(material)});
            Check(session.Snapshot().MaterialChoice()==material,"isolated sessions retain native material handling without a host port");
        }
        Check(session.LoadStatus()==calendar::LoadStatus::Loaded,"only explicit successful save clears load status");
        Check(Has(session.HandlePage(P::CalendarSplit,nullptr),L"\"theme\":\"split\""),"switch split");Pump();
        Check(Has(session.HandlePage(P::CalendarSpacious,nullptr),L"\"theme\":\"spacious\""),"switch spacious");Pump();
        const auto before=session.Snapshot(); std::string bytes;files.Read(path,bytes);
        const auto blocked=std::filesystem::u8path(path+".tmp");std::filesystem::create_directory(blocked);
        Check(Has(session.HandlePage(P::CalendarSplit,nullptr),L"\"error\":\"save\""),"real directory obstruction fails save");
        Check(session.Snapshot().theme==before.theme && session.Running(),"save failure rolls back actual runtime");
        std::string retained;files.Read(path,retained);Check(retained==bytes,"failed write retains main file bytes");
        std::filesystem::remove(blocked);
        HWND owner=Owner();
        const int notificationsBefore=notifications;
        auto cancelled=Edit(session,owner,P::CalendarTextColor,[&](HWND picker){
            Check(!session.HandlePage(P::CalendarHighlightColor,owner),"modal reentry has no response or second editor");
            session.HandleNative({calendar::ActionType::Bounds,5,6,600,400});
            Check(notifications==notificationsBefore,"modal bounds cannot acknowledge pending page command");
            SendMessageW(picker,WM_KEYDOWN,VK_ESCAPE,0);
        });
        Check(Has(cancelled,L"\"result\":\"cancelled\"") && Has(cancelled,L"\"error\":\"save\""),"cancel preserves previous error");
        files.Read(path,retained);Check(retained==bytes,"cancel and suppressed bounds perform no save");
        auto accepted=Edit(session,owner,P::CalendarTextColor,Accept);
        Check(Has(accepted,L"#11223344") && Has(accepted,L"\"saved\":true"),"native RGBA confirmation persists exact channels");
        Check(Has(session.HandlePage(P::CalendarFrostedGlass,owner),L"\"saved\":true"),"set glass before editing panel color");
        const auto panelBefore=session.Snapshot().PanelColor();
        auto panelCancelled=Edit(session,owner,P::CalendarPanelColor,[](HWND picker){SendMessageW(picker,WM_KEYDOWN,VK_ESCAPE,0);});
        Check(Has(panelCancelled,L"\"result\":\"cancelled\"")&&session.Snapshot().PanelColor().rgb==panelBefore.rgb&&
            session.Snapshot().MaterialChoice()==calendar::Material::FrostedGlass,"cancelled panel color keeps the material and color");
        auto panelAccepted=Edit(session,owner,P::CalendarPanelColor,Accept);
        Check(Has(panelAccepted,L"\"panelColor\":\"#11223344\"")&&Has(panelAccepted,L"\"saved\":true")&&
            session.Snapshot().MaterialChoice()==calendar::Material::Solid,"panel color editor applies RGBA and switches to solid material");
        std::filesystem::create_directory(blocked);
        auto failed=Edit(session,owner,P::CalendarHighlightColor,Accept);
        Check(Has(failed,L"\"error\":\"save\"") && session.Snapshot().HighlightColor().rgb==0x0a84ff,"native RGBA failed save rolls back");
        std::filesystem::remove(blocked);files.Read(path,bytes);
        auto destroyed=Edit(session,owner,P::CalendarHighlightColor,[&](HWND){DestroyWindow(owner);});
        Check(Has(destroyed,L"\"result\":\"cancelled\""),"owner destruction cancels native editor");
        files.Read(path,retained);Check(bytes==retained,"destroyed owner never saves");
        owner=Owner();
        auto closing=Edit(session,owner,P::CalendarHighlightColor,[&](HWND picker){session.Shutdown();Accept(picker);});
        Check(Has(closing,L"\"result\":\"cancelled\"") && !session.Running(),"shutdown epoch discards accepted modal result");
        files.Read(path,retained);Check(bytes==retained,"shutdown does not save accepted result");DestroyWindow(owner);Pump();
    }
    {
        CalendarSession reloaded(instance,path,{},{});Check(reloaded.Restore() && reloaded.Running(),"new session rebuilds persisted actual runtime");
        Check(reloaded.Snapshot().TextColor().rgb==0x112233 && reloaded.Snapshot().TextColor().alpha==68,"reopened RGBA");
        Check(reloaded.Snapshot().PanelColor().rgb==0x112233&&reloaded.Snapshot().PanelColor().alpha==68&&
            reloaded.Snapshot().MaterialChoice()==calendar::Material::Solid,"panel RGBA and solid material persist after reopening");
        reloaded.Shutdown();
    }
    files.Write(path,"bad-primary");
    {
        CalendarSession recovered(instance,path,{},{});recovered.Restore();
        Pump();
        Check(recovered.LoadStatus()==calendar::LoadStatus::RecoveredBackup && files.Exists(path+".corrupt") && !files.Exists(path),"backup startup isolates bad main without replacing it");
        HWND owner=Owner();auto cancelled=Edit(recovered,owner,P::CalendarTextColor,[](HWND picker){SendMessageW(picker,WM_CLOSE,0,0);});
        Check(Has(cancelled,L"\"loadStatus\":\"recovered-backup\""),"cancel retains recovered notice");
        recovered.HandleNative({calendar::ActionType::Bounds,41,42,620,420});
        Check(recovered.LoadStatus()==calendar::LoadStatus::Loaded && files.Exists(path),"user bounds saves recovery and clears notice");
        Check(Has(recovered.HandlePage(P::CalendarDisable,nullptr),L"\"loadStatus\":\"loaded\""),"explicit save remains loaded");DestroyWindow(owner);
    }
    files.Write(path,"bad-main-again");files.Write(path+".bak","bad-backup");
    {
        CalendarSession failed(instance,path,{},{});Check(failed.Restore(),"failed load can restore disabled safe runtime");
        Check(failed.LoadStatus()==calendar::LoadStatus::Failed && !files.Exists(path),"failed load never overwrites corrupt evidence");
        Check(failed.State().find(L"\"error\":\"load\"")!=std::wstring::npos,"load failure visible to page");
        Check(Has(failed.HandlePage(P::CalendarSplit,nullptr),L"\"loadStatus\":\"loaded\""),"explicit save repairs failed configuration");
    }
    // A loaded file lacking position still receives the runtime's posted initial
    // bounds, whereas backup recovery remains read-only until a user action.
    calendar::CalendarPreferencesStore seed(files);calendar::Preferences noPosition;noPosition.enabled=true;
    const auto automaticPath=(root/L"automatic-bounds.json").u8string();Check(seed.Save(automaticPath,noPosition),"seed loaded automatic position case");
    {
        CalendarSession session(instance,automaticPath,{},{});Check(session.Restore(),"restore loaded unpositioned native calendar");Pump();
        Check(session.Snapshot().Active()->hasPosition && seed.Load(automaticPath).value.Active()->hasPosition,"loaded startup automatic bounds persists position");
    }
    Check(seed.Save(automaticPath,noPosition),"seed recovery automatic position case");
    files.Write(automaticPath+".bak",[&]{std::string out;calendar::CalendarPreferencesCodec c;c.Encode(noPosition,out);return out;}());files.Write(automaticPath,"bad");
    {
        CalendarSession session(instance,automaticPath,{},{});Check(session.Restore(),"restore recovered unpositioned native calendar");Pump();
        Check(session.LoadStatus()==calendar::LoadStatus::RecoveredBackup&&!files.Exists(automaticPath),"recovered startup automatic bounds never recreates main file");
        session.HandleNative({calendar::ActionType::Bounds,30,40,600,400});
        Check(session.LoadStatus()==calendar::LoadStatus::Loaded&&files.Exists(automaticPath),"user bounds after ignored startup placement saves recovery");
    }
    {
        const auto islandPath=(root/L"island-weather.json").u8string();
        CalendarSession session(instance,islandPath,{},{});
        std::vector<bool> weatherRequests;
        session.SetWeatherConsumer([&](bool value){weatherRequests.push_back(value);});
        Check(session.Restore(),"fresh island fixture restores");
        session.HandlePage(P::CalendarIsland,nullptr);
        Check(weatherRequests.empty(),"disabled island does not request weather");
        Check(Has(session.HandlePage(P::CalendarEnable,nullptr),L"\"saved\":true"),"island enables");Pump();
        Check(weatherRequests==std::vector<bool>{true},"island acquires the shared weather consumer only once");
        Check(Has(session.HandlePage(P::CalendarLiquidGlass,nullptr),L"\"material\":\"liquid-glass\"") &&
            Has(session.HandlePage(P::CalendarFrostedGlass,nullptr),L"\"material\":\"frosted-glass\""),
            "style four accepts both real glass material commands");
        Check(Has(session.HandlePage(P::CalendarReset,nullptr),L"\"theme\":\"island\"") &&
            session.Snapshot().MaterialChoice()==calendar::Material::LiquidGlass && session.Snapshot().HighlightColor().rgb==0xff453a &&
            session.Snapshot().Active()->width==400 && session.Snapshot().Active()->height==190 && session.Running(),
            "style four reset preserves its own selection and restores its size, material, and palette");
        Check(weatherRequests==std::vector<bool>{true},"reset keeps the style four weather subscription");
        platform::windows::CalendarWeather reading;reading.available=true;reading.temperature=15;reading.condition=L"阴";
        session.SetWeather(reading);
        session.HandlePage(P::CalendarSplit,nullptr);
        Check(weatherRequests==std::vector<bool>({true,false}),"switching to another calendar releases its weather request");
        session.HandlePage(P::CalendarIsland,nullptr);session.HandlePage(P::CalendarDisable,nullptr);
        Check(weatherRequests==std::vector<bool>({true,false,true,false}),"disabling island releases weather without polling");
        session.HandlePage(P::CalendarEnable,nullptr);session.Shutdown();
        Check(weatherRequests==std::vector<bool>({true,false,true,false,true,false}),"shutdown releases island weather");
    }
    Check(platform::windows::GetCalendarPreferencesPath()==(local/L"Lume"/L"calendar-preferences.json").u8string(),"calendar path isolated from unchanged clock path");
    Check(platform::windows::GetUiPreferencesPath()==(local/L"Lume"/L"ui-preferences.json").u8string(),"clock filename unchanged");
    std::cout<<"calendar_session_test artifacts="<<root.u8string()<<" result="<<(passed?"passed":"failed")<<'\n';
    return passed?0:1;
}
