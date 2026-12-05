#include "platform/windows/dynamic_island/island_window.h"
#include "platform/windows/dynamic_island/island_tools_data.h"
#include "platform/windows/organizer/organizer_icons.h"
#include "vendor/nlohmann/json.hpp"
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <ole2.h>
#include <gdiplus.h>
#include <wincrypt.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>

using namespace lume;
using namespace lume::platform::windows;
namespace {
std::map<HWND,IDropTarget*> dropTargets;
unsigned dragCalls=0;
std::vector<std::wstring> draggedFiles;
DWORD dragEffects=0;
DWORD dragResult=DROPEFFECT_COPY;
HRESULT WINAPI TraceRegisterDragDrop(HWND window,IDropTarget* target){
    const auto result=::RegisterDragDrop(window,target);
    if(SUCCEEDED(result))dropTargets[window]=target;
    return result;
}
HRESULT WINAPI TraceRevokeDragDrop(HWND window){
    dropTargets.erase(window);return ::RevokeDragDrop(window);
}
HRESULT WINAPI TraceShellDrag(HWND,IDataObject* data,IDropSource*,DWORD allowed,DWORD* effect){
    ++dragCalls;draggedFiles.clear();dragEffects=allowed;
    FORMATETC format{CF_HDROP,nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};STGMEDIUM medium{};
    if(SUCCEEDED(data->GetData(&format,&medium))){
        const auto drop=static_cast<HDROP>(medium.hGlobal);
        const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
        for(UINT i=0;i<count;++i){
            const auto length=DragQueryFileW(drop,i,nullptr,0);
            std::wstring path(length+1,L'\0');DragQueryFileW(drop,i,path.data(),length+1);
            path.resize(length);draggedFiles.push_back(std::move(path));
        }
        ReleaseStgMedium(&medium);
    }
    *effect=dragResult;return dragResult?DRAGDROP_S_DROP:DRAGDROP_S_CANCEL;
}
}
// Exercise the production adapters and real OLE registration in the isolated
// station; replace only the interactive Shell drag loop with a data inspection.
#define RegisterDragDrop TraceRegisterDragDrop
#define RevokeDragDrop TraceRevokeDragDrop
#include "platform/windows/organizer/organizer_drop_target.cpp"
#undef RegisterDragDrop
#undef RevokeDragDrop
#define SHDoDragDrop TraceShellDrag
#include "platform/windows/organizer/shell_drag.cpp"
#undef SHDoDragDrop
namespace {
void Check(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
void Pump(unsigned ms){
    const auto end=GetTickCount64()+ms;
    do{
        MSG message{};
        while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
            if(message.message==WM_MOUSEMOVE||message.message==WM_MOUSELEAVE)continue;
            TranslateMessage(&message);DispatchMessageW(&message);
        }
        MsgWaitForMultipleObjects(0,nullptr,FALSE,1,QS_ALLINPUT);
    }while(GetTickCount64()<end);
}
int Px(HWND hwnd,float value){return static_cast<int>(std::lround(value*std::lround(GetDpiForWindow(hwnd)*1.2f)/96.f));}
void Click(HWND hwnd,float x,float y){
    const auto at=MAKELPARAM(Px(hwnd,x),Px(hwnd,y));
    SendMessageW(hwnd,WM_LBUTTONDOWN,0,at);SendMessageW(hwnd,WM_LBUTTONUP,0,at);
}
void DragTo(HWND hwnd,float fromX,float fromY,float toX,float toY){
    SendMessageW(hwnd,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(Px(hwnd,fromX),Px(hwnd,fromY)));
    SendMessageW(hwnd,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(Px(hwnd,toX),Px(hwnd,toY)));
}
void ReleaseAt(HWND hwnd,float x,float y){SendMessageW(hwnd,WM_LBUTTONUP,0,MAKELPARAM(Px(hwnd,x),Px(hwnd,y)));}
void WheelAt(HWND hwnd,int delta,float x,float y,bool horizontal=false){
    POINT point{Px(hwnd,x),Px(hwnd,y)};ClientToScreen(hwnd,&point);
    SendMessageW(hwnd,horizontal?WM_MOUSEHWHEEL:WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<WORD>(delta)),MAKELPARAM(point.x,point.y));
}
void Scroll(HWND hwnd,int steps){
    for(int i=0;i<std::abs(steps);++i)WheelAt(hwnd,steps>0?-WHEEL_DELTA:WHEEL_DELTA,70,80);
}
void WriteText(HWND owner,const std::wstring& value,bool pump=true){
    const auto memory=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,(value.size()+1)*sizeof(wchar_t));
    auto* data=static_cast<wchar_t*>(GlobalLock(memory));Check(data!=nullptr,"clipboard fixture allocates");
    std::copy(value.begin(),value.end(),data);GlobalUnlock(memory);
    Check(OpenClipboard(owner)!=FALSE,"isolated clipboard opens");
    Check(EmptyClipboard()!=FALSE&&SetClipboardData(CF_UNICODETEXT,memory)!=nullptr,"isolated text is copied");
    CloseClipboard();if(pump)Pump(20);
}
std::wstring ReadText(HWND owner){
    Check(OpenClipboard(owner)!=FALSE,"clipboard read opens");
    const auto memory=GetClipboardData(CF_UNICODETEXT);
    const auto* data=memory?static_cast<const wchar_t*>(GlobalLock(memory)):nullptr;
    const std::wstring value=data?data:L"";
    if(data)GlobalUnlock(memory);CloseClipboard();return value;
}
void Drop(HWND target,const std::vector<std::wstring>& files){
    std::size_t count=1;for(const auto& file:files)count+=file.size()+1;
    const auto memory=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(DROPFILES)+count*sizeof(wchar_t));
    auto* drop=static_cast<DROPFILES*>(GlobalLock(memory));Check(drop!=nullptr,"drop fixture allocates");
    drop->pFiles=sizeof(DROPFILES);drop->fWide=TRUE;
    auto* dest=reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop)+sizeof(DROPFILES));
    for(const auto& file:files){std::copy(file.begin(),file.end(),dest);dest+=file.size()+1;}
    GlobalUnlock(memory);SendMessageW(target,WM_DROPFILES,reinterpret_cast<WPARAM>(memory),0);
}
void Save(const IslandWindow&,const wchar_t*);
void OleDrop(HWND window,const std::wstring& path,IslandWindow& island){
    const auto found=dropTargets.find(window);Check(found!=dropTargets.end(),"island registers a real OLE file drop target");
    PIDLIST_ABSOLUTE item=nullptr;IDataObject* data=nullptr;IShellItemArray* array=nullptr;
    Check(SUCCEEDED(SHParseDisplayName(path.c_str(),nullptr,&item,0,nullptr))&&item,"Shell resolves the staged file");
    PCIDLIST_ABSOLUTE items[]{item};
    Check(SUCCEEDED(SHCreateShellItemArrayFromIDLists(1,items,&array))&&
          SUCCEEDED(array->BindToHandler(nullptr,BHID_DataObject,IID_PPV_ARGS(&data))),"Shell provides its native drag data");
    POINT point{10,10};ClientToScreen(window,&point);DWORD effect=DROPEFFECT_COPY;
    Check(SUCCEEDED(found->second->DragEnter(data,MK_LBUTTON,{point.x,point.y},&effect))&&effect==DROPEFFECT_COPY,
          "real Shell drag data is accepted");
    Check(island.Expanded()&&island.Page()==IslandPage::Files,"drag hover opens the file page before release");
    island.Settle();Save(island,L"files-drag-over.png");
    effect=DROPEFFECT_COPY;
    Check(SUCCEEDED(found->second->Drop(data,0,{point.x,point.y},&effect))&&effect==DROPEFFECT_COPY,"OLE drop stages the file reference");
    data->Release();array->Release();CoTaskMemFree(item);island.Settle();
}
std::vector<std::wstring> ReadFiles(HWND owner){
    Check(OpenClipboard(owner)!=FALSE,"file clipboard opens");
    const auto drop=static_cast<HDROP>(GetClipboardData(CF_HDROP));
    std::vector<std::wstring> files;
    if(drop){
        const auto count=DragQueryFileW(drop,0xffffffff,nullptr,0);
        for(UINT i=0;i<count;++i){
            const auto length=DragQueryFileW(drop,i,nullptr,0);
            std::wstring value(length+1,L'\0');DragQueryFileW(drop,i,value.data(),length+1);value.resize(length);files.push_back(value);
        }
    }
    CloseClipboard();return files;
}
void Save(const IslandWindow& window,const wchar_t* name){
    wchar_t executable[32768]{};GetModuleFileNameW(nullptr,executable,32768);
    const auto folder=std::filesystem::path(executable).parent_path()/L"verification/island-tools";
    std::filesystem::create_directories(folder);
    RECT rect{};GetClientRect(window.Handle(),&rect);const auto frame=window.Frame();
    Gdiplus::Bitmap image(rect.right,rect.bottom,static_cast<INT>(frame.width*4),PixelFormat32bppPARGB,
        reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(frame.pixels.data())));
    const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0x00,0x00,0xf8,0x1e,0xf3,0x2e}};
    Check(image.Save((folder/name).c_str(),&png)==Gdiplus::Ok,"native screenshot saves");
}
void ToolsPreferencesScenario(){
    IslandToolsData tools;
    Check(tools.clipboardEnabled&&tools.stashEnabled&&tools.clipboardLimit==20,"tools keep the existing enabled and capacity defaults");
    unsigned changes=0;const auto owner=GetCurrentThreadId();
    tools.onChanged=[&]{Check(GetCurrentThreadId()==owner,"tools observers stay on the UI thread");++changes;};
    tools.ApplyPreferences(true,true,1001);
    Check(tools.clipboardLimit==1000,"clipboard capacity clamps to its supported maximum");
    for(int i=0;i<1005;++i){IslandClip clip;clip.text=L"Capacity item "+std::to_wstring(i);Check(tools.Remember(std::move(clip)),"capacity fixture records");}
    Check(tools.history.size()==1000&&tools.history.back()->text==L"Capacity item 5","dynamic clipboard capacity retains the newest thousand records");
    const auto chosen=tools.history[500];const auto chosenId=chosen->id;
    Check(chosenId&&tools.FindClip(chosenId)==chosen,"management lookup resolves stable IDs");
    Check(tools.Remember(*chosen)&&tools.history.front()->id==chosenId,"recopying a previous entry retains its stable ID");
    const auto before=tools.history;const auto count=changes;
    tools.ApplyPreferences(false,false,1000);
    IslandClip disabled;disabled.text=L"disabled copy";
    Check(!tools.Remember(disabled)&&tools.history==before&&changes==count,"disabled clipboard preserves history and emits no new record");
    tools.ApplyPreferences(true,true,1000);
    IslandClip concurrent;concurrent.text=L"new concurrent copy";tools.Remember(concurrent);
    Check(tools.RemoveClip(chosenId)&&!tools.FindClip(chosenId)&&tools.history.front()->text==concurrent.text,"ID removal survives concurrent insertion without removing the new first row");
    Check(!tools.RemoveClip(chosenId),"repeating an expired ID cannot remove a different record");
    tools.ApplyPreferences(true,true,0);
    Check(tools.clipboardLimit==1&&tools.history.size()==1,"reducing capacity trims immediately and clamps to one");

    // A schema-1 fixture deliberately omits IDs and repeats an assigned ID.
    // It also exceeds the old limit of 20 before preferences are loaded.
    const auto folder=std::filesystem::temp_directory_path()/(L"LumeToolsMigration-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);const auto file=folder/L"legacy.dat";
    using json=nlohmann::json;json value={{"schema",1},{"history",json::array()},{"files",json::array()}};
    for(unsigned i=0;i<50;++i){
        json row={{"kind",0},{"text","legacy "+std::to_string(i)},{"effect",DROPEFFECT_COPY},{"imageType",0},{"files",json::array()},{"image",json::binary({})}};
        if(i<2)row["id"]=std::uint64_t(7);value["history"].push_back(std::move(row));
    }
    auto bytes=json::to_cbor(value);DATA_BLOB source{static_cast<DWORD>(bytes.size()),bytes.data()},encrypted{};
    Check(CryptProtectData(&source,L"Lume island tools",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&encrypted)!=FALSE,"legacy fixture encrypts");
    {std::ofstream output(file,std::ios::binary);output.write(reinterpret_cast<const char*>(encrypted.pbData),encrypted.cbData);}LocalFree(encrypted.pbData);
    std::vector<std::uint64_t> ids;
    {IslandToolsData migrated(file);
     Check(migrated.history.size()==50,"loading before preferences never truncates a higher-capacity history to twenty");
     migrated.ApplyPreferences(true,true,64);std::unordered_set<std::uint64_t> unique;
     for(const auto& clip:migrated.history){Check(clip->id&&unique.insert(clip->id).second,"legacy and duplicate IDs migrate to unique stable IDs");ids.push_back(clip->id);}migrated.Flush();}
    {IslandToolsData restored(file);Check(restored.history.size()==ids.size(),"migrated higher-capacity history survives restart");
     for(std::size_t i=0;i<ids.size();++i)Check(restored.history[i]->id==ids[i],"assigned IDs persist across restart");}
    // An older file embeds whole images. Loading moves them into their own
    // encrypted files, and later starts keep only the thumbnail in memory.
    {const bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED));
     BITMAPINFOHEADER header{};header.biSize=sizeof(header);header.biWidth=8;header.biHeight=-6;header.biPlanes=1;header.biBitCount=32;header.biSizeImage=8*6*4;
     std::vector<std::uint8_t> image(sizeof(header)+header.biSizeImage,0x7f);std::memcpy(image.data(),&header,sizeof(header));
     const auto embedded=folder/L"embedded.dat";const auto images=folder/L"embedded.dat.images";
     json old={{"schema",1},{"history",json::array()},{"files",json::array()}};
     old["history"].push_back({{"kind",2},{"text",""},{"effect",DROPEFFECT_COPY},{"imageType",0},{"files",json::array()},{"image",json::binary(image)}});
     old["history"].push_back({{"kind",0},{"text","beside the image"},{"effect",DROPEFFECT_COPY},{"imageType",0},{"files",json::array()},{"image",json::binary({})}});
     auto plain=json::to_cbor(old);DATA_BLOB in{static_cast<DWORD>(plain.size()),plain.data()},out{};
     Check(CryptProtectData(&in,L"Lume island tools",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out)!=FALSE,"embedded fixture encrypts");
     {std::ofstream output(embedded,std::ios::binary);output.write(reinterpret_cast<const char*>(out.pbData),out.cbData);}LocalFree(out.pbData);
     std::uint64_t imageId=0;
     {IslandToolsData moved(embedded);
      Check(moved.history.size()==2&&moved.history.front()->kind==IslandClip::Kind::Image&&moved.history.front()->image.empty()&&moved.history.front()->thumbnail&&
            moved.history.front()->ImageData()==image,"an embedded legacy image leaves memory and stays readable");
      imageId=moved.history.front()->id;moved.Flush();}
     const auto stored=images/(std::to_wstring(imageId)+L".bin");
     {std::ifstream input(stored,std::ios::binary);const std::string sealed((std::istreambuf_iterator<char>(input)),{});
      Check(!sealed.empty()&&sealed.find(std::string(32,''))==std::string::npos,"the moved image is written to its own encrypted file");}
     {IslandToolsData again(embedded);
      Check(again.history.size()==2&&again.history.front()->id==imageId&&again.history.front()->image.empty()&&again.history.front()->thumbnail&&
            again.history.front()->imageWidth==8&&again.history.front()->ImageData()==image,"a restart lists the stored image from its thumbnail and reads the file on demand");
      IslandClip same;same.kind=IslandClip::Kind::Image;same.image=image;
      Check(again.history.front()->Same(same)&&!again.Remember(same),"an identical new copy is recognised without the stored bytes");
      Check(again.RemoveClip(imageId),"a stored image can be removed");again.Flush();}
     Check(!std::filesystem::exists(stored),"removing an image clip deletes its file");
     std::filesystem::remove(embedded);std::filesystem::remove_all(images);if(com)CoUninitialize();}
    std::filesystem::remove(file);std::filesystem::remove(folder);
}
void PendingImagesScenario(){
    const auto folder=std::filesystem::temp_directory_path()/(L"LumeToolsPending-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directory(folder);
    const auto file=folder/L"history.dat";
    const auto images=folder/L"history.dat.images";
    const auto addImage=[](IslandToolsData& tools,unsigned char shade){
        BITMAPINFOHEADER header{};
        header.biSize=sizeof(header);header.biWidth=1;header.biHeight=-1;header.biPlanes=1;header.biBitCount=32;header.biSizeImage=4;
        IslandClip clip;clip.kind=IslandClip::Kind::Image;clip.imageWidth=clip.imageHeight=1;
        clip.image.resize(sizeof(header)+header.biSizeImage,shade);
        std::memcpy(clip.image.data(),&header,sizeof(header));
        auto thumbnail=std::make_shared<WidgetBitmap>();
        thumbnail->width=thumbnail->height=1;
        thumbnail->pixels.push_back(0xff000000u|static_cast<std::uint32_t>(shade)*0x010101u);
        clip.thumbnail=std::move(thumbnail);
        Check(tools.Remember(std::move(clip)),"pending image fixture records");
        return tools.history.front();
    };
    const auto blockImages=[&]{
        std::ofstream blocker(images,std::ios::binary);
        Check(static_cast<bool>(blocker),"fixture blocks creation of the image directory");
    };
    blockImages();
    std::uint64_t survivingId=0;
    std::vector<unsigned char> expected;
    {
        IslandToolsData tools(file);
        tools.ApplyPreferences(true,true,1);
        const auto evicted=addImage(tools,0x11);
        tools.Flush();
        Check(!evicted->ImageData().empty(),"a retained image is readable after a failed write");
        const auto removed=addImage(tools,0x22);
        Check(!tools.FindClip(evicted->id)&&evicted->ImageData().empty(),"eviction releases a failed pending image");
        Check(tools.RemoveClip(removed->id)&&removed->ImageData().empty(),"deleting an image releases its pending bytes");
        const auto cleared=addImage(tools,0x33);
        tools.history.clear();
        tools.Changed();
        Check(cleared->ImageData().empty(),"clearing history releases pending images");
        const auto survivor=addImage(tools,0x44);
        tools.Flush();
        survivingId=survivor->id;
        expected=survivor->ImageData();
        Check(!expected.empty(),"the latest failed write retains its image for retry");
        Check(std::filesystem::remove(images),"fixture unblocks the image directory");
        tools.Changed();
        tools.Flush();
        Check(std::filesystem::is_regular_file(images/(std::to_wstring(survivingId)+L".bin"))&&
              survivor->ImageData()==expected,"the worker retries and preserves the surviving image bytes");
        Check(std::distance(std::filesystem::directory_iterator(images),std::filesystem::directory_iterator{})==1,
              "recovery does not write evicted or deleted images");
    }
    {
        IslandToolsData restored(file);
        const auto image=restored.FindClip(survivingId);
        Check(restored.history.size()==1&&image&&image->ImageData()==expected,"the retried image survives restart");
    }
    std::filesystem::remove(images/(std::to_wstring(survivingId)+L".bin"));
    std::filesystem::remove(images);
    std::filesystem::remove(file);
    std::filesystem::remove(folder);
}
void Scenario(){
    Check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM initializes");
    Gdiplus::GdiplusStartupInput graphics;ULONG_PTR token=0;
    Check(Gdiplus::GdiplusStartup(&token,&graphics,nullptr)==Gdiplus::Ok,"PNG encoder starts");
    ToolsPreferencesScenario();
    PendingImagesScenario();
    {
        WidgetCanvas canvas;WidgetBitmap mark;
        Check(canvas.Begin(32,32,192)&&canvas.ImageResource(6209,{0,0,32,32})&&canvas.Finish(mark),"extracted Lume mark decodes from the product resource");
        unsigned opaque=0,transparent=0;
        for(const auto pixel:mark.pixels){
            const auto alpha=pixel>>24;
            if(alpha==0){++transparent;continue;}
            Check(std::abs(static_cast<int>((pixel>>16)&255)-static_cast<int>(alpha))<=1&&
                  std::abs(static_cast<int>((pixel>>8)&255)-static_cast<int>(alpha))<=1&&
                  std::abs(static_cast<int>(pixel&255)-static_cast<int>(alpha))<=1,"mark contains only white ink with alpha, without a dark tile");
            ++opaque;
        }
        Check(transparent>opaque&&opaque>100,"white mark retains transparent negative space");
    }
    {
        const auto folder=std::filesystem::temp_directory_path()/(L"LumeTools-"+std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(folder);
        auto tools=std::make_shared<IslandToolsData>(folder/L"history.dat");
        std::wstring openedPath;
        tools->openFile=[&](const auto& path){openedPath=path;};
        IslandWindow island(GetModuleHandleW(nullptr),{},[]{return true;});
        island.SetToolsData(tools);
        IslandDisplay display;display.autoHide=false;display.hideFullscreen=false;display.topmost=true;
        display.expandedWidgets={dynamic_island::ExpandedWidget::Music,dynamic_island::ExpandedWidget::CalendarWeather,
            dynamic_island::ExpandedWidget::Clock,dynamic_island::ExpandedWidget::System};
        display.calendarStyle=IslandCalendarStyle::ChineseAlmanac;
        island.SetMonitor({L"tools-fixture",{0,0,2560,1440},{0,0,2560,1400},true});
        widget::Preferences prefs;prefs.enabled=true;
        Check(island.Start(prefs,display),"island starts in the isolated window station");
        island.Expand(true);island.Settle();
        Save(island,L"components.png");
        const auto owner=island.Handle();
        tools->ApplyPreferences(false,true,20);island.RefreshTools();island.Settle();
        Click(owner,54,14);island.Settle();
        Check(island.Page()==IslandPage::Files,"remaining file navigation moves into the hidden clipboard slot");
        WheelAt(owner,-WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Music,"wheel navigation skips disabled clipboard");
        tools->ApplyPreferences(false,false,20);island.RefreshTools();island.Settle();
        Check(dropTargets.find(owner)==dropTargets.end(),"disabled stash revokes OLE drop registration");
        Click(owner,54,14);WheelAt(owner,-WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Music,"disabled tool icons have no navigation hits");
        WriteText(owner,L"Not recorded while disabled");island.Settle();
        Check(tools->history.empty(),"disabled native clipboard listener ignores new copies");
        Click(owner,120,16);island.Settle();
        Check(island.Page()==IslandPage::Music,"disabled clipboard cannot be opened by copy feedback");
        tools->ApplyPreferences(true,true,20);island.RefreshTools();island.Settle();
        Check(dropTargets.find(owner)!=dropTargets.end()&&tools->history.empty(),"reenabling tools restores drop registration without capturing the disabled interval");
        island.Expand(true);island.Settle();
        Click(owner,54,14);island.Settle();
        Check(island.Page()==IslandPage::Clipboard&&island.Expanded(),"top navigation opens the clipboard page");
        Save(island,L"clipboard-empty.png");
        for(int cycle=0;cycle<2;++cycle){
            for(const auto expected:{IslandPage::Files,IslandPage::Music,IslandPage::Clipboard}){
                WheelAt(owner,-WHEEL_DELTA,180,14);island.Settle();
                Check(island.Page()==expected,"top-bar wheel cycles through every panel without stopping at clipboard");
            }
        }
        WheelAt(owner,-WHEEL_DELTA,70,80);island.Settle();
        Check(island.Page()==IslandPage::Files,"an empty clipboard body passes its wheel gesture to panel navigation");
        WheelAt(owner,-WHEEL_DELTA,70,80);island.Settle();
        Check(island.Page()==IslandPage::Music,"an empty file tray also advances to the next panel");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Files,"reverse wheel navigation wraps back to the file tray");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Clipboard,"reverse wheel reaches clipboard from files");
        for(int i=0;i<25;++i)WriteText(owner,L"Clipboard item "+std::to_wstring(i));
        island.Settle();
        WheelAt(owner,-WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Files,"top-bar navigation bypasses even an overflowing clipboard list");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        WheelAt(owner,WHEEL_DELTA,70,80,true);island.Settle();
        Check(island.Page()==IslandPage::Files,"horizontal wheel keeps advancing panels over tool contents");
        WheelAt(owner,-WHEEL_DELTA,70,80,true);island.Settle();
        Check(island.Page()==IslandPage::Clipboard,"horizontal reverse wheel returns from files to clipboard");
        Scroll(owner,20);Click(owner,70,45);Pump(20);island.Settle();
        Check(ReadText(owner)==L"Clipboard item 9","clipboard history is bounded and its older rows are reachable by scrolling");
        Save(island,L"clipboard-copied.png");
        const auto copied=island.Frame().pixels;
        SendMessageW(owner,WM_TIMER,11,0);island.Settle();
        Check(island.Frame().pixels!=copied,"the inline copied status clears after its feedback timer");
        island.Settle();
        Click(owner,330,169);island.Settle();
        const auto cleared=island.Frame().pixels;
        Click(owner,70,45);Pump(20);
        Check(ReadText(owner)==L"Clipboard item 9"&&island.Frame().pixels==cleared,"clearing history empties the rows without clearing the system clipboard");
        WriteText(owner,L"A useful text snippet");WriteText(owner,L"Plan for tomorrow\r\nReview the design");island.Settle();
        const auto beforeDuplicate=tools->history;
        WriteText(owner,L"Plan for tomorrow\r\nReview the design");island.Settle();
        Check(beforeDuplicate==tools->history,"consecutive identical clipboard updates do not duplicate history");
        WriteText(owner,std::wstring(IslandTextLimit+1,L'x'));island.Settle();
        Check(beforeDuplicate==tools->history,"oversize text is ignored without displacing the bounded history");
        Save(island,L"clipboard-populated.png");
        WheelAt(owner,-WHEEL_DELTA,70,80);island.Settle();
        Check(island.Page()==IslandPage::Files,"a short populated clipboard does not trap the wheel when there is nothing to scroll");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        const auto beforeClipDrag=tools->history;
        const auto beforeClipSequence=GetClipboardSequenceNumber();
        DragTo(owner,70,69,70,45);island.Settle();
        Check(tools->history==beforeClipDrag&&GetCapture()==owner,"clipboard reordering previews without mutating the saved order");
        Save(island,L"clipboard-reordering.png");
        const auto movingClip=island.Frame().pixels;Pump(80);island.Settle();
        Check(island.Frame().pixels!=movingClip,"clipboard rows use the organizer motion while making room for the dragged row");
        ReleaseAt(owner,70,45);Pump(200);island.Settle();
        Check(tools->history.front()==beforeClipDrag[1]&&tools->history[1]==beforeClipDrag[0]&&GetClipboardSequenceNumber()==beforeClipSequence,
            "releasing a reordered clipboard row changes only the history order, without copying");
        const auto reorderedClips=tools->history;
        DragTo(owner,70,45,70,69);ReleaseCapture();Pump(200);island.Settle();
        Check(tools->history==reorderedClips,"capture loss cancels a clipboard preview without committing it");
        DragTo(owner,70,69,70,45);WriteText(owner,L"New entry during drag");island.Settle();
        Check(GetCapture()!=owner&&tools->history.size()==3&&tools->history.front()->text==L"New entry during drag",
            "an incoming clipboard record cancels a stale drag rather than dropping or replacing records");
        Pump(220);island.Settle();const auto deletionSequence=GetClipboardSequenceNumber();
        SendMessageW(owner,WM_MOUSEMOVE,0,MAKELPARAM(Px(owner,330),Px(owner,45)));island.Settle();Save(island,L"clipboard-delete-button.png");
        Click(owner,330,45);island.Settle();
        Check(tools->history==reorderedClips&&GetClipboardSequenceNumber()==deletionSequence,
            "the separate row delete button removes exactly that history entry without changing the system clipboard");
        tools->Flush();
        {IslandToolsData loaded(folder/L"history.dat");
         Check(loaded.history.size()==tools->history.size()&&loaded.history.front()->Same(*tools->history.front()),"clipboard sorting and individual deletion survive restart");}
        std::vector<std::wstring> files;
        for(int i=0;i<7;++i){const auto file=folder/(L"Project draft "+std::to_wstring(i)+L".txt");std::ofstream(file)<<"fixture";files.push_back(file.wstring());}
        const auto retainedHistory=tools->history;
        tools->ApplyPreferences(false,false,20);island.RefreshTools();island.Settle();
        Check(island.Page()==IslandPage::Music,"disabling the active clipboard returns to the components page");
        Drop(owner,files);WriteText(owner,L"Disabled interval stays private");island.Settle();
        Check(tools->files.empty()&&tools->history==retainedHistory,"disabled stash rejects new files while clipboard keeps its existing records");
        tools->ApplyPreferences(true,true,20);island.RefreshTools();island.Settle();
        Drop(owner,files);Drop(owner,{files.front()});island.Settle();
        Check(island.Page()==IslandPage::Files,"file drops select the separate staging page");
        const auto retainedFiles=tools->files;
        tools->ApplyPreferences(true,false,20);island.RefreshTools();island.Settle();
        Check(island.Page()==IslandPage::Music&&tools->files==retainedFiles,"disabling the active stash returns home and preserves staged files");
        tools->ApplyPreferences(true,true,20);island.RefreshTools();Click(owner,82,14);island.Settle();
        WheelAt(owner,-WHEEL_DELTA,180,14);island.Settle();
        Check(island.Page()==IslandPage::Music,"top-bar navigation bypasses overflowing staged files");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        Click(owner,54,65);Pump(20);
        Check(openedPath==files.front(),"clicking a staged file opens its original path through the Shell host port");
        Scroll(owner,20);Click(owner,54,65);Pump(20);
        Check(openedPath==files[3],"the file page scrolls to additional staged files");
        Click(owner,50,169);Pump(20);
        Check(ReadFiles(owner)==files,"copy all includes every unique held file in drop order");
        Scroll(owner,-20);SendMessageW(owner,WM_TIMER,11,0);
        for(unsigned waited=0;OrganizerIconCache::ActiveWorkers()&&waited<5000;waited+=20)Pump(20);
        island.Settle();Save(island,L"files-populated.png");
        const auto beforeFileDrag=tools->files;
        openedPath.clear();const auto fileSequence=GetClipboardSequenceNumber();
        DragTo(owner,135,65,54,65);island.Settle();Save(island,L"files-reordering.png");
        Check(tools->files==beforeFileDrag&&dragCalls==0,"moving within the file tray previews sorting instead of starting a Shell drag");
        ReleaseAt(owner,54,65);Pump(220);island.Settle();
        Check(tools->files.front()==files[1]&&tools->files[1]==files[0]&&openedPath.empty()&&GetClipboardSequenceNumber()==fileSequence,
            "a file reorder does not open, copy, move or delete any original file");
        const auto sortedFiles=tools->files;
        DragTo(owner,54,65,215,65);SendMessageW(owner,WM_KEYDOWN,VK_ESCAPE,0);Pump(180);island.Settle();
        Check(tools->files==sortedFiles&&GetCapture()!=owner,"Escape cancels a file reorder");
        DragTo(owner,54,65,340,65);Pump(380);ReleaseAt(owner,340,65);Pump(200);island.Settle();
        Check(std::find(tools->files.begin(),tools->files.end(),files[1])-tools->files.begin()>=4,
            "holding at the file viewport edge scrolls and sorts beyond the initially visible icons");
        tools->Flush();
        {IslandToolsData loaded(folder/L"history.dat");Check(loaded.files==tools->files,"file sorting survives restart");}
        Click(owner,330,169);island.Settle();
        for(const auto& path:files)Check(std::filesystem::exists(path),"clearing staging leaves original files intact");
        Save(island,L"files-empty.png");
        Click(owner,26,14);island.Settle();Check(island.Page()==IslandPage::Music,"Lume mark returns to the components");
        island.Expand(false);island.Settle();OleDrop(owner,files.front(),island);
        Check(island.Expanded()&&island.Page()==IslandPage::Files,"dropping onto the collapsed island opens the file tray");
        Click(owner,50,169);Pump(20);Check(ReadFiles(owner)==std::vector<std::wstring>{files.front()},"clear removed earlier file references");
        SendMessageW(owner,WM_TIMER,11,0);island.Settle();
        const auto beforeDrag=ReadFiles(owner);
        SendMessageW(owner,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(Px(owner,54),Px(owner,65)));
        SendMessageW(owner,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(Px(owner,380),Px(owner,65)));
        SendMessageW(owner,WM_LBUTTONUP,0,MAKELPARAM(Px(owner,54),Px(owner,65)));
        Check(dragCalls==1&&draggedFiles==std::vector<std::wstring>{files.front()}&&
              dragEffects==(DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK),"dragging a staged icon offers the real Shell file data without moving the original");
        Check(ReadFiles(owner)==beforeDrag&&std::filesystem::exists(files.front()),"drag release does not trigger click-copy or remove the source file");
        dragResult=DROPEFFECT_NONE;
        SendMessageW(owner,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(Px(owner,54),Px(owner,65)));
        SendMessageW(owner,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(Px(owner,380),Px(owner,65)));
        Check(tools->files.size()==1,"canceling a drag keeps the staged reference");
        dragResult=DROPEFFECT_MOVE;
        SendMessageW(owner,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(Px(owner,54),Px(owner,65)));
        SendMessageW(owner,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(Px(owner,380),Px(owner,65)));
        Check(tools->files.empty()&&std::filesystem::exists(files.front()),"a successful Shell move removes only the staging reference; the target owns the actual move");
        dragResult=DROPEFFECT_COPY;
        Drop(owner,{files.front(),files[1]});island.Settle();
        const auto arrivalStart=island.Frame().pixels;Save(island,L"files-arriving.png");Pump(140);island.Settle();
        Check(island.Frame().pixels!=arrivalStart,"new file icons animate into their actual native positions");
        Pump(400);island.Settle();Save(island,L"files-ready.png");
        WheelAt(owner,-WHEEL_DELTA,70,80);island.Settle();
        Check(island.Page()==IslandPage::Music,"a short file tray advances panels from the body like a short clipboard");
        WheelAt(owner,WHEEL_DELTA,180,14);island.Settle();
        // The small cross removes exactly one reference and keeps its source.
        Click(owner,85,40);island.Settle();
        Check(tools->files==std::vector<std::wstring>{files[1]}&&std::filesystem::exists(files.front()),"single-file removal leaves the source file intact");
        IslandClip cut;cut.kind=IslandClip::Kind::Files;cut.files={files[2],files[3]};cut.effect=DROPEFFECT_MOVE;
        Check(WriteIslandClipboard(owner,cut),"external cut fixture writes native file-list and preferred move formats");Pump(30);
        Check(!tools->history.empty()&&tools->history.front()->kind==IslandClip::Kind::Files&&tools->history.front()->effect==DROPEFFECT_MOVE,"file cuts enter history with their move semantics");
        Click(owner,54,14);island.Settle();Click(owner,65,45);Pump(20);
        IslandClip restored;Check(ReadIslandClipboard(owner,restored)==IslandClipboardRead::Ready&&restored.files==cut.files&&restored.effect==DROPEFFECT_MOVE,"restoring a cut entry preserves a real file cut rather than converting it to text");
        IslandClip picture;picture.kind=IslandClip::Kind::Image;picture.imageType=IslandClip::ImageType::Dib;
        BITMAPINFOHEADER header{};header.biSize=sizeof(header);header.biWidth=8;header.biHeight=-6;header.biPlanes=1;header.biBitCount=32;header.biSizeImage=8*6*4;
        picture.image.resize(sizeof(header)+header.biSizeImage);std::memcpy(picture.image.data(),&header,sizeof(header));
        auto* pixels=reinterpret_cast<std::uint32_t*>(picture.image.data()+sizeof(header));
        for(unsigned i=0;i<48;++i)pixels[i]=i%2?0xff31b6dc:0xff8ae4bd;
        Check(WriteIslandClipboard(owner,picture),"external image fixture publishes real DIB image data");Pump(30);island.Settle();
        Check(tools->history.front()->kind==IslandClip::Kind::Image&&tools->history.front()->thumbnail&&tools->history.front()->imageWidth==8,"image history records a native thumbnail and original image data");
        const auto capturedImage=tools->history.front();
        Click(owner,65,45);Pump(20);Check(ReadIslandClipboard(owner,restored)==IslandClipboardRead::Ready&&restored.Same(*capturedImage),"clicking an image restores the full native image payload to the clipboard");
        const auto pngResource=FindResourceW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(6209),RT_RCDATA);
        const auto pngData=static_cast<const BYTE*>(LockResource(LoadResource(GetModuleHandleW(nullptr),pngResource)));
        IslandClip png;png.kind=IslandClip::Kind::Image;png.imageType=IslandClip::ImageType::Png;
        png.image.assign(pngData,pngData+SizeofResource(GetModuleHandleW(nullptr),pngResource));
        Check(WriteIslandClipboard(owner,png),"PNG image writes both its original data and a Windows DIB fallback");Pump(25);
        Check(IsClipboardFormatAvailable(CF_DIBV5)&&tools->history.front()->imageType==IslandClip::ImageType::Png&&tools->history.front()->image.empty()&&tools->history.front()->ImageData()==png.image,"PNG history keeps its lossless alpha image and remains pasteable by DIB consumers");
        SendMessageW(owner,WM_TIMER,11,0);WriteText(owner,L"文字、图片和剪切的文件都可以保存");island.Settle();Save(island,L"clipboard-mixed.png");
        const auto beforeExcluded=tools->history.size();
        Check(OpenClipboard(owner)&&EmptyClipboard(),"private clipboard fixture opens");
        const auto privateText=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,40);auto* privateBytes=static_cast<wchar_t*>(GlobalLock(privateText));
        std::copy_n(L"private password",17,privateBytes);GlobalUnlock(privateText);SetClipboardData(CF_UNICODETEXT,privateText);
        const auto privateFlag=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(DWORD));
        SetClipboardData(RegisterClipboardFormatW(L"CanIncludeInClipboardHistory"),privateFlag);CloseClipboard();Pump(30);
        Check(tools->history.size()==beforeExcluded,"password-manager exclusion flags keep private content out of the history");
        const auto locked=CreateEventW(nullptr,TRUE,FALSE,nullptr),unlock=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        const auto desktop=GetThreadDesktop(GetCurrentThreadId());bool writerReady=false;
        std::thread clipboardWriter([&]{
            SetThreadDesktop(desktop);const auto window=CreateWindowExW(0,L"STATIC",L"Clipboard lock fixture",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            if(window&&OpenClipboard(window)){
                EmptyClipboard();const auto block=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,80);auto* value=static_cast<wchar_t*>(GlobalLock(block));
                std::copy_n(L"copy while busy",16,value);GlobalUnlock(block);writerReady=SetClipboardData(CF_UNICODETEXT,block)!=nullptr;
                SetEvent(locked);WaitForSingleObject(unlock,2000);CloseClipboard();
            }else SetEvent(locked);
            if(window)DestroyWindow(window);
        });
        const auto lockDeadline=GetTickCount64()+2000;
        while(WaitForSingleObject(locked,0)!=WAIT_OBJECT_0&&GetTickCount64()<lockDeadline)Pump(5);
        const bool sawLock=WaitForSingleObject(locked,0)==WAIT_OBJECT_0;
        SendMessageW(owner,WM_CLIPBOARDUPDATE,0,0);Pump(25);SetEvent(unlock);clipboardWriter.join();CloseHandle(locked);CloseHandle(unlock);
        Check(sawLock&&writerReady,"external application holds a new clipboard sequence");Pump(180);
        Check(tools->history.front()->text==L"copy while busy","timer retries record content once the external clipboard owner releases it");
        const auto edgeEntry=tools->history.front();const auto edgeSequence=GetClipboardSequenceNumber();
        Scroll(owner,-20);DragTo(owner,70,45,70,150);Pump(380);ReleaseAt(owner,70,150);Pump(180);island.Settle();
        Check(std::find(tools->history.begin(),tools->history.end(),edgeEntry)-tools->history.begin()>=4&&GetClipboardSequenceNumber()==edgeSequence,
            "clipboard edge scrolling can sort mixed text, file and image history beyond the first five rows");
        tools->Flush();
        {IslandToolsData loaded(folder/L"history.dat");
         Check(loaded.files==tools->files&&loaded.history.size()==tools->history.size()&&std::equal(loaded.history.begin(),loaded.history.end(),tools->history.begin(),[](const auto& a,const auto& b){return a->Same(*b);}),"restart restores the complete manually sorted clipboard history and staged paths");
         Check(std::any_of(loaded.history.begin(),loaded.history.end(),[](const auto& entry){return entry->kind==IslandClip::Kind::Image&&entry->thumbnail;}),"restart retains image bytes and rebuilds their thumbnails");
         Check(std::all_of(loaded.history.begin(),loaded.history.end(),[&](const auto& entry){return entry->kind!=IslandClip::Kind::Image||(entry->image.empty()&&entry->ImageData()==tools->FindClip(entry->id)->ImageData()&&!entry->ImageData().empty());}),"restart keeps full images in their own encrypted files instead of memory");}
        {std::ifstream input(folder/L"history.dat",std::ios::binary);const std::string encrypted((std::istreambuf_iterator<char>(input)),{});
         Check(encrypted.find("copy while busy")==std::string::npos,"persisted clipboard content is encrypted rather than plain text");}
        Check(std::count_if(tools->history.begin(),tools->history.end(),[](const auto& entry){return entry->kind==IslandClip::Kind::Image;})>=2,"independent PNG and DIB histories are both retained");
        Click(owner,82,14);island.Settle();
        for(const int width:{1920,640}){
            island.SetMonitor({L"tools-fit",{0,0,width,1080},{0,0,width,1040},true});
            island.Settle();RECT client{};GetClientRect(owner,&client);
            Check(client.right<=width&&client.bottom<=Px(owner,184),"independent tool pages fit the selected monitor");
            Save(island,width==640?L"files-narrow.png":L"files-wide.png");
        }
        island.Expand(false);island.Settle();const auto compact=island.Frame().pixels;
        WriteText(owner,L"A new external copy");island.Settle();
        Save(island,L"copy-success.png");
        Check(!island.Expanded()&&island.Frame().pixels!=compact,"an external copy shows a green-check success capsule while collapsed");
        SendMessageW(owner,WM_TIMER,11,0);island.Settle();
        Check(island.Frame().pixels==compact,"copy feedback restores the compact island when its timer expires");
        WriteText(owner,L"Visible copy before disabling automatic popup");island.Settle();
        Check(island.Frame().pixels!=compact,"an enabled copy can replace an already visible idle capsule");
        display.autoPopupEnabled=false;
        Check(island.SetDisplay(display),"disable copied capsule popup live");island.Settle();
        Check(island.Handle()==owner&&island.Frame().pixels==compact,"disabling clears an active copied capsule");
        {
            IslandWindow mirror(GetModuleHandleW(nullptr),{},[]{return true;});
            mirror.SetToolsData(tools);
            mirror.SetMonitor({L"tools-copy-mirror",{0,0,1280,1080},{0,0,1280,1040},false});
            auto mirrorDisplay=display;
            mirrorDisplay.autoHide=true;
            Check(mirror.Start(prefs,mirrorDisplay),"start an idle mirror with automatic popups disabled");
            const auto mirrorTucked=[&] {
                RECT bounds{};GetWindowRect(mirror.Handle(),&bounds);
                return bounds.bottom>0&&bounds.bottom<=Px(mirror.Handle(),8);
            };
            Pump(3200);mirror.Settle();
            Check(mirrorTucked(),"mirror tucks before the copy");
            WriteText(owner,L"Quiet clipboard history",false);
            SendMessageW(owner,WM_CLIPBOARDUPDATE,0,0);Pump(30);
            island.Settle();mirror.Settle();
            Check(island.Frame().pixels==compact&&tools->history.front()->text==L"Quiet clipboard history",
                  "suppressed external copy still records history without showing feedback");
            Check(mirrorTucked(),"shared clipboard refresh does not wake a tucked mirror");
        }
        island.Expand(true);island.Settle();Click(owner,54,14);island.Settle();
        Check(island.Page()==IslandPage::Clipboard,"manual opening can still select clipboard history");
        Click(owner,65,45);Pump(20);
        Check(ReadText(owner)==L"Quiet clipboard history","manual copy from history still works");
        island.Expand(false);island.Settle();
        WriteText(owner,L"Queued quiet clipboard entry",false);
        display.autoPopupEnabled=true;
        Check(island.SetDisplay(display),"reenable copied capsule popup live");Pump(30);island.Settle();
        Check(island.Frame().pixels==compact&&tools->history.front()->text==L"Queued quiet clipboard entry",
              "delayed message records the old copy silently after reenabling");
        WriteText(owner,L"Copy then expand");island.Settle();
        const auto feedbackPoint=MAKELPARAM(Px(owner,120),Px(owner,16));
        SendMessageW(owner,WM_LBUTTONDOWN,0,feedbackPoint);SendMessageW(owner,WM_TIMER,11,0);SendMessageW(owner,WM_LBUTTONUP,0,feedbackPoint);island.Settle();
        Check(island.Expanded()&&island.Page()==IslandPage::Clipboard,"clicking copied feedback opens clipboard history directly, including when its timer expires during the click");
        for(const auto* entry:{&cut,&png}){
            island.Expand(false);island.Settle();Check(WriteIslandClipboard(owner,*entry),"external file or image copy publishes");Pump(30);island.Settle();
            Click(owner,120,16);island.Settle();
            Check(island.Expanded()&&island.Page()==IslandPage::Clipboard,"file and image copy-success capsules both open clipboard history directly");
        }
        island.Expand(false);island.Settle();WriteText(owner,L"Expand copy feedback by hover");island.Settle();
        island.Expand(true);island.Settle();
        Check(island.Page()==IslandPage::Clipboard,"expansion during copied feedback also selects clipboard history for hover expansion");
        island.Expand(false);island.Settle();WriteText(owner,L"Copy before reminder");island.Settle();
        Check(island.ShowNotice("tools-reminder",L"Reminder",L"now"),"a reminder can arrive during copy feedback");island.Settle();
        RECT reminder{};GetClientRect(owner,&reminder);
        Check(reminder.right>Px(owner,236),"a reminder takes over the short copy-success capsule");
        island.ClearNotifications();tools->history.clear();tools->ApplyPreferences(true,true,200);
        for(unsigned i=0;i<150;++i){IslandClip clip;clip.text=L"Large native history "+std::to_wstring(i);tools->Remember(std::move(clip));}
        island.RefreshTools();island.Expand(true);island.Settle();Click(owner,54,14);island.Settle();
        Scroll(owner,110);island.Settle();const auto largeHistory=tools->history;
        Click(owner,70,45);Pump(20);
        Check(ReadText(owner)==L"Large native history 39","native clipboard actions beyond index 100 do not collide with file action IDs");
        Click(owner,330,45);island.Settle();
        Check(tools->history.size()==149&&!tools->FindClip(largeHistory[110]->id)&&tools->history.front()->id==largeHistory.front()->id,
            "native deletion beyond index 100 removes exactly the visible clipboard entry");
        island.Stop();
        Check(dropTargets.empty(),"stopping revokes the OLE file drop registration");
        const auto clipboardOwner=CreateWindowExW(0,L"STATIC",L"Clipboard fixture",WS_POPUP,0,0,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Check(clipboardOwner!=nullptr,"independent clipboard owner starts after island shutdown");
        WriteText(clipboardOwner,L"after stop");Pump(20);DestroyWindow(clipboardOwner);
        Check(island.Frame().pixels.empty(),"stopping releases the surface and the clipboard listener");
        for(const auto& path:files)std::filesystem::remove(path);tools->Flush();tools.reset();std::filesystem::remove(folder/L"history.dat");std::filesystem::remove_all(folder/L"history.dat.images");std::filesystem::remove(folder);
    }
    Gdiplus::GdiplusShutdown(token);CoUninitialize();
}
}
int main(){
    const auto original=GetProcessWindowStation();
    const auto station=CreateWindowStationW(nullptr,0,WINSTA_ALL_ACCESS,nullptr);
    if(!station){std::cerr<<"FAIL: create isolated window station error="<<GetLastError()<<'\n';return 1;}
    USEROBJECTFLAGS flags{};DWORD needed=0;
    if(!GetUserObjectInformationW(station,UOI_FLAGS,&flags,sizeof(flags),&needed)||(flags.dwFlags&WSF_VISIBLE)){
        std::cerr<<"FAIL: clipboard fixture must use a noninteractive window station\n";CloseWindowStation(station);return 1;
    }
    if(!SetProcessWindowStation(station)){std::cerr<<"FAIL: select isolated window station error="<<GetLastError()<<'\n';CloseWindowStation(station);return 1;}
    const auto desktop=CreateDesktopW(L"Tools",nullptr,nullptr,0,GENERIC_ALL,nullptr);
    bool success=false;
    std::thread runner([&]{try{Check(desktop&&SetThreadDesktop(desktop),"bind isolated clipboard desktop");
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);Scenario();success=true;}
        catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';}});runner.join();
    if(desktop)CloseDesktop(desktop);SetProcessWindowStation(original);CloseWindowStation(station);
    if(success)std::cout<<"PASS: separate tools, transparent Lume icon, clipboard history, file staging, copy feedback and lifecycle\n";
    return success?0:1;
}
