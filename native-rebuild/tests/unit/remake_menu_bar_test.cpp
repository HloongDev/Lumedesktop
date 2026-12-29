#include "apps/settings-shell/menu_bar/menu_bar_controller.h"
#include "apps/settings-shell/menu_bar/menu_bar_page.h"
#include "apps/settings-shell/ui/navigation.h"
#include "platform/windows/local_settings_file_store.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
using namespace lume;
namespace {
using remake::MenuBarController;
using menu_bar::Preferences;
using menu_bar::Material;
void Check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
constexpr char Path[] = "D:\\LumeMenuBarIsolated\\menu-bar.json";
struct Files final : settings::IFileStore {
    std::map<std::string,std::string> entries;
    bool failWrite=false, failRename=false;
    unsigned writes=0;
    bool Read(const std::string& path,std::string& out) const override {
        const auto it=entries.find(path); if(it==entries.end())return false; out=it->second;return true;
    }
    bool Exists(const std::string& path) const override{return entries.count(path)!=0;}
    bool Write(const std::string& path,const std::string& value) override {
        ++writes;if(failWrite)return false;entries[path]=value;return true;
    }
    bool Rename(const std::string& from,const std::string& to) override {
        const auto it=entries.find(from);if(failRename||it==entries.end())return false;
        entries[to]=it->second;entries.erase(it);return true;
    }
    bool Remove(const std::string& path) override {entries.erase(path);return true;}
};
struct State {
    Preferences preferences;
    bool initialized=false, failApply=false, failDisable=false, shellReady=true;
    unsigned starts=0, applies=0, shutdowns=0;
    std::string language;
};
class Runtime final : public MenuBarController::Runtime {
public:
    explicit Runtime(std::shared_ptr<State> value):state(std::move(value)){}
    bool Initialize(HINSTANCE, HWND, const Preferences& p, std::function<void()>, bool effects, std::string_view lang) override {
        Check(!effects,"controller tests must never use actual system effects");
        state->initialized=state->shellReady;++state->starts;state->preferences=p;state->language=lang;return state->initialized;
    }
    bool Apply(const Preferences& p) override {
        ++state->applies;
        if(!state->initialized || state->failApply || (state->failDisable&&!p.enabled))return false;
        state->preferences=p;return true;
    }
    void SetLanguage(std::string_view lang) override {state->language=lang;}
    void Shutdown() override {state->initialized=false;state->preferences.enabled=false;++state->shutdowns;}
    bool Running() const override {return state->initialized&&state->preferences.enabled;}
    std::string Error() const override {return {};}
private:
    std::shared_ptr<State> state;
};
std::unique_ptr<Runtime> Port(const std::shared_ptr<State>& state) {return std::make_unique<Runtime>(state);}
void ShellStartup() {
    Files files;auto state=std::make_shared<State>();
    MenuBarController controller(&files,Port(state));
    state->shellReady=false;
    Check(!controller.Initialize(nullptr,nullptr,Path,{},false)&&!controller.Running(),"shell not ready at logon");
    controller.CheckStartup();
    Check(!controller.Running()&&state->starts==2,"failed registration can retry");
    state->shellReady=true;
    controller.CheckStartup();
    controller.CheckStartup();
    Check(controller.Running()&&state->starts==3&&!files.writes,"recovers once without rewriting preferences");
    Check(controller.SetEnabled(false),"disable after recovery");
    controller.CheckStartup();
    Check(!controller.Running()&&state->starts==3,"pending check respects disabled setting");
    controller.Shutdown();
    controller.CheckStartup();
    Check(state->starts==3,"shutdown cancels recovery");
}
void NewAndRestart() {
    Files files;auto state=std::make_shared<State>();
    MenuBarController controller(&files,Port(state));
    controller.SetLanguage("en");
    Check(controller.Initialize(nullptr,nullptr,Path,{},false)&&controller.Enabled()&&controller.Running()&&
        files.entries.empty()&&!files.writes&&state->language=="en"&&controller.Preferences().material==Material::Frosted&&
        controller.Preferences().wallpaperShortcut&&state->preferences.wallpaperShortcut,
        "fresh initialization shows the wallpaper shortcut on the frosted bar without creating a profile");
    Check(controller.SetEnabled(false)&&controller.SetAllDisplays(false)&&controller.SetApplicationMenus(false)&&controller.SetReserveWorkArea(false)&&
        controller.SetHideFullscreen(false)&&controller.SetAutoHide(true)&&controller.SetWallpaperShortcut(false)&&!controller.Enabled(),
        "inactive display, auto-hide and shortcut choices can be saved independently");
    Check(controller.SetMaterial(Material::Transparent)&&state->preferences.material==Material::Transparent&&
        !controller.Enabled(),"an inactive bar retains its selected material");
    Check(controller.SetEnabled(true)&&controller.Running()&&!state->preferences.allDisplays&&
        !state->preferences.applicationMenus&&!state->preferences.reserveWorkArea&&!state->preferences.hideFullscreen&&
        state->preferences.autoHide&&state->preferences.material==Material::Transparent&&!state->preferences.wallpaperShortcut,
        "the enabled runtime receives every saved display option including auto-hide");
    Check(controller.SetEnabled(false)&&!controller.Running()&&!controller.Preferences().allDisplays&&controller.Preferences().autoHide,
        "turning the bar off retains the other choices");
    controller.Shutdown();
    MenuBarController restarted(&files,Port(state));
    Check(restarted.Initialize(nullptr,nullptr,Path,{},false)&&!restarted.Enabled()&&
        !restarted.Preferences().allDisplays&&!restarted.Preferences().applicationMenus&&restarted.Preferences().autoHide&&
        restarted.Preferences().material==Material::Transparent&&!restarted.Preferences().wallpaperShortcut,
        "restart preserves auto-hide, a disabled shortcut, disabled bar and custom material");
    Check(restarted.Reset()&&restarted.Preferences()==Preferences{}&&restarted.Running(),
        "reset restores enabled frosted defaults");
}
void FailedTransactions() {
    Files files;auto state=std::make_shared<State>();MenuBarController controller(&files,Port(state));
    Check(controller.Initialize(nullptr,nullptr,Path,{},false),"transaction fixture initializes");
    files.failRename=true;
    Check(!controller.SetEnabled(false)&&controller.Enabled()&&controller.Running()&&files.entries.empty()&&
        controller.Error()=="preferences-save", "a failed atomic save rolls the live bar back and retains its previous configuration");
    files.failRename=false;
    Check(controller.SetEnabled(false)&&controller.SetEnabled(true),"retrying the user's action can stop, restart and save the bar");
    const auto committed=files.entries.at(Path);
    files.failWrite=true;
    Check(!controller.SetAllDisplays(false)&&controller.Preferences().allDisplays&&state->preferences.allDisplays&&
        controller.Running()&&files.entries.at(Path)==committed,"failed edits restore the previous live monitor scope");
    Check(!controller.SetMaterial(Material::Transparent)&&controller.Preferences().material==Material::Frosted&&
        state->preferences.material==Material::Frosted&&files.entries.at(Path)==committed,
        "a material save failure restores the actual runtime material and saved selection");
    files.failWrite=false;state->failApply=true;
    const auto writes=files.writes;
    Check(!controller.SetEnabled(false)&&files.entries.at(Path)==committed&&files.writes==writes,
        "runtime apply failure cannot persist an unapplied preference");
    state->failApply=false;
    Check(controller.Retry()&&controller.Enabled()&&controller.Running(),"reloading recovers the committed runtime after an apply failure");
    const auto beforeInvalid=state->applies;
    Check(!controller.SetMaterial(static_cast<Material>(99))&&state->applies==beforeInvalid&&files.entries.at(Path)==committed,
        "an unknown material is rejected before applying or saving");
    Check(controller.Retry()&&controller.SetMaterial(Material::Transparent)&&state->preferences.material==Material::Transparent,
        "a successful retry commits the chosen material to both storage and runtime");
    const auto transparent=files.entries.at(Path);state->failApply=true;
    Check(!controller.SetMaterial(Material::Frosted)&&controller.Preferences().material==Material::Transparent&&
        files.entries.at(Path)==transparent,"an unapplied material selection cannot replace the confirmed material or file");
    state->failApply=false;
    Check(controller.Retry()&&controller.Preferences().material==Material::Transparent&&controller.Running(),
        "reload restores the confirmed material after an apply and rollback failure");
}
void CorruptionAndConflict() {
    Files files;files.entries[Path]="{\"version\":20,\"preferences\":{}}";
    auto state=std::make_shared<State>();MenuBarController controller(&files,Port(state));
    const auto original=files.entries.at(Path);
    Check(!controller.Initialize(nullptr,nullptr,Path,{},false)&&controller.Error()=="preferences-load"&&state->starts==0,
        "a future profile never starts a default bar");
    Check(!controller.SetEnabled(true)&&files.entries.at(Path)==original&&!files.writes,
        "a blocked profile cannot be overwritten from its toggle");
    files.entries[Path]=menu_bar::Encode({});
    Check(controller.Retry(),"reload can recover after the source profile is repaired");
    Preferences external;external.allDisplays=false;files.entries[Path]=menu_bar::Encode(external);
    const auto before=state->applies;
    Check(!controller.SetEnabled(true)&&controller.Error()=="preferences-conflict"&&state->applies==before,
        "an external valid edit is detected before any runtime or storage mutation");
    Check(controller.Retry()&&!controller.Preferences().allDisplays&&controller.SetEnabled(true),
        "explicit reload preserves the external edit and accepts new user changes");
}
void FailedRollback() {
    Files files;Preferences off;off.enabled=false;files.entries[Path]=menu_bar::Encode(off);
    const auto original=files.entries.at(Path);
    auto state=std::make_shared<State>();MenuBarController controller(&files,Port(state));
    Check(controller.Initialize(nullptr,nullptr,Path,{},false),"rollback fixture initializes");
    files.failRename=true;state->failDisable=true;
    Check(!controller.SetEnabled(true)&&controller.Error()=="runtime-rollback"&&!controller.Running()&&
        !controller.Enabled()&&files.entries.at(Path)==original,"a failed rollback stops the runtime and preserves the original saved-off state");
    files.failRename=false;state->failDisable=false;
    Check(controller.Retry()&&!controller.Enabled()&&!controller.Running()&&controller.SetEnabled(true),
        "the recovery action reinitializes a stopped runtime and remains usable");
}
void MaterialGroupReset() {
    Files files;auto state=std::make_shared<State>();MenuBarController controller(&files,Port(state));
    Check(controller.Initialize(nullptr,nullptr,Path,{},false),"group reset fixture initializes");
    Preferences original{false,false,false,false,false,Material::Automatic};
    original.wallpaperShortcut=false;
    Check(controller.Apply(original),"group reset fixture has independent custom choices");
    remake::MenuBarPage page(controller);
    remake::PageBounds bounds{252,720,690,0};
    for(const char* language:{"zh-CN","zh-TW","en"}) {
        Check(controller.Apply(original),"restore each language reset fixture");
        page.Refresh(language);
        const auto row=page.GuideTarget(bounds,{1,0,1});
        Check(row.bottom>row.top&&page.Click(nullptr,bounds,bounds.right-18,row.top-16),
            "material heading reset is an actual clickable page control");
        auto expected=original;expected.material=Material::Frosted;
        Check(controller.Preferences()==expected&&state->preferences==expected&&
            !controller.Enabled(),"material group reset preserves every explicit boolean, including saved-off");
    }
    Check(controller.Apply(original),"restore the independent enable reset fixture");
    page.Refresh("en");
    const auto enable=page.GuideTarget(bounds,{0,0,1});
    auto enabled=original;enabled.enabled=true;
    Check(page.Click(nullptr,bounds,bounds.right-18,enable.top-16)&&
        controller.Preferences()==enabled&&state->preferences==enabled,
        "the enable group reset restores the new enabled default while preserving material and other choices");
    Check(controller.Apply(original),"restore save failure fixture");
    page.Refresh("en");
    const auto row=page.GuideTarget(bounds,{1,0,1});files.failWrite=true;
    Check(page.Click(nullptr,bounds,bounds.right-18,row.top-16)&&
        controller.Preferences()==original&&state->preferences==original&&*page.Error().english,
        "a failed material group reset retains the selected material and displays feedback");
}
void WallpaperShortcutGroup() {
    Files files;auto state=std::make_shared<State>();MenuBarController controller(&files,Port(state));
    const Preferences original{false,false,false,false,false,Material::Transparent};
    Check(controller.Initialize(nullptr,nullptr,Path,{},false)&&controller.Apply(original),
        "customize all other options while the wallpaper shortcut is on");
    auto hidden=original;hidden.wallpaperShortcut=false;
    remake::MenuBarPage page(controller);
    const remake::PageBounds bounds{252,720,690,0};
    for(const char* language:{"zh-CN","zh-TW","en"}) {
        page.Refresh(language);
        const auto material=page.GuideTarget(bounds,{1,0,1});
        const auto row=page.GuideTarget(bounds,{2,0,1});
        const auto applications=page.GuideTarget(bounds,{3,0,1});
        Check(row.top>material.bottom&&row.bottom>row.top&&row.bottom<applications.top,
            "the shortcut group sits between material and application menus");
        Check(page.Click(nullptr,bounds,bounds.right-24,(row.top+row.bottom)/2)&&
            controller.Preferences()==hidden&&state->preferences==hidden&&!controller.Running(),
            "the wallpaper switch hides only that shortcut without activating the bar");
        const auto committed=files.entries.at(Path);
        files.failWrite=true;
        Check(page.Click(nullptr,bounds,bounds.right-18,row.top-16)&&controller.Preferences()==hidden&&
            state->preferences==hidden&&files.entries.at(Path)==committed&&*page.Error().For(language),
            "failed shortcut reset restores the runtime, storage and page state");
        files.failWrite=false;
        Check(page.Click(nullptr,bounds,bounds.right-18,row.top-16)&&controller.Preferences()==original&&
            state->preferences==original&&!*page.Error().For(language),
            "reset restores only the wallpaper shortcut and clears the previous error");
    }
    remake::Navigation navigation;
    for(const auto* term:{L"快捷入口",L"壁纸快捷入口",L"快速入口",L"桌布快速入口",L"Quick access",L"Wallpaper shortcut",
                          L"自动隐藏",L"自動隱藏",L"auto hide"}) {
        navigation.Filter(term);
        Check(std::any_of(navigation.Visible().begin(),navigation.Visible().end(),[](const auto* item) {
            return item->page==remake::Page::MenuBar;
        }),"localized shortcut and auto-hide searches find the menu bar page");
    }
    // Verify auto-hide switch & display behavior group reset in MenuBarPage.
    {
        auto behavior = original;
        behavior.enabled = true;
        behavior.autoHide = false;
        behavior.hideFullscreen = false;
        behavior.reserveWorkArea = false;
        Check(controller.Apply(behavior), "setup display behavior fixture");
        page.Refresh("zh-CN");
        const auto autoHideRow = page.GuideTarget(bounds, {5, 0, 1});
        const auto reserveRowBefore = page.GuideTarget(bounds, {5, 2, 1});
        Check(autoHideRow.bottom > autoHideRow.top && reserveRowBefore.bottom > reserveRowBefore.top,
            "auto-hide and reserve-space switches are both visible when auto-hide is off");
        Check(page.Click(nullptr, bounds, bounds.right - 24, (autoHideRow.top + autoHideRow.bottom) / 2) &&
            controller.Preferences().autoHide && state->preferences.autoHide,
            "clicking the auto-hide switch enables auto-hide");
        const auto reserveRowHidden = page.GuideTarget(bounds, {5, 2, 1});
        Check(reserveRowHidden.bottom <= reserveRowHidden.top,
            "reserve-space switch hides while auto-hide owns top edge space");
        Check(page.Click(nullptr, bounds, bounds.right - 18, autoHideRow.top - 16) &&
            !controller.Preferences().autoHide && controller.Preferences().hideFullscreen &&
            controller.Preferences().reserveWorkArea,
            "display behavior group reset restores auto-hide, hideFullscreen and reserveWorkArea defaults");
    }
}
void RealPersistenceAndMigration() {
    namespace fs=std::filesystem;
    const auto root=fs::absolute(fs::current_path()/
        ("menu-bar-material-test-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())));
    Check(root.parent_path()==fs::current_path()&&fs::create_directory(root),
        "real storage fixture stays in one newly created directory below the test working directory");
    const auto path=(root/"menu-bar.json").u8string();
    platform::windows::LocalSettingsFileStore files;
    struct Cleanup {
        platform::windows::LocalSettingsFileStore& files;std::string path;fs::path root;
        ~Cleanup(){files.Remove(path+".tmp");files.Remove(path);std::error_code error;fs::remove(root,error);}
    } cleanup{files,path,root};
    Preferences saved{false,false,true,false,true,Material::Automatic};
    auto legacy=nlohmann::json::parse(menu_bar::Encode(saved));legacy["version"]=1;legacy["preferences"].erase("material");
    legacy["preferences"].erase("wallpaperShortcut"); legacy["preferences"].erase("widgetShortcut");
    legacy["preferences"].erase("autoHide");
    const auto original=legacy.dump();
    Check(files.Write(path,original),"write a real valid version-1 profile in the isolated directory");
    auto state=std::make_shared<State>();
    {
        MenuBarController controller(&files,Port(state));
        Check(controller.Initialize(nullptr,nullptr,path,{},false)&&controller.Preferences()==saved&&!controller.Running(),
            "real old profile loads with explicit saved-off and automatic material");
        std::string bytes;Check(files.Read(path,bytes)&&bytes==original,
            "initializing a migrated profile does not overwrite its old bytes");
        Check(controller.Preferences().wallpaperShortcut&&controller.SetWallpaperShortcut(false),
            "a legacy profile shows the shortcut until the user turns it off");
        saved.wallpaperShortcut=false;
        for(const auto material:{Material::Transparent,Material::Frosted,Material::Liquid,Material::Automatic}) {
            Check(controller.SetMaterial(material),"each material saves to the actual local file adapter");
            saved.material=material;
            Check(state->preferences==saved&&files.Read(path,bytes)&&nlohmann::json::parse(bytes)["version"]==5,
                "runtime and real version-5 file confirm the same complete profile");
            MenuBarController reopened(&files,Port(std::make_shared<State>()));
            Check(reopened.Initialize(nullptr,nullptr,path,{},false)&&reopened.Preferences()==saved&&!reopened.Running(),
                "a fresh controller reloads each real material selection and preserves saved-off");
        }
    }
    const auto malformed=R"({"version":2,"preferences":{"material":"future"}})";
    Check(files.Write(path,malformed),"write a protected malformed profile");
    MenuBarController blocked(&files,Port(std::make_shared<State>()));
    std::string bytes;
    Check(!blocked.Initialize(nullptr,nullptr,path,{},false)&&!blocked.SetMaterial(Material::Frosted)&&
        files.Read(path,bytes)&&bytes==malformed,"real malformed profile remains untouched");
}
}
int main(){try{ShellStartup();NewAndRestart();FailedTransactions();CorruptionAndConflict();FailedRollback();MaterialGroupReset();WallpaperShortcutGroup();RealPersistenceAndMigration();
std::cout<<"PASS: enabled defaults, three materials, wallpaper shortcut, real v1/v3 persistence, group reset and runtime/storage rollback\n";return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}}
