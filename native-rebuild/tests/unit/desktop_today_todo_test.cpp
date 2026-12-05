#include "apps/shell/desktop_application.h"
#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include <filesystem>
#include <iostream>

namespace {
using namespace lume;
bool passed=true;
void Check(bool ok,const char* reason){if(!ok){passed=false;std::cerr<<"FAIL: "<<reason<<'\n';}}
HWND TodayTodoWindow(){
    HWND result=nullptr;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM data)->BOOL{
        wchar_t title[80]{};GetWindowTextW(hwnd,title,80);
        if(std::wstring(title)==L"Lume 今日待办")*reinterpret_cast<HWND*>(data)=hwnd;
        return TRUE;
    },reinterpret_cast<LPARAM>(&result));
    return result;
}
HWND ThreadWindow(const wchar_t* className){
    struct Search { const wchar_t* name; HWND found=nullptr; } search{className};
    EnumThreadWindows(GetCurrentThreadId(),[](HWND hwnd,LPARAM data)->BOOL{
        auto& result=*reinterpret_cast<Search*>(data);
        wchar_t name[80]{};GetClassNameW(hwnd,name,80);
        if(std::wstring(name)!=result.name)return TRUE;
        result.found=hwnd;return FALSE;
    },reinterpret_cast<LPARAM>(&search));
    return search.found;
}
void CALLBACK ChooseNewTodo(HWND,UINT,UINT_PTR timer,DWORD){
    const auto menu=ThreadWindow(L"LumeWidgetMenuWindow");
    if(!menu)return;
    KillTimer(nullptr,timer);
    PostMessageW(menu,WM_KEYDOWN,VK_HOME,0);
    PostMessageW(menu,WM_KEYDOWN,VK_RETURN,0);
}
void CheckEditorOwner(shell::DesktopApplication& app,HWND widget){
    app.Dispatch(ui::PageCommand::IslandEnable);
    const auto island=ThreadWindow(L"LumeWindowsDynamicIsland");
    Check(island!=nullptr,"island is enabled alongside the checklist");
    const auto timer=SetTimer(nullptr,0,10,ChooseNewTodo);
    Check(timer!=0,"create checklist menu timer");
    if(timer){
        POINT point{120,24};ClientToScreen(widget,&point);
        SendMessageW(widget,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(widget),MAKELPARAM(point.x,point.y));
        KillTimer(nullptr,timer);
        const auto editor=ThreadWindow(L"LumeTodoSheetWindow");
        Check(editor&&GetWindow(editor,GW_OWNER)==widget,"checklist new task editor stays with its source when the island is open");
        if(editor)SendMessageW(editor,WM_CLOSE,0,0);
    }
    app.Dispatch(ui::PageCommand::IslandDisable);
}
struct Probe {
    shell::DesktopApplication* app=nullptr;
    int stage=0,ready=0;
    bool sawState=false,sawEnabled=false,sawMaterial=false;
    ULONGLONG deadline=0,closedAt=0;
    HWND widget=nullptr;
    void Message(const std::wstring& message){
        if(message.find(L"\"type\":\"todayTodo-state\"")==std::wstring::npos)return;
        sawState=true;
        sawEnabled=message.find(L"\"enabled\":true")!=std::wstring::npos;
        sawMaterial=message.find(L"\"material\":\"liquid-glass\"")!=std::wstring::npos;
    }
    void Tick(){
        if(GetTickCount64()>deadline){
            std::cerr<<"todayTodo timeout stage="<<stage<<" ready="<<ready<<" manager="<<app->ManagerHandle()
                <<" widget="<<TodayTodoWindow()<<" enabled="<<sawEnabled<<" material="<<sawMaterial<<'\n';
            Check(false,"todayTodo lifecycle deadline");app->Exit();return;
        }
        if(stage==0&&app->ManagerReady()){
            if(!sawEnabled||!sawMaterial)return;
            ++ready;Check(sawState,"ready publishes todayTodo state");
            if(ready==1){
                widget=TodayTodoWindow();
                Check(sawEnabled&&sawMaterial&&widget,"real page toggle and material controls configure native window");
                if(!widget){app->Exit();stage=3;return;}
                stage=3; // The popup menu pumps messages while open.
                CheckEditorOwner(*app,widget);
            }else Check(sawEnabled&&TodayTodoWindow()==widget,"reopened page restores native session state");
            Check(!app->ClockRunning()&&!app->CalendarRunning(),"todayTodo does not start other widgets");
            stage=1;app->CloseManager();closedAt=GetTickCount64();
        }else if(stage==1&&!app->ManagerHandle()&&GetTickCount64()-closedAt>1500){
            Check(IsWindow(widget),"todayTodo alone retains background message loop");
            if(ready==1){sawState=false;sawEnabled=false;sawMaterial=false;stage=0;app->Open(shell::ManagerPage::TodayTodo);}
            else {stage=2;SendMessageW(widget,WM_CLOSE,0,0);Check(!IsWindow(widget),"native close releases window");}
        }
    }
};
Probe* probe=nullptr;
void CALLBACK Tick(HWND,UINT,UINT_PTR,DWORD){if(probe)probe->Tick();}
}
int main(){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto root=std::filesystem::path(executable).parent_path()/L"desktop-todayTodo-artifacts"/std::to_wstring(GetCurrentProcessId());
    std::filesystem::create_directories(root);
    shell::DesktopApplicationOptions options;
    options.clockPreferencesPath=(root/L"clock.json").u8string();
    options.calendarPreferencesPath=(root/L"calendar.json").u8string();
    options.todayTodoPreferencesPath=(root/L"today-todo.json").u8string();
    options.dynamicIslandPreferencesPath=(root/L"island.json").u8string();
    const auto todayTodoPath=options.todayTodoPreferencesPath;
    Probe state;options.verification=true;options.onMessage=[&](const auto& message){state.Message(message);};
    options.readyScript=LR"JS((()=>{
      let enabling=false,material=false,opened=false;
      const act=()=>{
        if(!opened){
          const toggle=document.querySelector('.Card [data-action="todayTodo-toggle"]');
          if(!toggle){document.querySelector('[data-action="back"]')?.click();return;}
          if(toggle.disabled)return;
          if(toggle.getAttribute('aria-checked')!=='true'){
            if(!enabling){enabling=true;toggle.click();}return;
          }
          opened=true;document.querySelector('[data-open="todayTodo"]').click();return;
        }
        // The page opens on the shared to-do board; the material lives under Settings.
        const settingsTab=document.querySelector('[data-settings-scope="todayTodo"] [data-tab="settings"][aria-selected="false"]');
        if(settingsTab&&document.querySelector('[data-todo-board]')){settingsTab.click();return;}
        const select=document.querySelector('#todayTodo-material');
        if(!select||select.disabled||material||select.textContent.includes('液态玻璃'))return;
        material=true;select.click();
        document.querySelector('[data-select-owner="todayTodo-material"][data-select-value="liquid-glass"]').click();
      };
      const observer=new MutationObserver(act);
      observer.observe(document.querySelector('#content'),{subtree:true,childList:true,attributes:true});
      act();
      window.addEventListener('beforeunload',()=>observer.disconnect(),{once:true});
    })();)JS";
    shell::DesktopApplication app(GetModuleHandleW(nullptr),std::move(options));
    app.Open(shell::ManagerPage::TodayTodo);
    state.app=&app;state.deadline=GetTickCount64()+40000;probe=&state;
    const auto timer=SetTimer(nullptr,0,40,Tick);Check(timer!=0,"create lifecycle timer");
    const int result=app.Run();KillTimer(nullptr,timer);probe=nullptr;
    Check(result==0,"application clean exit");Check(state.ready==2&&state.stage==2,"complete two manager lifecycles");
    Check(!TodayTodoWindow()&&!app.ManagerHandle(),"all windows released");
    platform::windows::LocalSettingsFileStore files;
    widget::PreferencesStore store(files,{320,152,320,152,720,720});
    const auto saved=store.Load(todayTodoPath);
    Check(saved.state==widget::LoadState::Loaded&&!saved.value.enabled&&!saved.value.frosted,"native close persisted disabled and page selected material");
    return passed?0:1;
}
