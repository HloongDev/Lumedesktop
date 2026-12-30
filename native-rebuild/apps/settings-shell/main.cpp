#include "apps/settings-shell/login_loopback.h"
#include "apps/settings-shell/membership_dialog.h"
#include "apps/settings-shell/membership_badge.h"
#include "apps/settings-shell/settings_notice.h"
#include "apps/settings-shell/about_info.h"
#include "apps/settings-shell/ui/settings_canvas.h"
#include "apps/settings-shell/ui/settings_rows.h"
#include "apps/settings-shell/ui/navigation.h"
#include "apps/settings-shell/ui/guided_tour.h"
#include "apps/settings-shell/ui/choice_menu.h"
#include "apps/settings-shell/ui/context_menu.h"
#include "platform/windows/control_center/status_strip.h"
#include "platform/windows/dock/dock_text.h"
#include "apps/settings-shell/island/island_page.h"
#include "apps/settings-shell/island/island_todos.h"
#include "apps/settings-shell/island/island_features_page.h"
#include "apps/shell/dynamic_island_session.h"
#include "apps/settings-shell/island/island_widgets_page.h"
#include "apps/settings-shell/dock/dock_page.h"
#include "apps/settings-shell/dock/dock_quick_editor.h"
#include "apps/settings-shell/stage_manager/stage_manager_page.h"
#include "apps/settings-shell/taskbar/taskbar_page.h"
#include "apps/settings-shell/menu_bar/menu_bar_page.h"
#include "apps/settings-shell/desktop_icons/desktop_icons_page.h"
#include "apps/settings-shell/mouse/mouse_appearance_page.h"
#include "apps/settings-shell/mouse/midnight_process.h"
#include "apps/settings-shell/material/material_page.h"
#include "apps/settings-shell/performance/performance_page.h"
#include "apps/settings-shell/todos/todo_page.h"
#include "apps/settings-shell/widgets/time_widget_controller.h"
#include "apps/settings-shell/widgets/time_widget_page.h"
#include "apps/settings-shell/widgets/desktop_widget_catalog_page.h"
#include "apps/settings-shell/widgets/desktop_widget_controller.h"
#include "apps/settings-shell/widgets/desktop_widget_page.h"
#include "apps/settings-shell/widgets/location_page.h"
#include "apps/settings-shell/widgets/widget_popover.h"
#include "apps/settings-shell/widgets/organizer_quick_editor.h"
#include "platform/windows/calendar/todo_sheet_window.h"
#include "apps/settings-shell/wallpaper/legacy_library.h"
#include "apps/settings-shell/wallpaper/wallpaper_page.h"
#include "apps/settings-shell/wallpaper/wallpaper_settings_page.h"
#include "apps/settings-shell/wallpaper/wallpaper_panel.h"
#include "apps/settings-shell/widgets/widget_gallery_panel.h"
#include "apps/settings-shell/wallpaper/wallpaper_window.h"
#include "apps/settings-shell/ui/window_corners.h"
#include "apps/settings-shell/ui/search_surface.h"
#include "apps/settings-shell/ui/inline_name_editor.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "apps/settings-shell/general_icons.h"
#include "apps/settings-shell/user_storage_page.h"
#include "apps/settings-shell/remake_updates.h"
#include "apps/settings-shell/upgrade_profile.h"
#include "apps/settings-shell/user_storage.h"
#include "apps/settings-shell/upgrade_startup.h"
#include "platform/windows/application_settings/application_settings_ports.h"
#include "apps/settings-shell/whats_new_popup.h"
#include "apps/settings-shell/resource.h"
#include "apps/settings-shell/settings_tray.h"
#include "platform/windows/application_settings/startup_task.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/shell_activation.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "apps/settings-shell/settings_text.h"
#include "apps/shell/application_settings_session.h"
#include "core/application_settings/json_codec.h"
#include "platform/windows/lume_resource.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwrite_2.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "apps/shell/account_session.h"
#include "core/account/security.h"
#include "core/organizer/organizer_model.h"

#ifdef _MSC_VER
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace {
using Microsoft::WRL::ComPtr;
using lume::ui::AccountAction;
using lume::remake::GeneralIcon;
using lume::remake::DrawGeneralIcon;
using lume::remake::SettingsTray;
using lume::remake::Page;
using lume::remake::NoticeKind;
using Tour = lume::remake::GuidedTour;
using Widget = lume::remake::DesktopWidgetComponent;
using lume::remake::Palette;
using lume::remake::MotionValue;
namespace labels = lume::remake::labels;
using labels::GeneralTitles;
using labels::LanguageCodes;
using labels::LanguageNames;

constexpr wchar_t WindowClassName[] = L"Lume.Remake.SettingsShell";
constexpr wchar_t WindowTitle[] = L"Lume";
constexpr wchar_t StartupName[] = L"Lume";
constexpr UINT LoginSocketMessage = WM_APP + 0x341;
constexpr UINT UpdateResultMessage = WM_APP + 0x342;
constexpr UINT ApplicationSettingsMessage = WM_APP + 0x343;
constexpr UINT IslandChangedMessage = WM_APP + 0x346;
constexpr UINT OpenPageMessage = WM_APP + 0x347;
constexpr UINT WallpaperChangedMessage = WM_APP + 0x348;
constexpr UINT WallpaperImageMessage = WM_APP + 0x349;
constexpr UINT DockChangedMessage = WM_APP + 0x34a;
constexpr UINT TaskbarChangedMessage = WM_APP + 0x34b;
constexpr UINT WidgetChangedMessage = WM_APP + 0x34c;
constexpr UINT OpenWidgetMessage = WM_APP + 0x34d;
constexpr UINT OpenLocationMessage = WM_APP + 0x34e;
constexpr UINT ShowIntroductionMessage = WM_APP + 0x34f;
constexpr UINT IslandMediaMessage = WM_APP + 0x350;
constexpr UINT WidgetMediaMessage = WM_APP + 0x351;
constexpr UINT FitMaximizedMessage = WM_APP + 0x353;
constexpr UINT QuotaNoticeMessage = WM_APP + 0x354;
constexpr UINT UpdateNoticeMessage = WM_APP + 0x355;
constexpr UINT MouseAppearanceMessage = WM_APP + 0x356;
constexpr UINT MemberFeatureMessage = WM_APP + 0x357;
constexpr UINT StageManagerChangedMessage = WM_APP + 0x358;
constexpr UINT_PTR AnimationTimer = 0x7462;
constexpr UINT_PTR MenuBarStartupTimer = 0x7468;
constexpr std::array<UINT,6> MenuBarStartupDelays{1000,2000,4000,8000,16000,32000};
static_assert([] {
    constexpr std::array<UINT_PTR, 9> timers{SettingsTray::Retry, AnimationTimer, MenuBarStartupTimer,
        lume::remake::WallpaperPlaylist::Timer,
        lume::remake::TodoPage::DayTimer, lume::remake::RemakeUpdates::NoticeTimer,
        lume::remake::RemakeUpdates::InstallTimer,
        lume::remake::DesktopWidgetController::MusicTimer, lume::remake::WallpaperPage::SettleTimer};
    for (std::size_t i = 0; i < timers.size(); ++i)
        for (std::size_t j = i + 1; j < timers.size(); ++j)
            if (timers[i] == timers[j]) return false;
    return true;
}(), "Settings window timer IDs must be unique");
constexpr wchar_t WindowMutex[] = L"Local\\Lume.Remake.Settings.v1";
constexpr float SidebarWidth = 231.0f;
constexpr float ToolbarHeight = 52.0f;
constexpr float DefaultWindowWidth = 740.0f;
constexpr float DefaultWindowHeight = 690.0f;
constexpr float SearchTop = 62.0f;
constexpr float SearchHeight = 28.0f;
constexpr UINT_PTR WallpaperSearchId = 2;
constexpr int WallpaperQueryLimit = 256;
constexpr float AccountTop = 96.0f;
constexpr float AccountHeight = 50.0f;
constexpr float SidebarRowHeight = 32.0f;
constexpr float ContentPadding = 20.0f;
constexpr float AccountCardTop = 225.0f;
constexpr float AccountRowHeight = 49.0f;
constexpr float AccountGap = 10.5f;
constexpr int MembershipRow = 2, LogoutRow = 3;
constexpr float LogoutTop = AccountCardTop + 3 * AccountRowHeight + AccountGap;

constexpr float GeneralTop = 64.5f;
constexpr float GeneralRowHeight = 44.f;
constexpr float GeneralHeroHeight = 124.f;
constexpr float GeneralGroupGap = 16.f;
constexpr float GeneralHeadingHeight = 25.f;
constexpr float GeneralRowsTop = GeneralTop + GeneralHeroHeight + 10.5f;
constexpr float GeneralOptionsHeadingTop = GeneralRowsTop + 3.0f * GeneralRowHeight + GeneralGroupGap;
constexpr float GeneralOptionsTop = GeneralOptionsHeadingTop + GeneralHeadingHeight;
constexpr float GeneralPreferenceRowHeight = GeneralRowHeight;
constexpr float GeneralDetailRowHeight = GeneralRowHeight;
constexpr float GeneralStartupTop = GeneralOptionsTop + GeneralPreferenceRowHeight;
constexpr float GeneralStartupHeight = GeneralPreferenceRowHeight;
constexpr float GeneralLocationTop = GeneralStartupTop + GeneralStartupHeight;
constexpr float GeneralOptionsBottom = GeneralLocationTop + GeneralPreferenceRowHeight;
constexpr float VersionsTop = GeneralTop + 25.0f;
constexpr float VersionRowHeight = 37.5f;
constexpr float UpdateStatusTop = VersionsTop + 2.f * VersionRowHeight;
constexpr float UpdateActionsTop = UpdateStatusTop + VersionRowHeight;
enum UpdateRow { CheckRow, NotifyRow, DownloadRow, CancelRow, InstallRow };
constexpr std::array<UpdateRow, 5> UpdateFocusOrder{DownloadRow, CancelRow, InstallRow, CheckRow, NotifyRow};
constexpr float AboutComputerIconSize = 62.0f;
constexpr float AboutDeviceCardHeight = AboutComputerIconSize + 32.0f;
constexpr float AboutRowHeight = 39.0f;
constexpr float AboutDeviceRowsTop = GeneralTop + AboutDeviceCardHeight + 10.5f;
constexpr float AboutSystemHeadingTop = AboutDeviceRowsTop + 4.0f * AboutRowHeight + 16.0f;
constexpr float AboutSystemRowsTop = AboutSystemHeadingTop + 25.0f;
constexpr std::array<GeneralIcon, 3> GeneralIcons{GeneralIcon::Computer, GeneralIcon::Update, GeneralIcon::Star};

struct AccountPageRow {
    AccountAction action;
    labels::Text title;
    wchar_t glyph;
    D2D1_COLOR_F iconColor;
};

constexpr labels::Text MembershipTitle{L"会员", L"會員", L"Membership"};
const std::array<AccountPageRow, 4> SignedInRows{{
    {AccountAction::UpdateName, labels::Name, L'\uE77B', D2D1::ColorF(0x8E8E93)},
    {AccountAction::ChooseAvatar, labels::Photo, L'\uEB9F', D2D1::ColorF(0x0A84FF)},
    {AccountAction::MembershipSnapshot, MembershipTitle, L'\uE734', D2D1::ColorF(0xB67817)},
    {AccountAction::Logout, labels::SignOut, L'\uE8AC', D2D1::ColorF(0x8E8E93)},
}};

lume::remake::UpgradeProfileResult upgradeProfile;
lume::remake::UserStorage userStorage;
std::filesystem::path privateSettings;
lume::platform::windows::LegacyProfileRoots legacyRoots;
bool upgradeProfileInitialized = false;
std::string startupUpgradeError;

std::string RemakeAccountStorageDirectory() {
    if (upgradeProfileInitialized)
        return lume::account::Utf8(upgradeProfile.selectedAccountRoot.wstring());
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) ||
        !localAppData) return {};
    const std::filesystem::path accountPath =
        std::filesystem::path(localAppData) / L"LumeRemake" / L"Account";
    CoTaskMemFree(localAppData);
    std::error_code error;
    std::filesystem::create_directories(accountPath, error);
    if (error) return {};
    return lume::account::Utf8(accountPath.wstring());
}

std::filesystem::path PrivateSettingsDirectory() {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &localAppData)) ||
        !localAppData) return {};
    const std::filesystem::path settingsPath =
        std::filesystem::path(localAppData) / L"LumeRemake" / L"Settings";
    CoTaskMemFree(localAppData);
    std::error_code error;
    std::filesystem::create_directories(settingsPath, error);
    if (error) return {};
    return settingsPath;
}

std::string RemakeSettingsPreferencesPath(const wchar_t* file) {
    return (userStorage.Directory(false) / file).u8string();
}

std::filesystem::path ExecutableDirectory() {
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size()) return {};
    executable.resize(length);
    return std::filesystem::path(executable).parent_path();
}

float DipToPixel(float value, UINT dpi) {
    return value * static_cast<float>(dpi) / 96.0f;
}

HRESULT ChangeStorageFolder(HWND owner, bool wallpaper, const std::filesystem::path& initial,
                            std::string_view language) {
    static constexpr labels::Text dataTitle{L"选择存放 Data 文件夹的位置", L"選擇存放 Data 資料夾的位置",
        L"Choose where to store the Data folder"};
    static constexpr labels::Text mediaTitle{L"选择存放 Wallpapers 文件夹的位置", L"選擇存放 Wallpapers 資料夾的位置",
        L"Choose where to store the Wallpapers folder"};
    ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) return hr;
    DWORD flags = 0;
    if (FAILED(hr = dialog->GetOptions(&flags))) return hr;
    if (FAILED(hr = dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
            FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT))) return hr;
    dialog->SetTitle((wallpaper ? mediaTitle : dataTitle).For(language));
    ComPtr<IShellItem> start;
    if (!initial.empty() && SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&start))))
        dialog->SetFolder(start.Get());
    if (FAILED(hr = dialog->Show(owner))) return hr;
    if (!IsWindow(owner)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    ComPtr<IShellItem> chosen;
    if (FAILED(hr = dialog->GetResult(&chosen))) return hr;
    PWSTR selected = nullptr;
    if (FAILED(hr = chosen->GetDisplayName(SIGDN_FILESYSPATH, &selected))) return hr;
    const std::filesystem::path parent(selected);
    CoTaskMemFree(selected);
    return userStorage.SetDirectory(wallpaper,parent) ? S_OK : E_FAIL;
}

int DipToPixelInt(float value, UINT dpi) {
    return static_cast<int>(std::lround(DipToPixel(value, dpi)));
}

class SettingsShell final {
public:
    SettingsShell(HINSTANCE instance, bool existingProfile) : instance_(instance), existingProfile_(existingProfile) {}
    ~SettingsShell() {
        if (applicationSettings_) {
            applicationSettings_->Shutdown();
            applicationSettings_->FlushPreferences();
            applicationSettings_->JoinShutdown();
        }
        if (accountSession_) accountSession_->Shutdown();
        if (searchFont_) DeleteObject(searchFont_);
        if (searchBrush_) DeleteObject(searchBrush_);
    }

    int Run(int showCommand, bool trayOnly) {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_LUME_APP));
        windowClass.hbrBackground = nullptr;
        windowClass.lpszClassName = WindowClassName;
        if (!RegisterClassExW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;

        RECT workArea{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        const UINT dpi = GetDpiForSystem();
        const float scale = static_cast<float>(dpi) / 96.0f;
        const float workHeightDip = static_cast<float>(workArea.bottom - workArea.top) / scale;
        const int width = static_cast<int>(DefaultWindowWidth * scale);
        const float heightDip = std::max(420.0f, std::min(DefaultWindowHeight, workHeightDip - 60.0f));
        const int height = static_cast<int>(heightDip * scale);
        const int left = workArea.left + (workArea.right - workArea.left - width) / 2;
        const int top = std::max(workArea.top,
            workArea.top + (workArea.bottom - workArea.top - height) / 2 - static_cast<int>(20.0f * scale));

        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW | WS_EX_LAYERED,
            WindowClassName,
            WindowTitle,
            WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX,
            left, top, width, height,
            nullptr, nullptr, instance_, this);
        if (!hwnd_) return 1;

        tray_.Attach(hwnd_);
        if (!trayOnly && showCommand != SW_HIDE) {
            OpenInitialPage();
            ShowWindow(hwnd_, SW_SHOWNORMAL);
            UpdateWindow(hwnd_);
        }
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        return static_cast<int>(message.wParam);
    }

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        SettingsShell* self = reinterpret_cast<SettingsShell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<SettingsShell*>(create->lpCreateParams);
            self->hwnd_ = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
        return self->HandleMessage(message, wParam, lParam);
    }

    void OpenInitialPage() {
        if (!initialPagePending_) return;
        initialPagePending_ = false;
        if (navigation_.Current()==Page::Account) SelectItem(Page::Wallpaper);
        // The first UpdateWindow can precede the normal message loop. Use
        // only results already posted by the account worker, without waiting.
        if (accountSession_) accountSession_->DrainReady();
    }

    void OpenSettings() {
        OpenInitialPage();
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        else if (!IsWindowVisible(hwnd_)) ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(GetLastActivePopup(hwnd_));
    }

    void QueueMaximizedFit() {
        // Wait for the shell to finish an AppBar change or a monitor move.
        // Recheck the state on dispatch: the user may already have restored.
        if (!maximizedFitPending_ && IsZoomed(hwnd_) && !IsIconic(hwnd_) && IsWindowVisible(hwnd_))
            maximizedFitPending_ = PostMessageW(hwnd_, FitMaximizedMessage, 0, 0) != FALSE;
    }

    void FitMaximizedWindow() {
        MONITORINFO info{sizeof(info)};
        RECT bounds{};
        if (!IsZoomed(hwnd_) || IsIconic(hwnd_) || !IsWindowVisible(hwnd_) ||
            !GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info) ||
            IsRectEmpty(&info.rcWork) || !GetWindowRect(hwnd_, &bounds) || EqualRect(&bounds, &info.rcWork)) return;
        const auto& work = info.rcWork;
        SetWindowPos(hwnd_, nullptr, work.left, work.top, work.right - work.left, work.bottom - work.top,
                     SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }

    bool SaveNewsVersion() {
        if (newsMarker_.empty()) return false;
        lume::platform::windows::LocalSettingsFileStore files;
        if (files.Exists(newsMarker_)) {
            std::string previous;
            if (!files.ReadBounded(newsMarker_, 43, previous)) return false;
            const auto comparison = lume::application_settings::CompareVersions(previous, lume::application_settings::CurrentVersion);
            if (!comparison || *comparison >= 0) return true;
        }
        const auto temporary = newsMarker_ + ".tmp";
        if (files.Write(temporary, lume::application_settings::CurrentVersion) && files.Rename(temporary, newsMarker_)) return true;
        files.Remove(temporary);
        return false;
    }

    void InitializeNews() {
        newsMarker_ = RemakeSettingsPreferencesPath(L"whats-new.version");
        if (newsMarker_.empty()) return;
        lume::platform::windows::LocalSettingsFileStore files;
        if (files.Exists(newsMarker_)) {
            std::string previous;
            if (files.ReadBounded(newsMarker_, 43, previous)) {
                const auto comparison = lume::application_settings::CompareVersions(previous, lume::application_settings::CurrentVersion);
                newsPending_ = comparison && *comparison < 0;
            }
            return;
        }
        newsPending_ = existingProfile_;
        if (!newsPending_) SaveNewsVersion();
    }

    void OpenNews() {
        if (!IsWindowVisible(hwnd_) || IsIconic(hwnd_) || !IsWindowEnabled(hwnd_) || newsOpen_) return;
        newsOpen_ = true;
        if (lume::remake::ShowWhatsNew(hwnd_, ui_, textRenderingLanguage_, updates_.installed,
                [this] { return SaveNewsVersion(); })) newsPending_ = false;
        newsOpen_ = false;
    }

    void QueueIntroduction() {
        if (!tour_.Active() && (tourPending_ || newsPending_) && IsWindowVisible(hwnd_) && !IsIconic(hwnd_))
            PostMessageW(hwnd_,ShowIntroductionMessage,0,0);
        QueueUpdateNotice();
    }

    void QueueUpdateNotice() {
        if (!updateNoticeQueued_ && updates_.DailyNoticePending() && !tour_.Active() && !newsOpen_ &&
            !noticeOpen_ && IsWindowEnabled(hwnd_) && GetForegroundWindow()==hwnd_)
            updateNoticeQueued_ = PostMessageW(hwnd_,UpdateNoticeMessage,0,0) != FALSE;
    }

    bool QueueQuotaNotice() {
        if (tour_.Active() || newsOpen_ || !IsWindowEnabled(hwnd_)) return false;
        if (quotaNoticeQueued_ || noticeOpen_) return true;
        const auto source = GetForegroundWindow();
        if (!source || (source != hwnd_ && source != wallpaperPanel_.Handle())) return false;
        quotaNoticeQueued_ = PostMessageW(hwnd_,QuotaNoticeMessage,reinterpret_cast<WPARAM>(source),accountVip_) != FALSE;
        return quotaNoticeQueued_;
    }

    void RequestMembership() {
        // Let the originating menu or input handler finish before entering a modal loop.
        if (!accountVip_ && !featureNoticeQueued_ && !noticeOpen_ && IsWindowEnabled(hwnd_))
            featureNoticeQueued_ = PostMessageW(hwnd_, MemberFeatureMessage, 0, 0) != FALSE;
    }

    void SyncMemberFeatures() {
        const auto request = [this] { RequestMembership(); };
        mouseAppearanceController_.SetMemberAccess(accountVip_);
        timeWidget_.SetMembership(accountVip_, request);
        desktopWidgets_.SetMembership(accountVip_, request);
        widgetGalleryPanel_.SetMembership(accountVip_, request);
        island_.SetMembership(accountVip_);
    }

    bool ConfirmNotice(NoticeKind kind, const RECT* anchor = nullptr) {
        if (noticeOpen_ || newsOpen_ || tour_.Active() || !IsWindowEnabled(hwnd_)) return false;
        noticeOpen_ = true;
        InvalidateRect(hwnd_,nullptr,FALSE);
        const bool accepted = lume::remake::ShowSettingsNotice(hwnd_,textRenderingLanguage_,kind,updates_.latest,anchor);
        noticeOpen_ = false;
        if (!IsWindow(hwnd_)) return false;
        InvalidateRect(hwnd_,nullptr,FALSE);
        return accepted;
    }

    void ShowNotice(NoticeKind kind, const RECT* anchor = nullptr) {
        const auto account = accountId_;
        if (!ConfirmNotice(kind,anchor)) return;
        if (kind == NoticeKind::Update) {
            OpenUpdateReminder();
            return;
        }
        // A session may have changed while the modal dialog was running.
        if (accountId_ != account || accountVip_) return;
        if (anchor) OpenSettings();
        if (accountSignedIn_) {
            if (CanAct()) ActivateAccountRow(MembershipRow);
            else SelectItem(Page::Account);
        } else {
            if (!searchText_.empty()) SetWindowTextW(searchEdit_,L"");
            SelectItem(Page::Account);
            if (accountStatus_ != "authorizing" && !accountBusy_) ActivateAccountRow(0);
        }
    }

    bool PreviewOnly() const {
        return tour_.Active() && tour_.Anchor().group > 0 &&
            ((tour_.Current()==Page::Island && !island_.Enabled()) ||
             (tour_.Current()==Page::Dock && !dock_.Enabled()));
    }

    bool TourSearch() const {
        return tour_.Active() && tour_.Current()==Page::Wallpaper &&
               tour_.Anchor().group==0 && tour_.Anchor().row==1;
    }

    void VisitTourStep() {
        if (wallpaperSearchEdit_ && GetFocus()==wallpaperSearchEdit_) SetFocus(hwnd_);
        const Page destination = tour_.Current();
        if (activePage_ && navigation_.Current() != destination) activePage_->SetGuidePreview(false);
        if (destination == Page::Guide) {
            if (navigation_.Visit(Page::Guide)) ShowPage();
        } else {
            SelectItem(destination);
            if (activePage_) activePage_->SetGuidePreview(destination == Page::MouseAppearance ||
                (tour_.Anchor().group > 0 && (destination == Page::Island || destination == Page::Dock)));
            if (destination == Page::Wallpaper) {
                const auto anchor = tour_.Anchor();
                wallpaperPage_.GuideTab(anchor.group == 1);
                if (!anchor.group && anchor.row == 2) {
                    pageScroll_=0;
                    wallpaperPage_.ViewportChanged();
                }
                if (wallpaperSearchEdit_) ShowWindow(wallpaperSearchEdit_,SW_HIDE);
            }
        }
        RefreshPage();
        tourScrollFrom_ = pageScroll_;
    }

    void StartTour(bool automatic = false) {
        if (newsOpen_ || !IsWindowEnabled(hwnd_) || !IsWindowVisible(hwnd_) || IsIconic(hwnd_)) return;
        tourPending_ = false;
        // First exposure to the new shell takes precedence over release notes.
        // Future releases still use the normal independent version check.
        if (newsPending_) {
            SaveNewsVersion();
            newsPending_ = false;
        }
        SetFocus(hwnd_);
        nameEditor_.Cancel();
        if (!searchText_.empty()) SetWindowTextW(searchEdit_,L"");
        sidebarScroll_ = 0;
        ClearUpdateInteraction();
        locationNotice_ = languagePopupOpen_ = false;
        focusedRow_ = -1;
        FinishPageTransition();
        tour_.Start(animationsEnabled_,automatic);
        ShowWindow(searchEdit_,SW_HIDE);
        VisitTourStep();
    }

    void EndTour(bool returnToLibrary = true) {
        tour_.End();
        if (activePage_) activePage_->SetGuidePreview(false);
        if (returnToLibrary && navigation_.Current()==Page::Guide) SelectItem(Page::Wallpaper);
        pageScroll_ = std::min(pageScroll_,MaxPageScroll());
        ShowWindow(searchEdit_,SW_SHOWNA);
        if (wallpaperSearchEdit_) ShowWindow(wallpaperSearchEdit_,SW_SHOWNA);
        InvalidateRect(hwnd_,nullptr,FALSE);
        QueueUpdateNotice();
    }

    void TourAction(Tour::Action action) {
        if (action == Tour::Action::None) {
            InvalidateRect(hwnd_,nullptr,FALSE);
            return;
        }
        tour_.Move(action,animationsEnabled_);
        if (tour_.Active()) VisitTourStep();
        else EndTour();
    }

    D2D1_RECT_F TourTarget() const {
        const auto b = Bounds();
        const auto anchor = tour_.Anchor();
        if (tour_.Current() == Page::General) {
            if (!anchor.row) return D2D1::RectF(b.left,GeneralRowsTop-b.scroll,b.right,
                GeneralRowsTop+3*GeneralRowHeight-b.scroll);
            const float tops[]{0,GeneralOptionsTop,GeneralStartupTop,GeneralLocationTop,MaterialEntryTop(),UserDataEntryTop()};
            const float top = tops[anchor.row]-b.scroll;
            return D2D1::RectF(b.left,top,b.right,top+(anchor.row >= 4 ? GeneralDetailRowHeight : GeneralPreferenceRowHeight));
        }
        if (!activePage_) return {};
        auto r = activePage_->GuideTarget(b,anchor);
        if (activePage_ == &wallpaperPage_) {
            const float limit = b.height - Tour::CardHeight(b.height) - 32.f;
            if (r.top < Tour::CardHeight(b.height)+32 && r.bottom > limit) r.bottom = limit;
            r.left += SidebarDip();
            r.right += SidebarDip();
        }
        return r;
    }

    void TourClick(float x,float y) {
        tour_.Pointer(x,y);
        const float sidebar = SidebarDip();
        if (x < sidebar) {
            auto item = SidebarItemAt(y);
            if (y>=AccountTop && y<AccountTop+AccountHeight) item=Page::Account;
            if (item == Page::Guide) StartTour();
            else if (item && tour_.Jump(*item,animationsEnabled_)) VisitTourStep();
            else if (item) SelectItem(*item);
            return;
        }
        const auto action = tour_.Hit(x,y);
        if (action != Tour::Action::Target) { TourAction(action); return; }
        // Only a real click in the highlighted control reaches the page.
        // Next/Back use navigation alone and never toggle a setting.
        if (PreviewOnly()) { TourAction(Tour::Action::Enable); return; }
        if (tour_.Current()==Page::General) {
            const int row = ContentRowAt(x,y);
            if (row==7) {
                tour_.Jump(Page::Materials,animationsEnabled_);
                VisitTourStep();
            } else if (row>=0) {
                if (row!=5) EndTour();
                ActivateContentRow(row);
            }
        } else if (activePage_) {
            if (TourSearch() && HitWallpaperSearch(x,y)) {
                ShowWindow(wallpaperSearchEdit_,SW_SHOWNA);
                SetFocus(wallpaperSearchEdit_);
                return;
            }
            const float localX=activePage_==&wallpaperPage_ ? x-sidebar : x;
            if (activePage_->Hit(Bounds(),localX,y)) activePage_->Click(hwnd_,Bounds(),localX,y);
            RefreshPage();
        }
    }

    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        wallpaperWindow_.OnMessage(hwnd_, message, wParam, lParam);
        if (tray_.taskbarCreated && message == tray_.taskbarCreated) {
            tray_.Attach(hwnd_);
            ScheduleMenuBarCheck(0);
            return 0;
        }
        switch (message) {
        case IslandMediaMessage:
            island_.UpdateMusic();
            return 0;
        case WidgetMediaMessage:
            desktopWidgets_.UpdateMusic();
            return 0;
        case ShowIntroductionMessage:
            if (tour_.Active() || !IsWindowVisible(hwnd_) || IsIconic(hwnd_)) return 0;
            if (tourPending_ && navigation_.Current()==Page::Wallpaper) StartTour(true);
            else if (newsPending_) OpenNews();
            QueueUpdateNotice();
            return 0;
        case MemberFeatureMessage:
            featureNoticeQueued_ = false;
            if (accountVip_ || noticeOpen_ || !IsWindowEnabled(hwnd_)) return 0;
            if (tour_.Active() && tour_.Current() == Page::MouseAppearance) EndTour();
            widgetGalleryPanel_.Close();
            if (GetForegroundWindow() != hwnd_) OpenSettings();
            if (!accountVip_)
                ShowNotice(accountSignedIn_ ? NoticeKind::MemberFeature : NoticeKind::GuestFeature);
            return 0;
        case QuotaNoticeMessage: {
            if (!quotaNoticeQueued_) return 0;
            quotaNoticeQueued_=false;
            const auto source=reinterpret_cast<HWND>(wParam);
            if (GetForegroundWindow()!=source || accountVip_ != (lParam != 0)) return 0;
            RECT anchor{};
            if (source!=hwnd_) {
                if (source!=wallpaperPanel_.Handle() || !GetWindowRect(source,&anchor)) return 0;
                // The panel dismisses on deactivation. It cannot own a modal window.
                wallpaperPanel_.Close();
            }
            const auto position = source==hwnd_ ? nullptr : &anchor;
            if (accountVip_) ConfirmNotice(NoticeKind::VipQuota, position);
            else ShowNotice(accountSignedIn_ ? NoticeKind::MemberQuota : NoticeKind::GuestQuota, position);
            return 0;
        }
        case UpdateNoticeMessage:
            updateNoticeQueued_=false;
            if (IsWindowEnabled(hwnd_) && GetForegroundWindow()==hwnd_ && !newsOpen_ &&
                !tour_.Active() && !noticeOpen_ && updates_.TakeDailyNotice() && navigation_.Current()!=Page::Updates)
                ShowNotice(NoticeKind::Update);
            return 0;
        case SettingsTray::Open:
            OpenSettings();
            return 0;
        case SettingsTray::Notify:
            if (IsWindowEnabled(hwnd_))
                tray_.HandleEvent(hwnd_, lParam, Tr(labels::TrayOpen), Tr(labels::TrayQuit));
            else OpenSettings();
            return 0;
        case WM_TIMECHANGE:
            if (todoPage_.Visible()) {
                todoPage_.RefreshClock();
                RefreshPage();
            }
            break;
        case WM_TIMER:
            if (wParam == MenuBarStartupTimer) {
                KillTimer(hwnd_, MenuBarStartupTimer);
                menuBar_.CheckStartup();
                ScheduleMenuBarCheck(menuBarCheck_+1);
                return 0;
            }
            if (wParam == lume::remake::RemakeUpdates::NoticeTimer) {
                updates_.OnNoticeTimer();
                if (navigation_.Current() == Page::Updates) InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == lume::remake::RemakeUpdates::InstallTimer) {
                updates_.OnInstallTimer();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == lume::remake::TodoPage::DayTimer) {
                if (todoPage_.Visible()) {
                    todoPage_.RefreshClock();
                    RefreshPage();
                }
                return 0;
            }
            if (wParam == lume::remake::DesktopWidgetController::MusicTimer) {
                desktopWidgets_.UpdateMusic();
                return 0;
            }
            if (wParam == lume::remake::WallpaperPlaylist::Timer) {
                wallpaperPlaylist_.Tick();
                return 0;
            }
            if (wParam == lume::remake::WallpaperPage::SettleTimer) {
                wallpaperPage_.Settled();
                return 0;
            }
            if (wParam == AnimationTimer) {
                wallpaperWindow_.Tick(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == SettingsTray::Retry) {
                tray_.Attach(hwnd_);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (tour_.Active()) EndTour();
            nameEditor_.Cancel();
            membership_.Reset();
            locationNotice_ = false;
            if (activePage_) activePage_->Cancel(hwnd_);
            if (tray_.Available()) {
                languagePopupOpen_ = false;
                ShowWindow(hwnd_, SW_HIDE);
                UpdateAnimationTimer();
            } else DestroyWindow(hwnd_);
            return 0;
        case WM_ENDSESSION:
            if (wParam) DestroyWindow(hwnd_);
            return 0;
        case WM_CREATE:
            return Initialize() ? 0 : -1;
        case WM_NCCALCSIZE:
            return 0;
        case WM_GETMINMAXINFO: {
            auto* limits = reinterpret_cast<MINMAXINFO*>(lParam);
            const UINT dpi = GetDpiForWindow(hwnd_);
            limits->ptMinTrackSize.x = DipToPixelInt(680.0f, dpi);
            limits->ptMinTrackSize.y = DipToPixelInt(420.0f, dpi);
            // WM_NCCALCSIZE makes the whole frame client content. Windows'
            // default maximized overhang would put our buttons under an AppBar.
            MONITORINFO info{sizeof(info)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info) && !IsRectEmpty(&info.rcWork)) {
                const auto& work = info.rcWork;
                limits->ptMaxPosition = {work.left - info.rcMonitor.left, work.top - info.rcMonitor.top};
                limits->ptMaxSize = {work.right - work.left, work.bottom - work.top};
                limits->ptMinTrackSize.x = std::min(limits->ptMinTrackSize.x, limits->ptMaxSize.x);
                limits->ptMinTrackSize.y = std::min(limits->ptMinTrackSize.y, limits->ptMaxSize.y);
            }
            return 0;
        }
        case FitMaximizedMessage:
            FitMaximizedWindow();
            maximizedFitPending_ = false;
            return 0;
        case WM_NCHITTEST:
            return HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        case WM_NCLBUTTONDBLCLK:
            // The toolbar is a drag handle, but double-clicking it must not zoom.
            if (wParam == HTCAPTION) return 0;
            break;
        case WM_WINDOWPOSCHANGED: {
            const auto flags = reinterpret_cast<const WINDOWPOS*>(lParam)->flags;
            if ((flags & SWP_SHOWWINDOW) || !(flags & SWP_NOMOVE)) QueueMaximizedFit();
            if (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)) {
                const bool shown = IsWindowVisible(hwnd_) != FALSE;
                updates_.SetNoticeSchedule(island_.UpdateNoticesEnabled());
                SyncWallpaperVisibility(shown && !IsIconic(hwnd_));
                SyncTodoVisibility(shown && !IsIconic(hwnd_));
                SyncIslandFeatures(shown && !IsIconic(hwnd_));
                if (layered_ && searchEdit_) searchSurface_.OnMessage(searchEdit_, WM_SHOWWINDOW, shown);
                // Windows may reuse a layered window's previous frame on show.
                if (shown) InvalidateRect(hwnd_, nullptr, FALSE);
                else ResetRenderTarget();
                if (shown) QueueIntroduction();
                PostMessageW(hwnd_, DockChangedMessage, 0, 0);
            }
            break;
        }
        case WM_SIZE:
            updates_.SetNoticeSchedule(island_.UpdateNoticesEnabled());
            if (wParam != SIZE_MINIMIZED) QueueIntroduction();
            if (wallpaperWindow_.Applying()) {
                UpdateSearchMetrics();
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (activePage_) activePage_->Cancel(hwnd_);
            FinishPageTransition();
            SyncWallpaperVisibility(wParam != SIZE_MINIMIZED && IsWindowVisible(hwnd_));
            SyncTodoVisibility(wParam != SIZE_MINIMIZED && IsWindowVisible(hwnd_));
            SyncIslandFeatures(wParam != SIZE_MINIMIZED && IsWindowVisible(hwnd_));
            if (wParam == SIZE_MINIMIZED) {
                ResetRenderTarget();
                return 0;
            }
            if (activePage_ == &wallpaperPage_) wallpaperPage_.ViewportChanged();
            UpdateSearchMetrics();
            pageScroll_ = std::min(pageScroll_, MaxPageScroll());
            nameEditor_.Layout(Bounds(), searchFont_, searchLineHeight_);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            RECT bounds = *reinterpret_cast<const RECT*>(lParam);
            MONITORINFO info{sizeof(info)};
            if (IsZoomed(hwnd_) && !IsIconic(hwnd_) &&
                GetMonitorInfoW(MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST), &info) && !IsRectEmpty(&info.rcWork))
                bounds = info.rcWork;
            SetWindowPos(hwnd_, nullptr, bounds.left, bounds.top,
                bounds.right - bounds.left, bounds.bottom - bounds.top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            ResetRenderTarget();
            UpdateSearchMetrics();
            return 0;
        }
        case WM_ACTIVATE:
            active_ = LOWORD(wParam) != WA_INACTIVE;
            if (active_) QueueUpdateNotice();
            if (!active_ && activePage_) activePage_->Cancel(hwnd_);
            if (active_) startupDisabled_ = lume::platform::windows::RunEntryDisabledByUser(StartupName);
            PostMessageW(hwnd_, DockChangedMessage, 0, 0);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETWORKAREA) QueueMaximizedFit();
            RefreshMotionPreference();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (nameEditor_.Handle() && HIWORD(wParam) == EN_SETFOCUS &&
                (reinterpret_cast<HWND>(lParam) == searchEdit_ || reinterpret_cast<HWND>(lParam) == wallpaperSearchEdit_))
                nameEditor_.Cancel();
            if (!lParam && LOWORD(wParam) == SettingsTray::OpenCommand) {
                OpenSettings();
                return 0;
            }
            if (!lParam && LOWORD(wParam) == SettingsTray::ExitCommand) {
                DestroyWindow(hwnd_);
                return 0;
            }
            if (wallpaperSearchEdit_ && reinterpret_cast<HWND>(lParam) == wallpaperSearchEdit_) {
                const auto event = HIWORD(wParam);
                if (event == EN_CHANGE) {
                    wchar_t query[WallpaperQueryLimit + 1]{};
                    GetWindowTextW(wallpaperSearchEdit_, query, static_cast<int>(std::size(query)));
                    if (wallpaperPage_.Query() != query) {
                        wallpaperPage_.SetQuery(query);
                        RefreshPage();
                    }
                } else if (event == EN_SETFOCUS || event == EN_KILLFOCUS) {
                    wallpaperPage_.SetSearchFocused(event == EN_SETFOCUS);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            }
            if (reinterpret_cast<HWND>(lParam) == searchEdit_ && HIWORD(wParam) == EN_CHANGE) {
                wchar_t query[128]{};
                GetWindowTextW(searchEdit_, query, static_cast<int>(std::size(query)));
                searchText_ = query;
                sidebarScroll_ = 0.0f;
                navigation_.Filter(searchText_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (reinterpret_cast<HWND>(lParam) == searchEdit_ &&
                (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS)) {
                searchFocused_ = HIWORD(wParam) == EN_SETFOCUS;
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            break;
        case LoginSocketMessage:
            login_.Handle(wParam, lParam, [this](std::wstring_view uri) {
                if (!accountSession_ || accountStatus_ != "authorizing") return false;
                const bool accepted = accountSession_->HandleCallback(uri);
                if (accepted) {
                    OpenSettings();
                    SelectItem(Page::Account);
                }
                return accepted;
            });
            if (accountStatus_ != "authorizing") login_.Stop();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case UpdateResultMessage: {
            const bool finishedCheck = updates_.Finish();
            if (finishedCheck) QueueUpdateNotice();
            if (!updates_.ShowReminder()) ClearUpdateInteraction();
            if (finishedCheck && updates_.Available() && island_.UpdateNoticesEnabled()) {
                updates_.PresentNotice(RemakeSettingsPreferencesPath(L"update-notices.json"),
                    [this](const std::string& version) { return island_.ShowUpdateNotice(version); });
            }
            if (navigation_.Current() == Page::Updates && !UpdateEnabled(focusedRow_)) focusedRow_ = -1;
            if (finishedCheck || navigation_.Current() == Page::Updates || ShowUpdateReminder())
                InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case OpenPageMessage:
            SelectItem(wParam == 7 ? Page::StageManager : wParam == 6 ? Page::Todos : wParam == 5 ? Page::DesktopWidgets : wParam == 4 ? Page::General : wParam == 3 && island_.Enabled() ? Page::IslandFeatures :
                wParam == 2 ? Page::Dock : wParam == 1 ? Page::Updates : Page::Island);
            OpenSettings();
            return 0;
        case OpenLocationMessage:
            SelectItem(Page::Location);
            OpenSettings();
            return 0;
        case OpenWidgetMessage:
            if (wParam <= static_cast<WPARAM>(Widget::Organizer)) {
                SelectItem(PageForWidget(static_cast<Widget>(wParam)));
                OpenSettings();
            }
            return 0;
        case WidgetChangedMessage:
            RefreshDesktopLevelWatcher();
            if (static_cast<Widget>(wParam) == Widget::TodayTodo) {
                islandTodos_.Changed();
                island_.RefreshTodos();
            }
            if(static_cast<Widget>(wParam)==Widget::Time) {
                desktopWidgets_.SetClockWeatherActive(timeWidget_.NeedsWeather());
                RefreshClockWeather();
            }
            if (static_cast<Widget>(wParam) == Widget::Weather) {
                RefreshClockWeather();
                if (!desktopWidgets_.WeatherCity().empty()) locationNotice_ = false;
                if (island_.NeedsWeather()) island_.SetWeather(desktopWidgets_.IslandWeather(),desktopWidgets_.IslandWeatherObservedAt());
                if (activePage_ == &islandWidgetsPage_ || navigation_.Current() == Page::General)
                    InvalidateRect(hwnd_, nullptr, FALSE);
            }
            if (activePage_ && (navigation_.Current() == Page::DesktopWidgets ||
                (todoPage_.Visible() && static_cast<Widget>(wParam) == Widget::TodayTodo) ||
                WidgetForPage(navigation_.Current()) == static_cast<Widget>(wParam))) {
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
            return 0;
        case DockChangedMessage:
            dock_.Refresh();
            RefreshDesktopLevelWatcher();
            if (activePage_ == &dockPage_) {
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
            return 0;
        case MouseAppearanceMessage: {
            mouseAppearanceController_.PumpDownload();
            if (activePage_ == &mouseAppearancePage_) {
                activePage_->Refresh(textRenderingLanguage_);
                activePage_->SetError(mouseAppearanceController_.LastError() !=
                    lume::remake::mouse::Error::None);
                RefreshPage();
            }
            return 0;
        }
        case TaskbarChangedMessage:
            taskbar_.Refresh();
            if (activePage_ == &taskbarPage_) {
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
            return 0;
        case StageManagerChangedMessage:
            if (activePage_ == &stageManagerPage_) {
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
            return 0;
        case WallpaperChangedMessage:
            wallpaperPlaylist_.DataChanged();
            wallpaper_.ReleaseIdle();
            wallpaperPanel_.DataChanged();
            if (activePage_ == &wallpaperSettingsPage_ && IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
                wallpaperSettingsPage_.DataChanged();
                RefreshPage();
            }
            if ((activePage_ == &wallpaperPage_ || wallpaperPage_.Parked()) && IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
                wallpaper_.PumpLikes();
                wallpaperPage_.DataChanged();
                if (activePage_==&wallpaperPage_) RefreshPage();
            }
            return 0;
        case WallpaperImageMessage:
            if ((activePage_ == &wallpaperPage_ || activePage_ == &wallpaperSettingsPage_) &&
                IsWindowVisible(hwnd_) && !IsIconic(hwnd_))
                InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_DISPLAYCHANGE:
        case IslandChangedMessage:
            updates_.SetNoticeSchedule(island_.UpdateNoticesEnabled());
            desktopWidgets_.SetIslandWeatherActive(island_.NeedsWeather());
            if (message == WM_DISPLAYCHANGE) {
                QueueMaximizedFit();
                PostMessageW(hwnd_, DockChangedMessage, 0, 0);
            }
            if (message == WM_DISPLAYCHANGE || !island_.Enabled()) island_.RefreshScreens();
            if (!island_.Enabled()) {
                const auto previous = navigation_.Current();
                navigation_.RemoveChild(Page::IslandWidgets);
                navigation_.RemoveChild(Page::IslandFeatures);
                if (previous != navigation_.Current()) ShowPage(-1);
            }
            if (Section(navigation_.Current()) == Page::Island && activePage_) {
                if (!island_.Enabled()) activePage_->Cancel(hwnd_);
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
            return 0;
        case ApplicationSettingsMessage:
            RefreshApplicationSettings();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == searchEdit_ ||
                (nameEditor_.Handle() && reinterpret_cast<HWND>(lParam) == nameEditor_.Handle()) ||
                (wallpaperSearchEdit_ && reinterpret_cast<HWND>(lParam) == wallpaperSearchEdit_)) {
                const bool sidebar = reinterpret_cast<HWND>(lParam) == searchEdit_;
                SetTextColor(reinterpret_cast<HDC>(wParam), RGB(36, 36, 40));
                SetBkColor(reinterpret_cast<HDC>(wParam), sidebar ? RGB(226, 225, 228) : RGB(255, 255, 255));
                SetBkMode(reinterpret_cast<HDC>(wParam), OPAQUE);
                return sidebar ? reinterpret_cast<LRESULT>(searchBrush_) :
                    reinterpret_cast<LRESULT>(GetStockObject(WHITE_BRUSH));
            }
            break;
        case WM_MOUSEWHEEL:
            if (tour_.Active()) return 0;
            if (nameEditor_.Handle() || (activePage_ && activePage_->Dragging())) return 0;
            FinishPageTransition();
            ScrollAtCursor(GET_WHEEL_DELTA_WPARAM(wParam), {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            return 0;
        case WM_CANCELMODE:
        case WM_CAPTURECHANGED:
            if (activePage_ && activePage_->Dragging()) {
                activePage_->Cancel(hwnd_);
                RefreshPage();
            }
            break;
        case WM_MOUSELEAVE:
            if (tour_.Active() && tour_.Hover(-1,-1)) InvalidateRect(hwnd_,nullptr,FALSE);
            SetHover(windowButtonHover_, false);
            SetHover(updateHover_, false);
            if (activePage_ == &todoPage_ && todoPage_.Hover(Bounds(), -1, -1))
                InvalidateRect(hwnd_, nullptr, FALSE);
            if (activePage_ == &wallpaperPage_ && wallpaperPage_.Hover(Bounds(), -1, -1))
                InvalidateRect(hwnd_, nullptr, FALSE);
            if (activePage_ == &wallpaperSettingsPage_ && wallpaperSettingsPage_.Hover(Bounds(), -1, -1))
                InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case WM_MOUSEMOVE:
            if (tour_.Active() && !(activePage_ && activePage_->Dragging())) {
                if (tour_.Hover(GET_X_LPARAM(lParam)*96.f/Dpi(),GET_Y_LPARAM(lParam)*96.f/Dpi())) {
                    TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd_,0};
                    TrackMouseEvent(&track);
                    InvalidateRect(hwnd_,nullptr,FALSE);
                }
                return 0;
            }
            if (activePage_!=&wallpaperPage_ && !wallpaperPage_.Parked() &&
                GET_X_LPARAM(lParam)>=0 && GET_X_LPARAM(lParam)<DipToPixelInt(SidebarDip(),Dpi()) &&
                SidebarItemAt(GET_Y_LPARAM(lParam)*96.f/Dpi())==Page::Wallpaper)
                WarmWallpaper();
            SetHover(updateHover_, HitUpdateReminder(GET_X_LPARAM(lParam)*96.f/Dpi(), GET_Y_LPARAM(lParam)*96.f/Dpi()));
            SetHover(windowButtonHover_, GET_X_LPARAM(lParam) >= DipToPixelInt(16, Dpi()) &&
                GET_X_LPARAM(lParam) <= DipToPixelInt(84, Dpi()) &&
                GET_Y_LPARAM(lParam) >= DipToPixelInt(14, Dpi()) && GET_Y_LPARAM(lParam) <= DipToPixelInt(34, Dpi()));
            if (activePage_ == &wallpaperSettingsPage_ && !activePage_->Dragging()) {
                const float unit = 96.f / Dpi();
                if (wallpaperSettingsPage_.Hover(Bounds(), GET_X_LPARAM(lParam) * unit, GET_Y_LPARAM(lParam) * unit)) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&track);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            }
            if (activePage_ == &todoPage_) {
                const float unit = 96.f / Dpi();
                if (todoPage_.Hover(Bounds(), GET_X_LPARAM(lParam) * unit, GET_Y_LPARAM(lParam) * unit)) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&track);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            }
            if (activePage_ == &wallpaperPage_) {
                const float unit = 96.f / Dpi();
                if (wallpaperPage_.Hover(Bounds(), GET_X_LPARAM(lParam) * unit - SidebarDip(), GET_Y_LPARAM(lParam) * unit)) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
                    TrackMouseEvent(&track);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return 0;
            }
            [[fallthrough]];
        case WM_LBUTTONUP:
            if (activePage_ && activePage_->Dragging()) {
                const float factor = 96.f / Dpi();
                activePage_->Drag(hwnd_, Bounds(), GET_X_LPARAM(lParam) * factor,
                    GET_Y_LPARAM(lParam) * factor, message == WM_LBUTTONUP);
                RefreshPage();
                return 0;
            }
            break;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(hwnd_, &point);
                const float factor = 96.0f / Dpi();
                if (tour_.Active()) {
                    const float x=point.x*factor, y=point.y*factor;
                    const bool hand = tour_.Hit(x,y)!=Tour::Action::None || (x<SidebarDip() &&
                        (SidebarItemAt(y) || (y>=AccountTop && y<AccountTop+AccountHeight)));
                    SetCursor(LoadCursorW(nullptr,hand ? IDC_HAND : IDC_ARROW));
                    return TRUE;
                }
                if (HitUpdateReminder(point.x * factor, point.y * factor) ||
                    HitLocationNotice(point.x * factor, point.y * factor)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
                if (HitWallpaperSearch(point.x * factor, point.y * factor)) {
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
                const float pageX = point.x * factor - (activePage_ == &wallpaperPage_ ? SidebarDip() : 0.f);
                if ((activePage_ && activePage_->Hit(Bounds(), pageX, point.y * factor)) ||
                    ContentRowAt(point.x * factor, point.y * factor) >= 0) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            break;
        case WM_LBUTTONDOWN:
            OnClick(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_LBUTTONDBLCLK:
            // The first click may already have changed Login into Cancel Login.
            return 0;
        case WM_SYSKEYDOWN:
            if (activePage_ == &dockPage_ && dockPage_.Capturing()) {
                HandleContentKey(wParam);
                return 0;
            }
            break;
        case WM_KILLFOCUS:
            if (activePage_ == &wallpaperSettingsPage_) {
                wallpaperSettingsPage_.CommitInterval();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            if (updateFocused_) {
                updateFocused_ = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            break;
        case WM_KEYDOWN:
            if (updateFocused_) {
                updateFocused_ = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
                if (wParam == VK_RETURN || wParam == VK_SPACE) {
                    if (ShowUpdateReminder()) OpenUpdateReminder();
                    return 0;
                }
                if (wParam == VK_TAB || wParam == VK_ESCAPE) {
                    SetFocus(searchEdit_);
                    return 0;
                }
            }
            if (tour_.Active()) {
                if (!(lParam & (1 << 30))) TourAction(tour_.Key(wParam,GetKeyState(VK_SHIFT)<0));
                return 0;
            }
            if (locationNotice_ && (wParam == VK_ESCAPE || wParam == VK_RETURN)) {
                locationNotice_ = false;
                if (wParam == VK_RETURN) SelectItem(Page::Location);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (activePage_ == &dockPage_ && dockPage_.Capturing()) {
                HandleContentKey(wParam);
                return 0;
            }
            if (SearchShortcut(wParam)) {
                FocusSearch();
                return 0;
            }
            if (!(lParam & (1 << 30)) && HandleContentKey(wParam)) return 0;
            if (wParam == VK_ESCAPE && !searchText_.empty()) {
                SetWindowTextW(searchEdit_, L"");
                SetFocus(searchEdit_);
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(hwnd_, &paint);
            if (IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) Paint();
            EndPaint(hwnd_, &paint);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_DESTROY:
            mouseAppearanceController_.Shutdown();
            wallpaperPlaylist_.Shutdown();
            nameEditor_.Cancel();
            membership_.Reset();
            todoPage_.Hide();
            KillTimer(hwnd_, AnimationTimer);
            KillTimer(hwnd_, MenuBarStartupTimer);
            ReleaseWallpaperSearch();
            if (activePage_) activePage_->Leave(hwnd_);
            if (applicationSettings_) {
                applicationSettings_->Shutdown();
                applicationSettings_->FlushPreferences();
            }
            wallpaperPanel_.Close();
            widgetGalleryPanel_.Close();
            menuBar_.SetWallpaperHandler({});
            menuBar_.SetWidgetHandler({});
            menuBar_.SetLaunchpadHandler({}, {});
            menuBar_.Shutdown();
            dock_.Shutdown();
            desktopIcons_.Shutdown();
            lume::platform::windows::control_center::StatusStrip::SetMenu(nullptr);
            lume::remake::CancelContextMenus();
            lume::remake::UninstallWidgetPopover();
            island_.Shutdown();
            islandTodos_.Detach();
            desktopWidgets_.Shutdown();
            timeWidget_.Shutdown();
            if (desktopLevelWatcherStarted_) {
                desktopLevelWatcher_.Stop();
                desktopLevelWatcherStarted_ = false;
            }
            stageManager_.Shutdown();
            taskbar_.Shutdown();
            wallpaper_.Shutdown();
            tray_.Remove(hwnd_);
            updates_.Shutdown();
            login_.Stop();
            if (accountSession_) accountSession_->Shutdown();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd_, message, wParam, lParam);
    }

    bool Initialize() {
        mouseAppearancePage_.SetMemberRequiredCallback([this] { RequestMembership(); });
        SyncMemberFeatures();
        mouseAppearanceController_.SetChangedCallback(
            [window = hwnd_] { PostMessageW(window, MouseAppearanceMessage, 0, 0); });
        mouseAppearanceController_.ReapplySavedSize();
        mouseAppearanceController_.AttachMidnight(midnight_, &deskPet_);
        RefreshMotionPreference();
        tour_.Initialize(RemakeSettingsPreferencesPath(L"guided-tour-v1.seen"));
        tourPending_ = tour_.Pending();
        InitializeNews();
        InitializeApplicationSettings();
        if (!ui_.Initialize(textRenderingLanguage_)) return false;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(wicFactory_.GetAddressOf())))) return false;

        searchBrush_ = CreateSolidBrush(RGB(226, 225, 228));
        searchEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_NOHIDESEL,
            0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(1), instance_, nullptr);
        if (!searchEdit_ || !searchBrush_) return false;
        SetWindowSubclass(searchEdit_, SearchSubclass, 1, reinterpret_cast<DWORD_PTR>(this));
        UpdateSearchLanguage();
        UpdateSearchMetrics();

        // Let account verification overlap desktop and wallpaper startup.
        InitializeAccount();
        updates_.Initialize(hwnd_, UpdateResultMessage, {}, {}, lume::application_settings::CurrentVersion, {},
            applicationSettings_ && applicationSettingsPreferences_.updateReminders);
        materialSettings_.Initialize(RemakeSettingsPreferencesPath(L"materials.json"));
        InitializeDesktopAppearance();
        InitializeWidgets();
        const bool restored = upgradeProfile.CanRestore(L"dynamic-island.json") &&
            upgradeProfile.CanRestore(L"dynamic-island-display.json") &&
            island_.Initialize(instance_, RemakeSettingsPreferencesPath(L"dynamic-island.json"),
            [window = hwnd_] { PostMessageW(window, IslandChangedMessage, 0, 0); },
            [window = hwnd_] { PostMessageW(window, OpenPageMessage, 0, 0); }, textRenderingLanguage_ == "en",
            [window = hwnd_] { PostMessageW(window, OpenPageMessage, 1, 0); },
            [window = hwnd_] { PostMessageW(window, OpenPageMessage, 3, 0); },
            islandTodos_.Source([window = hwnd_] { PostMessageW(window, OpenPageMessage, 6, 0); }));
        islandPage_.SetError(!restored);
        island_.WatchMusic(hwnd_, IslandMediaMessage);
        updates_.SetNoticeSchedule(island_.UpdateNoticesEnabled());
        island_.SetWeatherRequestHandler([this] { RequestLocation(); });
        island_.SetOpenWeatherSettingsHandler([window = hwnd_] { PostMessageW(window, OpenLocationMessage, 0, 0); });
        desktopWidgets_.SetIslandWeatherActive(island_.NeedsWeather());
        if (island_.NeedsWeather()) island_.SetWeather(desktopWidgets_.IslandWeather(),desktopWidgets_.IslandWeatherObservedAt());
        const auto wallpaperRoot = userStorage.Directory(true).u8string();
        const lume::remake::LegacyWallpaperPaths legacyWallpapers{
            std::filesystem::u8path(legacyRoots.settings), ExecutableDirectory(),
            std::filesystem::u8path(legacyRoots.localData), legacyRoots.settings.empty(),
            privateSettings / L"Wallpapers" / L"frames", std::filesystem::u8path(legacyRoots.previousProgram)};
        if (!wallpaperRoot.empty()) wallpaperPage_.SetCacheDirectory(wallpaperRoot + "/covers");
        wallpaperPanel_.Configure(wallpaperRoot.empty() ? "" : wallpaperRoot + "/covers", &ui_);
        wallpaper_.Initialize(instance_, hwnd_, wallpaperRoot,
            [this] { return accountSession_.get(); },
            [window = hwnd_] { PostMessageW(window, WallpaperChangedMessage, 0, 0); },
            applicationSettingsPreferences_.performanceSettings, legacyWallpapers);
        // A nested startup message loop may already have delivered a verified
        // identity. Initialize resets the wallpaper controller's likes owner.
        if (accountSession_ && accountSession_->SignedIn()) UpdateAccountState(accountSession_->State());
        wallpaper_.SetQuotaHandler([this] { return QueueQuotaNotice(); });
        wallpaperPlaylist_.Initialize(hwnd_, wallpaperRoot);
        wallpaperSettingsPage_.Configure(hwnd_, WallpaperImageMessage, wallpaperRoot.empty() ? "" : wallpaperRoot + "/covers");
        // Restore can apply the saved policy from the settings worker.
        // The wallpaper controller must already own the correct profile.
        if (applicationSettings_) applicationSettings_->Restore();
        return true;
    }

    void ScheduleMenuBarCheck(std::size_t step) {
        menuBarCheck_=step;
        if (step<MenuBarStartupDelays.size() && menuBar_.Enabled())
            SetTimer(hwnd_,MenuBarStartupTimer,MenuBarStartupDelays[step],nullptr);
    }

    void InitializeDesktopAppearance() {
        using StatusStrip = lume::platform::windows::control_center::StatusStrip;
        StatusStrip::SetMenu(
            [](HWND owner, POINT at, const std::vector<LumeWidgetMenu::Entry>& entries, StatusStrip::MenuKind kind) {
                using Appearance = lume::remake::ContextMenuAppearance;
                return lume::remake::TrackContextMenu(owner, at, entries,
                    lume::platform::windows::dock_ui::Language(), nullptr, true, false,
                    kind == StatusStrip::MenuKind::Start ? Appearance::StartMenu : Appearance::DesktopStatus);
            });
        if (upgradeProfile.CanRestore(L"desktop-icons.json"))
            desktopIcons_.Restore(lume::remake::DesktopIconsPage::DefaultEnabled);
        lume::platform::windows::TaskbarPaths paths;
        paths.stateFile = RemakeSettingsPreferencesPath(L"taskbar.json");
        paths.payloadRoot = ExecutableDirectory() / L"taskbar-runtime";
        paths.cacheRoot = privateSettings / L"native-taskbar-runtime";
        paths.allowSystemEffects = true;
        if (upgradeProfile.CanRestore(L"taskbar.json"))
            taskbar_.Initialize(instance_, paths,
                [window = hwnd_] { PostMessageW(window, TaskbarChangedMessage, 0, 0); });
        lume::remake::DockControllerOptions dockOptions;
        // Desktop widget bands and Dock share one Explorer watcher owned here.
        dockOptions.watchDesktop = false;
        dockOptions.openSectionSettings = [this](lume::shell::DockSettingsSection section, HWND owner, POINT anchor) {
            lume::remake::ShowDockQuickEditor(owner, anchor, section, dock_, materialSettings_, textRenderingLanguage_, &ui_);
        };
        dockOptions.remapOrganizer = [this](const auto& from, const auto& to) {
            return desktopWidgets_.RemapItemPaths(from, to);
        };
        const bool restored = upgradeProfile.CanRestore(L"dock.json") &&
            dock_.Initialize(instance_, RemakeSettingsPreferencesPath(L"dock.json"),
            [window = hwnd_] { PostMessageW(window, DockChangedMessage, 0, 0); },
            [window = hwnd_] { PostMessageW(window, SettingsTray::Open, 0, 0); },
            [window = hwnd_] { PostMessageW(window, OpenPageMessage, 2, 0); },
            // Minimized settings still belong in Running apps. Only closing to the tray hides the window.
            [window = hwnd_] { return IsWindowVisible(window) != FALSE; },
            [window = hwnd_] { return window; }, textRenderingLanguage_ == "en", std::move(dockOptions));
        dock_.SetLanguage(textRenderingLanguage_);
        island_.SetAppNotificationHandlers(
            [this](std::uint64_t hwnd, const std::wstring& exe) {
                return stageManager_.ActivateAppFromNotification(hwnd, exe);
            },
            [this](std::uint64_t hwnd, const std::wstring& exe, std::uint32_t unread) {
                stageManager_.MarkAppAttention(hwnd, exe, unread);
            });
        stageManager_.Initialize(instance_, RemakeSettingsPreferencesPath(L"stage-manager-preferences.json"),
            [window = hwnd_] { PostMessageW(window, StageManagerChangedMessage, 0, 0); },
            [window = hwnd_] { PostMessageW(window, OpenPageMessage, 7, 0); },
            textRenderingLanguage_ == "en");
        dock_.SetNotificationAreaReveal([this] { taskbar_.RevealForTray(); });
        dockPage_.SetError(!restored);
        menuBar_.SetLanguage(textRenderingLanguage_);
        menuBar_.SetLaunchpadHandler(
            [this] { return dock_.Running() && dock_.Snapshot().launchpadEnabled; },
            [this](HMONITOR monitor) { return dock_.OpenLaunchpad(monitor); });
        menuBar_.SetWallpaperHandler([this](HWND bar, RECT anchor) {
            if (bar) wallpaperPanel_.Toggle(bar, anchor, textRenderingLanguage_, animationsEnabled_);
            else wallpaperPanel_.Close();
        });
        widgetGalleryPanel_.Configure(&ui_,
            [this](const lume::remake::WidgetGalleryEntry& entry) {
                return entry.component == Widget::Time ? timeWidget_.Add(entry.command) :
                    desktopWidgets_.Add(entry.component,entry.command);
            },
            [window=hwnd_] { PostMessageW(window,OpenPageMessage,5,0); },
            [this] { return wallpaperPanel_.TitleCover(); });
        menuBar_.SetWidgetHandler([this](HWND bar, RECT anchor) {
            if(bar)widgetGalleryPanel_.Toggle(bar,anchor,textRenderingLanguage_,animationsEnabled_);
            else widgetGalleryPanel_.Close();
        });
        if (upgradeProfile.CanRestore(L"menu-bar.json")) {
            menuBar_.Initialize(instance_, hwnd_, RemakeSettingsPreferencesPath(L"menu-bar.json"),
                [window = hwnd_] { PostMessageW(window, OpenPageMessage, 4, 0); });
            ScheduleMenuBarCheck(0);
        }
        RefreshDesktopLevelWatcher();
    }

    void InitializeWidgets() {
        lume::remake::InstallWidgetPopover(textRenderingLanguage_, &ui_);
        lume::platform::windows::TodoSheetWindow::SetLanguage(textRenderingLanguage_);
        lume::remake::DesktopWidgetOptions options;
        options.instance = instance_;
        options.owner = hwnd_;
        options.musicChangedMessage = WidgetMediaMessage;
        options.openOrganizerIconSettings = [this](HWND owner, POINT anchor) {
            lume::remake::ShowOrganizerIconEditor(owner, anchor, desktopWidgets_, textRenderingLanguage_, &ui_);
        };
        options.directory = RemakeSettingsPreferencesPath(L"Widgets");
        options.legacyDirectory = legacyRoots.settings;
        options.legacyUnavailable = legacyRoots.settings.empty();
        options.materials = &materialSettings_;
        options.locationHint = Tr(labels::LocationHint);
        options.openLocation = [window = hwnd_] { PostMessageW(window, OpenLocationMessage, 0, 0); };
        options.requestLocation = [this] { RequestLocation(); };
        options.changed = [window = hwnd_](Widget kind) {
            PostMessageW(window, WidgetChangedMessage, static_cast<WPARAM>(kind), 0);
        };
        options.openSettings = [window = hwnd_](Widget kind) {
            PostMessageW(window, OpenWidgetMessage, static_cast<WPARAM>(kind), 0);
        };
        options.remapDock = [this](const auto& from, const auto& to) { return dock_.RemapItemPaths(from, to); };
        options.addToDock = [this](const std::string& path, bool launchpad) { return dock_.AddPath(path, launchpad); };
        desktopWidgetCatalogPage_.SetError(!desktopWidgets_.Initialize(std::move(options)));
        const bool restored = timeWidget_.Initialize(instance_,
            RemakeSettingsPreferencesPath(L"desktop-clock.json"),
            [this] { return hwnd_; },
            [window = hwnd_] { PostMessageW(window, WidgetChangedMessage, static_cast<WPARAM>(Widget::Time), 0); },
            [this] {
                SelectItem(Page::DesktopWidgetTime);
                OpenSettings();
            },
            [this](uint32_t scope) {
                return materialSettings_.SaveCornerRadius(scope, std::nullopt);
            });
        timeWidgetPage_.SetError(!restored);
        RefreshDesktopLevelWatcher();
    }

    void RefreshDesktopLevelWatcher() {
        const bool needed = dock_.Running() || timeWidget_.Running() || desktopWidgets_.Running();
        if (needed && !desktopLevelWatcherStarted_) {
            desktopLevelWatcherStarted_ = desktopLevelWatcher_.Start(instance_, false);
        } else if (!needed && desktopLevelWatcherStarted_) {
            desktopLevelWatcher_.Stop();
            desktopLevelWatcherStarted_ = false;
        }
    }

    void InitializeApplicationSettings() {
        try {
            if (!upgradeProfile.CanRestore(L"application-settings.json"))
                throw std::runtime_error("settings-upgrade");
            lume::shell::ApplicationSettingsOptions options;
            options.preferencesPath = RemakeSettingsPreferencesPath(L"application-settings.json");
            if (options.preferencesPath.empty()) throw std::runtime_error("settings-path");
            options.startupValueName = StartupName;
            options.startupProductName = StartupName;
            applicationSettings_ = std::make_unique<lume::shell::ApplicationSettingsSession>(
                instance_, std::move(options),
                [this](const std::wstring&) {
                    if (hwnd_) PostMessageW(hwnd_, ApplicationSettingsMessage, 0, 0);
                },
                [this](const lume::application_settings::Preferences::PerformanceSettings& settings) {
                    return wallpaper_.SetPerformanceSettings(settings);
                });
            RefreshApplicationSettings();
        } catch (...) {
            applicationSettings_.reset();
            applicationSettingsError_ = "settings-internal";
            performancePage_.SetStatus(true, labels::SettingsUnavailable);
        }
    }

    void RefreshApplicationSettings() {
        if (!applicationSettings_) return;
        const std::string previousLanguage = textRenderingLanguage_;
        applicationSettingsState_ = applicationSettings_->State();
        applicationSettingsPreferences_ = applicationSettings_->Preferences();
        applicationSettingsBusy_ = applicationSettings_->HasWork();
        startupDisabled_ = lume::platform::windows::RunEntryDisabledByUser(StartupName);
        textRenderingLanguage_ = applicationSettingsPreferences_.language;
        if (textRenderingLanguage_.empty()) textRenderingLanguage_ = "zh-CN";
        if (previousLanguage != textRenderingLanguage_) RefreshTextRendering();
        try {
            const std::string json = lume::account::Utf8(applicationSettingsState_);
            applicationSettingsError_ = lume::application_settings::detail::ParseObject(json)
                .value("error", std::string{});
        } catch (...) {
            applicationSettingsError_ = "settings-internal";
        }
        auto error = labels::Empty;
        if (applicationSettingsError_ == "performance-rollback") error = labels::PerformanceRollback;
        else if (applicationSettingsError_.rfind("performance-", 0) == 0) error = labels::PerformanceFailed;
        else if (savingPerformance_ && !applicationSettingsBusy_ && !applicationSettingsError_.empty())
            error = labels::SettingsSaveFailed;
        performancePage_.SetStatus(applicationSettingsBusy_, error);
        if (!applicationSettingsBusy_) {
            savingPerformance_ = false;
            if (activePage_ == &performancePage_) performancePage_.Refresh(textRenderingLanguage_);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void InitializeAccount() {
        try {
            lume::shell::AccountSessionOptions accountOptions;
            accountOptions.storageDirectory = RemakeAccountStorageDirectory();
            if (accountOptions.storageDirectory.empty()) throw lume::account::Failure(lume::account::Error::Storage);
            accountOptions.startLoginLoopback = [this] { return login_.Start(hwnd_, LoginSocketMessage); };
            accountSession_ = std::make_unique<lume::shell::AccountSession>(instance_,
                std::move(accountOptions), [this](const std::wstring& state) { UpdateAccountState(state); });
            accountSession_->Restore();
        } catch (...) {
            accountSession_.reset();
            accountError_ = labels::AccountUnavailable;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    const wchar_t* Tr(const labels::Text& text) const {
        return text.For(textRenderingLanguage_);
    }

    void UpdateSearchLanguage() {
        if (!searchEdit_) return;
        SendMessageW(searchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(labels::Search)));
        if (wallpaperSearchEdit_)
            SendMessageW(wallpaperSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(labels::wall::Search)));
        InvalidateRect(searchEdit_, nullptr, TRUE);
        navigation_.Filter(searchText_);
    }

    void RefreshTextRendering() {
        wallpaperPanel_.Close();
        widgetGalleryPanel_.Close();
        login_.SetLanguage(textRenderingLanguage_);
        desktopWidgets_.SetWeatherHint(Tr(labels::LocationHint));
        lume::remake::CancelContextMenus();
        ui_.SetLanguage(textRenderingLanguage_);
        lume::remake::InstallWidgetPopover(textRenderingLanguage_, &ui_);
        island_.SetEnglish(textRenderingLanguage_ == "en");
        stageManager_.SetEnglish(textRenderingLanguage_ == "en");
        lume::platform::windows::TodoSheetWindow::SetLanguage(textRenderingLanguage_);
        dock_.SetLanguage(textRenderingLanguage_);
        menuBar_.SetLanguage(textRenderingLanguage_);
        if (activePage_) activePage_->Refresh(textRenderingLanguage_);
        UpdateSearchLanguage();
        UpdateSearchMetrics();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    static labels::Text ErrorMessage(const std::string& error) {
        if (error.empty() || error == "local-logout" || error == "cancelled") return labels::Empty;
        if (error == "network-unavailable") return labels::NetworkFailed;
        if (error == "device-inactive") return labels::DeviceInactive;
        if (error == "invalid-name") return labels::InvalidName;
        if (error == "invalid-avatar") return labels::InvalidPhoto;
        if (error == "avatar-too-large") return labels::PhotoTooLarge;
        if (error == "avatar-upload-failed") return labels::UploadFailed;
        if (error == "storage-failed") return labels::StorageFailed;
        if (error == "browser-failed") return labels::BrowserFailed;
        if (error == "protocol-registration-failed") return labels::LoginServiceFailed;
        if (error == "authorization-denied" || error == "callback-expired") return labels::LoginExpired;
        return labels::AccountFailed;
    }

    void SetAvatar(std::string url) {
        if (url == avatarUrl_) return;
        avatarUrl_ = std::move(url);
        avatarBitmap_.Reset();
        avatarBytes_.clear();
        const auto comma = avatarUrl_.find(',');
        if (comma == std::string::npos) return;
        const auto type = avatarUrl_.substr(0, comma);
        if (type != "data:image/png;base64" && type != "data:image/jpeg;base64" &&
            type != "data:image/webp;base64") return;
        const auto data = avatarUrl_.c_str() + comma + 1;
        const auto length = static_cast<DWORD>(avatarUrl_.size() - comma - 1);
        DWORD bytes = 0;
        if (!length || !CryptStringToBinaryA(data, length, CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr) ||
            !bytes || bytes > lume::account::MaxAvatarBytes) return;
        avatarBytes_.resize(bytes);
        if (!CryptStringToBinaryA(data, length, CRYPT_STRING_BASE64, avatarBytes_.data(), &bytes, nullptr, nullptr))
            avatarBytes_.clear();
    }

    void UpdateAccountState(std::wstring_view encodedState) {
        const bool wasSignedIn = accountSignedIn_;
        const bool wasVip = accountVip_;
        try {
            const auto state = lume::account::StrictJson(lume::account::Utf8(encodedState), 4 * 1024 * 1024);
            if (!state.is_object() || !state.contains("type")) return;
            if (state.at("type") == "membership-state") {
                if (accountSignedIn_) {
                    try { membership_.Update(state); } catch (...) { membership_.Reset(); }
                }
                return;
            }
            wallpaper_.AccountChanged(state);
            if (state.at("type") != "account-state") return;
            accountStatus_ = state.at("status").get<std::string>();
            accountBusy_ = state.at("busy").get<bool>();
            const auto& profile = state.at("profile");
            accountSignedIn_ = accountStatus_ == "signed-in" && profile.is_object();
            restoringName_ = accountSession_ && accountStatus_ == "restoring" ?
                accountSession_->RestoringDisplayName() : std::wstring{};
            accountDisplayName_ = accountSignedIn_ ? lume::account::Wide(profile.at("displayName").get<std::string>()) : L"";
            accountVip_ = accountSignedIn_ && profile.value("vip", false);
            accountVipExpiry_ = accountVip_ ? lume::account::Wide(profile.value("vipExpiresAt", "")) : L"";
            const auto id = accountSignedIn_ ? profile.value("id", "") : std::string{};
            if (id != accountId_) {
                quotaNoticeQueued_ = false;
                membership_.Reset();
                accountId_ = id;
            }
            membership_.SetMembership(accountVip_, accountVipExpiry_);
            if (accountSignedIn_) SetAvatar(profile.value("avatarUrl", ""));
            else if (accountSession_ && accountStatus_ == "restoring") SetAvatar(accountSession_->RestoringAvatar());
            else SetAvatar({});
            const auto error = state.value("error", "");
            accountReconnect_ = accountStatus_ == "restoring" && error == "network-unavailable";
            accountError_ = accountReconnect_ ? labels::RestoreUnavailable : ErrorMessage(error);
        } catch (...) {
            accountStatus_ = "signed-out";
            accountReconnect_ = false;
            restoringName_.clear();
            accountBusy_ = accountSignedIn_ = false;
            accountVip_ = false;
            quotaNoticeQueued_ = false;
            accountVipExpiry_.clear();
            accountId_.clear();
            membership_.Reset();
            accountDisplayName_.clear();
            SetAvatar({});
            accountError_ = labels::AccountReadFailed;
        }
        if (wasVip != accountVip_) SyncMemberFeatures();
        if (navigation_.Current() == Page::Account) {
            if (wasSignedIn != accountSignedIn_) focusedRow_ = -1;
            if (!accountSignedIn_) nameEditor_.Cancel();
            else if (nameEditor_.Waiting() && !accountBusy_) {
                nameEditor_.Complete(accountError_);
                accountError_ = labels::Empty;
            }
        }
        if (accountStatus_ != "authorizing" && login_.Active()) PostMessageW(hwnd_, LoginSocketMessage, 0, 0);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool EnsureAvatarBitmap() {
        if (!avatarBitmap_ && !avatarBytes_.empty())
            avatarBitmap_ = ui_.DecodeBitmap(wicFactory_.Get(), avatarBytes_.data(), static_cast<DWORD>(avatarBytes_.size()));
        return avatarBitmap_ != nullptr;
    }

    UINT Dpi() const {
        return hwnd_ ? GetDpiForWindow(hwnd_) : GetDpiForSystem();
    }

    static float SidebarWidthFor(float width) {
        return std::min(SidebarWidth, std::max(220.0f, width * 0.31f));
    }

    float SidebarDip() const {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float width = static_cast<float>(client.right - client.left) * 96.0f / static_cast<float>(Dpi());
        return SidebarWidthFor(width);
    }

    HFONT CreateSearchFont(UINT dpi) const {
        LOGFONTW font{};
        font.lfWeight = static_cast<LONG>(ui_.body->GetFontWeight());
        font.lfCharSet = DEFAULT_CHARSET;
        font.lfOutPrecision = OUT_DEFAULT_PRECIS;
        font.lfClipPrecision = CLIP_DEFAULT_PRECIS;
        font.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
        lstrcpynW(font.lfFaceName, ui_.Family(), LF_FACESIZE);

        // EDIT does not use DirectWrite's CJK fallback. Resolve the same
        // installed family here so search does not fall back to a serif face.
        ComPtr<IDWriteFactory> factory;
        ComPtr<IDWriteFontCollection> collection;
        ComPtr<IDWriteGdiInterop> interop;
        if (textRenderingLanguage_ != "en" &&
            SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) &&
            SUCCEEDED(factory->GetSystemFontCollection(&collection)) &&
            SUCCEEDED(factory->GetGdiInterop(&interop))) {
            const bool traditional = textRenderingLanguage_ == "zh-TW";
            const wchar_t* candidates[] = {
                traditional ? L"PingFang TC" : L"PingFang SC",
                traditional ? L"Noto Sans TC" : L"Noto Sans SC",
                traditional ? L"Microsoft JhengHei UI" : L"Microsoft YaHei UI",
            };
            for (const wchar_t* candidate : candidates) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                ComPtr<IDWriteFontFamily> family;
                ComPtr<IDWriteFont> match;
                BOOL systemFont = FALSE;
                if (SUCCEEDED(collection->FindFamilyName(candidate, &index, &exists)) && exists &&
                    SUCCEEDED(collection->GetFontFamily(index, &family)) &&
                    SUCCEEDED(family->GetFirstMatchingFont(ui_.body->GetFontWeight(),
                        DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &match)) &&
                    SUCCEEDED(interop->ConvertFontToLOGFONT(match.Get(), &font, &systemFont))) break;
            }
        }
        font.lfHeight = -static_cast<LONG>(std::lround(ui_.body->GetFontSize() * dpi / 96.f));
        // The layered Direct2D frame also uses grayscale antialiasing.
        font.lfQuality = ANTIALIASED_QUALITY;
        return CreateFontIndirectW(&font);
    }

    void UpdateSearchMetrics() {
        if (!searchEdit_) return;
        const UINT currentDpi = Dpi();
        if (!searchFont_ || searchFontDpi_ != currentDpi || searchFontLanguage_ != textRenderingLanguage_) {
            const HFONT replacement = CreateSearchFont(currentDpi);
            if (replacement) {
                const HFONT previous = searchFont_;
                searchFont_ = replacement;
                searchFontDpi_ = currentDpi;
                searchFontLanguage_ = textRenderingLanguage_;
                SendMessageW(searchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(searchFont_), FALSE);
                if (wallpaperSearchEdit_)
                    SendMessageW(wallpaperSearchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(searchFont_), FALSE);
                if (previous) DeleteObject(previous);
            }
        }
        TEXTMETRICW metrics{};
        const HDC dc = GetDC(searchEdit_);
        if (dc) {
            const HGDIOBJ previous = SelectObject(dc, searchFont_);
            GetTextMetricsW(dc, &metrics);
            if (previous) SelectObject(dc, previous);
            ReleaseDC(searchEdit_, dc);
        }
        const int dpi = static_cast<int>(Dpi());
        const float side = SidebarDip();
        const int left = DipToPixelInt(36.0f, dpi);
        const int fieldTop = DipToPixelInt(SearchTop - 1.f, dpi);
        const int fieldBottom = DipToPixelInt(SearchTop + SearchHeight, dpi);
        searchLineHeight_ = metrics.tmHeight > 0 ? metrics.tmHeight : DipToPixelInt(17.f, dpi);
        const int top = fieldTop + (fieldBottom - fieldTop - searchLineHeight_) / 2;
        const int right = DipToPixelInt(side - 18.0f, dpi);
        SetWindowPos(searchEdit_, nullptr, left, top, std::max(0, right - left), searchLineHeight_,
            SWP_NOZORDER | SWP_NOACTIVATE);
        PositionWallpaperSearch();
        InvalidateRect(searchEdit_, nullptr, TRUE);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    // The page paints the rounded field and icon. The EDIT owns just the
    // text area, in client pixels, and stays pinned while the grid scrolls.
    void PositionWallpaperSearch() {
        if (!wallpaperSearchEdit_) return;
        const auto field = wallpaperPage_.SearchRect(Bounds());
        const auto side = SidebarDip();
        const UINT dpi = Dpi();
        const int left = DipToPixelInt(side + field.left + 30.f, dpi);
        const int right = DipToPixelInt(side + field.right - 10.f, dpi);
        const int top = DipToPixelInt(field.top, dpi);
        const int height = DipToPixelInt(field.bottom, dpi) - top;
        const int line = std::max(0, std::min(height, searchLineHeight_));
        const int y = top + (height - line) / 2;
        const RECT bounds{left, y, std::max(left, right), y + line};
        if (!EqualRect(&bounds, &wallpaperSearchBounds_) &&
            SetWindowPos(wallpaperSearchEdit_, nullptr, left, y, bounds.right - left, line,
                SWP_NOZORDER | SWP_NOACTIVATE | (tour_.Active() && !(TourSearch() && GetFocus()==wallpaperSearchEdit_) ? SWP_HIDEWINDOW : SWP_SHOWWINDOW)))
            wallpaperSearchBounds_ = bounds;
    }

    void SyncWallpaperQuery() {
        if (!wallpaperSearchEdit_) return;
        PositionWallpaperSearch();
        if (wallpaperSearchSurface_.Composing()) return;
        // Each tab owns its query. Restore it on a switch or after import
        // without resetting the caret on ordinary progress notifications.
        wchar_t current[WallpaperQueryLimit + 1]{};
        GetWindowTextW(wallpaperSearchEdit_, current, static_cast<int>(std::size(current)));
        if (wallpaperPage_.Query() != current)
            SetWindowTextW(wallpaperSearchEdit_, wallpaperPage_.Query().c_str());
    }

    bool HitWallpaperSearch(float x, float y) const {
        if (!wallpaperSearchEdit_) return false;
        const auto field = wallpaperPage_.SearchRect(Bounds());
        x -= SidebarDip();
        return x >= field.left && x < field.right && y >= field.top && y < field.bottom;
    }

    void ReleaseWallpaperSearch() {
        if (!wallpaperSearchEdit_) return;
        if (GetFocus() == wallpaperSearchEdit_ && IsWindowVisible(hwnd_) && !IsIconic(hwnd_))
            SetFocus(hwnd_);
        DestroyWindow(wallpaperSearchEdit_);
        wallpaperSearchEdit_ = nullptr;
        wallpaperSearchBounds_ = {};
        wallpaperPage_.SetSearchFocused(false);
    }

    void CreateWallpaperSearch() {
        if (wallpaperSearchEdit_) return;
        wallpaperSearchEdit_ = CreateWindowExW(0, L"EDIT", wallpaperPage_.Query().c_str(),
            WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd_,
            reinterpret_cast<HMENU>(WallpaperSearchId), instance_, nullptr);
        if (!wallpaperSearchEdit_) return;
        if (!SetWindowSubclass(wallpaperSearchEdit_, SearchSubclass, WallpaperSearchId, reinterpret_cast<DWORD_PTR>(this))) {
            ReleaseWallpaperSearch();
            return;
        }
        SendMessageW(wallpaperSearchEdit_, EM_SETLIMITTEXT, WallpaperQueryLimit, 0);
        SendMessageW(wallpaperSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(labels::wall::Search)));
        SendMessageW(wallpaperSearchEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(searchFont_), FALSE);
        PositionWallpaperSearch();
    }

    static bool SearchShortcut(WPARAM key) {
        return key == 'F' && (GetKeyState(VK_CONTROL) & 0x8000) &&
            !(GetKeyState(VK_MENU) & 0x8000) && !(GetKeyState(VK_SHIFT) & 0x8000);
    }

    void FocusSearch() {
        const HWND edit = wallpaperSearchEdit_ ? wallpaperSearchEdit_ : searchEdit_;
        SetFocus(edit);
        SendMessageW(edit, EM_SETSEL, 0, -1);
    }

    void DrawAvatar(float centerX, float centerY, float radius, const Palette& palette) {
        ui_.FillEllipse(centerX, centerY, radius, radius, palette.card);
        if (!EnsureAvatarBitmap()) {
            const D2D1_COLOR_F avatarColor = D2D1::ColorF(0x8E8E93);
            ui_.FillEllipse(centerX, centerY - radius * 0.27f, radius * 0.28f, radius * 0.28f, avatarColor);
            ui_.FillRoundRect(centerX - radius * 0.57f, centerY + radius * 0.04f,
                centerX + radius * 0.57f, centerY + radius * 0.69f, radius * 0.45f, avatarColor);
            return;
        }

        const D2D1_SIZE_F bitmapSize = avatarBitmap_->GetSize();
        const float sourceSide = std::min(bitmapSize.width, bitmapSize.height);
        const D2D1_RECT_F source = D2D1::RectF(
            (bitmapSize.width - sourceSide) / 2.0f,
            (bitmapSize.height - sourceSide) / 2.0f,
            (bitmapSize.width + sourceSide) / 2.0f,
            (bitmapSize.height + sourceSide) / 2.0f);
        ComPtr<ID2D1BitmapBrush> image;
        if (sourceSide <= 0 || FAILED(ui_.target->CreateBitmapBrush(avatarBitmap_.Get(), image.GetAddressOf()))) return;
        const float scale = 2.0f * radius / sourceSide;
        image->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
            D2D1::Matrix3x2F::Translation(centerX - radius - source.left * scale, centerY - radius - source.top * scale));
        ui_.target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(centerX, centerY), radius, radius), image.Get());
    }

    void DrawSearchIcon(float left, float top) {
        const Palette palette;
        ui_.SetBrush(palette.secondary);
        ui_.target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(left + 5.5f, top + 5.5f), 4.4f, 4.4f),
            ui_.brush.Get(), 1.4f);
        ui_.target->DrawLine(D2D1::Point2F(left + 9.0f, top + 9.0f),
            D2D1::Point2F(left + 13.0f, top + 13.0f), ui_.brush.Get(), 1.4f);
    }

    void SetHover(MotionValue& motion, bool hover) {
        const float target = hover ? 1.f : 0.f;
        if (motion.Target() == target) return;
        if (hover) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&track);
        }
        motion.Retarget(target, MotionValue::Clock::now(), MotionValue::Duration(animationsEnabled_ ? 90 : 0));
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void PaintWindowButtons() {
        constexpr float centerY = 24.0f;
        constexpr float radius = 7.0f;
        ui_.FillEllipse(26.0f, centerY, radius, radius, D2D1::ColorF(0xFF5F57));
        ui_.FillEllipse(50.0f, centerY, radius, radius, D2D1::ColorF(0xFEBC2E));
        ui_.FillEllipse(74.0f, centerY, radius, radius, D2D1::ColorF(0x28C840));
        const float amount = windowButtonHover_.Value(frameTime_);
        if (amount <= 0.f) return;
        const auto stroke = [this, amount](float left, float top, float right, float bottom, UINT32 color) {
            ui_.SetBrush(D2D1::ColorF(color, .84f * amount));
            ui_.target->DrawLine(D2D1::Point2F(left, top), D2D1::Point2F(right, bottom), ui_.brush.Get(), 1.4f);
        };
        stroke(23.2f, 21.2f, 28.8f, 26.8f, 0x68110c);
        stroke(23.2f, 26.8f, 28.8f, 21.2f, 0x68110c);
        stroke(46.3f, centerY, 53.7f, centerY, 0x664000);
        stroke(70.3f, centerY, 77.7f, centerY, 0x054b0a);
        stroke(74.f, 20.3f, 74.f, 27.7f, 0x054b0a);
    }

    D2D1_COLOR_F NavigationTextColor(float top, float height, D2D1_COLOR_F normal,
        D2D1_COLOR_F highlighted) const {
        if (!active_) return normal;
        const float selectionTop = navigationTop_.Value(frameTime_);
        const float overlap = std::max(0.f, std::min(top + height,
            selectionTop + navigationHeight_.Value(frameTime_)) - std::max(top, selectionTop));
        const float amount = std::clamp(overlap / height, 0.f, 1.f) * navigationOpacity_.Value(frameTime_);
        return D2D1::ColorF(normal.r + (highlighted.r - normal.r) * amount,
            normal.g + (highlighted.g - normal.g) * amount,
            normal.b + (highlighted.b - normal.b) * amount,
            normal.a + (highlighted.a - normal.a) * amount);
    }

    bool ShowUpdateReminder() const {
        return updates_.ShowReminder() && !tour_.Active();
    }

    float NavigationHeight(float height) const {
        return ShowUpdateReminder() ? height - (height < 476.f ? 37.f : 58.f) : height;
    }

    D2D1_RECT_F UpdateReminderRect(float height, float sidebar) const {
        return D2D1::RectF(10.f, NavigationHeight(height), sidebar - 10.f, height - (height < 476.f ? 6.f : 8.f));
    }

    bool HitUpdateReminder(float x, float y) const {
        if (!ShowUpdateReminder()) return false;
        const auto r = UpdateReminderRect(PageHeight(), SidebarDip());
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }

    void ClearUpdateInteraction() {
        updateFocused_ = false;
        updateHover_.Snap(0.f);
    }

    void OpenUpdateReminder() {
        if (!searchText_.empty()) SetWindowTextW(searchEdit_, L"");
        SelectItem(Page::Updates);
    }

    void PaintUpdateReminder(float height, float sidebar, const Palette& palette) {
        const auto r = UpdateReminderRect(height, sidebar);
        const float mid = (r.top + r.bottom) * .5f;
        const bool compact = r.bottom - r.top < 40.f;
        const float hover = updateFocused_ ? 1.f : updateHover_.Value(frameTime_);
        const auto titleColor = D2D1::ColorF(
            palette.text.r + (palette.selected.r - palette.text.r) * hover,
            palette.text.g + (palette.selected.g - palette.text.g) * hover,
            palette.text.b + (palette.selected.b - palette.text.b) * hover);
        const float pixel = 96.f / Dpi();
        const float divider = std::round(r.top / pixel) * pixel;
        ui_.FillRect(r.left + 4.f, divider, r.right - 4.f, divider + pixel, D2D1::ColorF(0x000000, .13f));

        // Align the icon and text with the navigation above it.
        const float x = r.left + 18.f;
        ui_.FillRoundRect(x - 10, mid - 10, x + 10, mid + 10, 5.f, palette.selected);
        if (updateFocused_) ui_.DrawRoundRect(x - 12, mid - 12, x + 12, mid + 12, 6.f, palette.selected, 1.3f);
        ui_.SetBrush(palette.white);
        ui_.target->DrawLine({x, mid - 6.f}, {x, mid + 2.f}, ui_.brush.Get(), 1.5f);
        for (const float sign : {-1.f, 1.f}) {
            ui_.target->DrawLine({x + 3.7f * sign, mid - 1.5f}, {x - .4f * sign, mid + 2.6f}, ui_.brush.Get(), 1.5f);
            ui_.FillRoundRect(x + sign * 5.8f - .75f, mid + 2.f, x + sign * 5.8f + .75f, mid + 5.9f, .75f, palette.white);
        }
        ui_.FillRoundRect(x - 6.4f, mid + 4.8f, x + 6.4f, mid + 6.3f, .75f, palette.white);
        const float left = x + 18.f, right = r.right - 24.f;
        const auto title = Tr(updates_.Installing() ? labels::UpdateInstallingTitle :
            updates_.Ready() ? labels::UpdateReadyTitle : updates_.Downloading() ? labels::UpdateDownloadingTitle :
            labels::UpdateReminder);
        const auto detail = updates_.Downloading() ? std::to_wstring(updates_.Progress()) + L"%" : updates_.latest;
        if (compact) {
            const auto text = std::wstring(title) + L"  " + detail;
            ui_.Text(text.c_str(), ui_.body.Get(), left, r.top, right, r.bottom, titleColor);
        } else {
            ui_.Text(title, ui_.semibold.Get(), left, mid - 17.f, right, mid + 1.f, titleColor);
            auto version = std::wstring(WindowTitle) + L" " + updates_.latest;
            if (updates_.Downloading()) version += L" · " + detail;
            ui_.Text(version.c_str(), ui_.note.Get(), left, mid + 1.f, right, mid + 18.f, palette.secondary);
        }
        ui_.Disclosure(r.right + 1.5f * hover, mid);
    }

    float NavigationStart() const {
        return searchText_.empty() ? AccountTop + AccountHeight + 10.f : SearchTop + SearchHeight + 14.f;
    }

    float NavigationGap(float height) const {
        if (!searchText_.empty()) return 0.f;
        const float room=height-NavigationStart()-8.f-25.f*navigation_.Visible().size();
        return std::clamp(room/3.f,0.f,11.f);
    }

    float NavigationRowHeight(float height) const {
        const auto count = static_cast<float>(navigation_.Visible().size());
        if (count == 0) return SidebarRowHeight;
        return std::clamp((height - NavigationStart() - 8.f - 3*NavigationGap(height)) / count,
            ShowUpdateReminder() ? 22.f : 25.f, SidebarRowHeight);
    }

    float NavigationRowTop(std::size_t index, float height) const {
        int breaks = 0;
        if (searchText_.empty()) {
            for (std::size_t row = 0; row <= index && row < navigation_.Visible().size(); ++row) {
                const auto page = navigation_.Visible()[row]->page;
                if (page == Page::Wallpaper || page == Page::Todos || page == Page::Guide) ++breaks;
            }
        }
        return NavigationStart() + index*NavigationRowHeight(height) + breaks*NavigationGap(height) - sidebarScroll_;
    }

    std::optional<Page> SidebarItemAt(float y) const {
        const float height = NavigationHeight(PageHeight());
        if (y < NavigationStart() || y >= height - 6.f) return {};
        for (std::size_t i=0;i<navigation_.Visible().size();++i) {
            const float top=NavigationRowTop(i,height);
            const auto page = navigation_.Visible()[i]->page;
            if (y>=top && y<top+NavigationRowHeight(height)) return page;
        }
        return {};
    }

    void PaintNavigation(float height, float sidebar) {
        const Palette palette;
        const float rowHeight = NavigationRowHeight(height);
        const float clipTop = SearchTop + SearchHeight + 6.0f;
        const float clipBottom = height - 6.0f;
        ui_.target->PushAxisAlignedClip(D2D1::RectF(0.0f, clipTop, sidebar, clipBottom),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        std::size_t index = 0;
        for (const auto* item : navigation_.Visible()) {
            const float y=NavigationRowTop(index++,height);
            const float left = 10.0f;
            const float right = sidebar - 10.0f;
            const float bottom = y + rowHeight;
            if (bottom >= clipTop && y <= clipBottom) {
                const float iconLeft = left + 8.0f;
                const float iconTop = y + (rowHeight - 20.0f) / 2.0f;
                ui_.FillRoundRect(iconLeft, iconTop, iconLeft + 20, iconTop + 20, 5,
                    D2D1::ColorF(item->color));
                if (item->page == Page::Guide) {
                    const auto center = D2D1::Point2F(iconLeft+10,iconTop+10);
                    ui_.SetBrush(palette.white);
                    ui_.target->DrawEllipse(D2D1::Ellipse(center,6.8f,6.8f),ui_.brush.Get(),1.25f);
                    const auto line = [&](float a,float b,float u,float v) {
                        ui_.target->DrawLine({center.x+a,center.y+b},{center.x+u,center.y+v},ui_.brush.Get(),1.3f);
                    };
                    line(-3,3,-1,-1); line(-1,-1,3,-3);
                    line(3,-3,1,1); line(1,1,-3,3);
                } else if (item->page == Page::Wallpaper) {
                    ui_.DrawRoundRect(iconLeft + 3.5f, iconTop + 4.5f, iconLeft + 16.5f, iconTop + 15.5f, 2.f, palette.white, 1.2f);
                    ui_.FillEllipse(iconLeft + 7, iconTop + 8, 1.35f, 1.35f, palette.white);
                    const auto point = [&](float x, float y) { return D2D1::Point2F(iconLeft + x, iconTop + y); };
                    ui_.target->DrawLine(point(4, 14), point(8, 11), ui_.brush.Get(), 1.2f);
                    ui_.target->DrawLine(point(8, 11), point(10, 12.5f), ui_.brush.Get(), 1.2f);
                    ui_.target->DrawLine(point(10, 12.5f), point(13, 9), ui_.brush.Get(), 1.2f);
                    ui_.target->DrawLine(point(13, 9), point(16, 12), ui_.brush.Get(), 1.2f);
                } else if (item->page == Page::WallpaperSettings) {
                    ui_.SetBrush(palette.white);
                    for (const float side : {-1.f, 1.f}) {
                        const float cy = iconTop + 10.f + side * 3.5f;
                        const float cx = iconLeft + 10.f - side * 2.f;
                        ui_.target->DrawLine({iconLeft + 3.5f, cy}, {cx - 2.f, cy}, ui_.brush.Get(), 1.25f);
                        ui_.target->DrawLine({cx + 2.f, cy}, {iconLeft + 16.5f, cy}, ui_.brush.Get(), 1.25f);
                        ui_.target->DrawEllipse(D2D1::Ellipse({cx, cy}, 2.f, 2.f), ui_.brush.Get(), 1.25f);
                    }
                } else if (item->page == Page::Performance) {
                    const auto center = D2D1::Point2F(iconLeft+10, iconTop+11);
                    ui_.SetBrush(palette.white);
                    ui_.target->DrawEllipse(D2D1::Ellipse(center,6.3f,6.3f),ui_.brush.Get(),1.3f);
                    ui_.FillRect(iconLeft+3,iconTop+14,iconLeft+17,iconTop+18,D2D1::ColorF(item->color));
                    ui_.FillEllipse(center.x,center.y,1.35f,1.35f,palette.white);
                    ui_.target->DrawLine(center,D2D1::Point2F(center.x+3.5f,center.y-3),ui_.brush.Get(),1.45f);
                } else if (item->page == Page::Island) {
                    ui_.DrawRoundRect(iconLeft + 4, iconTop + 5.5f, iconLeft + 16, iconTop + 14.5f, 1.5f, palette.white, 1.1f);
                    ui_.FillRoundRect(iconLeft + 6, iconTop + 11.5f, iconLeft + 14, iconTop + 13, 0.75f, palette.white);
                } else if (item->page == Page::MenuBar) {
                    ui_.DrawRoundRect(iconLeft + 3, iconTop + 5, iconLeft + 17, iconTop + 15, 1.5f, palette.white, 1.2f);
                    ui_.FillRoundRect(iconLeft + 4.5f, iconTop + 6.5f, iconLeft + 15.5f, iconTop + 9, .7f, palette.white);
                } else if (item->page == Page::StageManager) {
                    ui_.FillRoundRect(iconLeft + 2.8f, iconTop + 4.0f, iconLeft + 6.2f, iconTop + 7.2f, 0.8f, palette.white);
                    ui_.FillRoundRect(iconLeft + 2.8f, iconTop + 8.4f, iconLeft + 6.2f, iconTop + 11.6f, 0.8f, palette.white);
                    ui_.FillRoundRect(iconLeft + 2.8f, iconTop + 12.8f, iconLeft + 6.2f, iconTop + 16.0f, 0.8f, palette.white);
                    ui_.DrawRoundRect(iconLeft + 7.8f, iconTop + 4.2f, iconLeft + 17.2f, iconTop + 15.8f, 1.8f, palette.white, 1.25f);
                } else if (item->page == Page::Taskbar) {
                    ui_.DrawRoundRect(iconLeft + 3, iconTop + 4, iconLeft + 17, iconTop + 16, 1.5f, palette.white, 1.2f);
                    ui_.FillRoundRect(iconLeft + 4.5f, iconTop + 12, iconLeft + 15.5f, iconTop + 14.5f, .7f, palette.white);
                } else if (item->page == Page::Dock) {
                    ui_.DrawRoundRect(iconLeft + 2.5f, iconTop + 10, iconLeft + 17.5f, iconTop + 16, 2.f, palette.white, 1.1f);
                    for (int icon = 0; icon < 3; ++icon)
                        ui_.FillRoundRect(iconLeft + 4.3f + icon * 4.f, iconTop + 7.5f,
                            iconLeft + 7.1f + icon * 4.f, iconTop + 12.5f, .8f, palette.white);
                } else if (item->page == Page::DesktopIcons) {
                    ui_.DrawRoundRect(iconLeft + 2.7f, iconTop + 3.8f, iconLeft + 17.3f, iconTop + 14.2f, 1.8f, palette.white, 1.25f);
                    for (float dy : {5.8f, 9.2f})
                        ui_.FillRoundRect(iconLeft + 4.7f, iconTop + dy, iconLeft + 7.1f, iconTop + dy + 2.4f, .6f, palette.white);
                    ui_.FillRoundRect(iconLeft + 8.6f, iconTop + 14, iconLeft + 11.4f, iconTop + 16.2f, .5f, palette.white);
                    ui_.FillRoundRect(iconLeft + 6, iconTop + 15.8f, iconLeft + 14, iconTop + 17, .6f, palette.white);
                } else if (item->page == Page::MouseAppearance) {
                    ui_.DrawRoundRect(iconLeft + 5.2f, iconTop + 2.2f, iconLeft + 14.8f, iconTop + 17.5f,
                        4.8f, palette.white, 1.25f);
                    ui_.SetBrush(palette.white);
                    ui_.target->DrawLine({iconLeft + 10.f, iconTop + 4.f},
                        {iconLeft + 10.f, iconTop + 8.f}, ui_.brush.Get(), 1.25f);
                } else if (item->page == Page::Todos) {
                    const auto point = [&](float x, float dy) { return D2D1::Point2F(iconLeft + x, iconTop + dy); };
                    ui_.SetBrush(palette.white);
                    ui_.target->DrawLine(point(4.5f, 10), point(8.5f, 14), ui_.brush.Get(), 2.f);
                    ui_.target->DrawLine(point(7.8f, 14), point(15.6f, 5.8f), ui_.brush.Get(), 2.f);
                } else if (item->page == Page::DesktopWidgets) {
                    for (float x : {3.4f, 10.9f}) for (float offset : {3.4f, 10.9f})
                        ui_.DrawRoundRect(iconLeft + x, iconTop + offset, iconLeft + x + 5.7f,
                            iconTop + offset + 5.7f, 1.4f, palette.white, 1.2f);
                } else {
                    ui_.Text(L"⚙", ui_.centered.Get(), iconLeft, iconTop, iconLeft + 20, iconTop + 20, palette.white);
                }
                ui_.Text(Tr(item->title), ui_.body.Get(), iconLeft + 28.0f, y,
                    right - 8.0f, bottom, NavigationTextColor(y, rowHeight, palette.text, palette.white));
            }
        }
        ui_.target->PopAxisAlignedClip();
    }

    const wchar_t* AccountHeading() const {
        if (accountSignedIn_ && !accountDisplayName_.empty()) return accountDisplayName_.c_str();
        if (accountStatus_ == "restoring" && !restoringName_.empty()) return restoringName_.c_str();
        return accountStatus_ == "restoring" || accountBusy_ ? L"Lume" : Tr(labels::SignedOut);
    }

    void PaintAccount(const Palette& palette, float sidebar) {
        const D2D1_COLOR_F primaryText = NavigationTextColor(AccountTop, AccountHeight, palette.text, palette.white);
        const D2D1_COLOR_F secondaryText = NavigationTextColor(AccountTop, AccountHeight, palette.secondary,
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f));
        const float iconCenterX = 28.0f;
        const float iconCenterY = AccountTop + AccountHeight / 2.0f;
        DrawAvatar(iconCenterX, iconCenterY, 11.0f, palette);
        ui_.Text(AccountHeading(), ui_.semibold.Get(), 46.0f, AccountTop + 8.0f,
            sidebar - 16.0f, AccountTop + 26.0f, primaryText);
        ui_.Text(Tr(labels::Account), ui_.body.Get(), 46.0f, AccountTop + 25.0f,
            sidebar - 16.0f, AccountTop + 41.0f, secondaryText);
    }

    void PaintNavigationSelection(float height, float sidebar) {
        float top = AccountTop, rowHeight = AccountHeight;
        bool visible = searchText_.empty() && navigation_.Current() == Page::Account;
        std::size_t index = 0;
        for (const auto* item : navigation_.Visible()) {
            if (item->page == Section(navigation_.Current()) || item->page == navigation_.Current()) {
                rowHeight = NavigationRowHeight(height);
                top = NavigationRowTop(index,height);
                visible = true;
                break;
            }
            ++index;
        }
        const auto duration = animationsEnabled_ ? MotionValue::Duration(210) : MotionValue::Duration(0);
        const auto retarget = [&](MotionValue& motion, float value) {
            if (motion.Initialized() && motion.Target() != value)
                motion.Snap(motion.Value(lastNavigationFrame_));
            motion.Retarget(value, frameTime_, duration);
        };
        if (visible) {
            retarget(navigationTop_, top);
            retarget(navigationHeight_, rowHeight);
        }
        retarget(navigationOpacity_, visible ? 1.f : 0.f);
        lastNavigationFrame_ = frameTime_;
        const float opacity = navigationOpacity_.Value(frameTime_);
        if (opacity <= 0.f) return;
        auto color = active_ ? Palette{}.selected : D2D1::ColorF(0xD8D7DA);
        color.a *= opacity;
        const float y = navigationTop_.Value(frameTime_);
        ui_.target->PushAxisAlignedClip(
            D2D1::RectF(0.f, SearchTop + SearchHeight + 6.f, sidebar, height - 6.f),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        ui_.FillRoundRect(10.f, y, sidebar - 10.f, y + navigationHeight_.Value(frameTime_), 8.f, color);
        ui_.target->PopAxisAlignedClip();
    }

    void PaintToolbar(float sidebar, float width) {
        const Palette palette;
        const float left = sidebar + 10.0f;
        const float top = 8.0f;
        const float right = sidebar + 82.0f;
        const float bottom = 42.0f;
        ui_.FillRoundRect(left, top + 1.0f, right, bottom + 1.5f, 17.0f,
            D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.045f));
        ui_.FillRoundRect(left, top, right, bottom, 17.0f, D2D1::ColorF(0xF5F5F7));
        ui_.DrawRoundRect(left + 0.5f, top + 0.5f, right - 0.5f, bottom - 0.5f, 16.5f,
            D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f));
        ui_.FillRect(sidebar + 45.5f, top + 9.0f, sidebar + 46.5f, bottom - 9.0f, palette.divider);
        ui_.DrawChevron(sidebar + 28.0f, 25.0f, true, navigation_.CanGoBack(), palette);
        ui_.DrawChevron(sidebar + 64.0f, 25.0f, false, navigation_.CanGoForward(), palette);
        if (navigation_.Current() == Page::General) return;
        const auto title = PageTitle(navigation_.Current());
        // A long settings page can leave an error at the end of the list off screen.
        const auto error = *nameEditor_.Error().simplified ? nameEditor_.Error() :
            (activePage_ ? activePage_->Error() : labels::Empty);
        const float titleBottom = *error.simplified ? 31.f : ToolbarHeight;
        ui_.Text(Tr(title), ui_.title.Get(), sidebar + 94.0f, 0.0f,
            width - ContentPadding, titleBottom, palette.text);
        if (*error.simplified) ui_.Text(Tr(error), ui_.note.Get(), sidebar + 94.f, 29.f,
            width - ContentPadding, ToolbarHeight, D2D1::ColorF(0xC6342B));
    }

    AccountPageRow LoginRow() const {
        if (accountStatus_ == "authorizing" && login_.Active())
            return {AccountAction::CancelLogin, labels::CancelLogin, L'\uE711', D2D1::ColorF(0x8E8E93)};
        if (accountStatus_ == "restoring")
            return {AccountAction::RetryRestore, accountBusy_ || !*Tr(accountError_) ? labels::RestoringAccount : labels::RetryLogin,
                L'\uE72C', D2D1::ColorF(0x3478F6)};
        return {AccountAction::Login, accountBusy_ ? labels::SigningIn : labels::SignIn, L'\uE77B', D2D1::ColorF(0x3478F6)};
    }

    bool CanAct() const {
        return !accountBusy_ || (accountStatus_ == "authorizing" && login_.Active());
    }

    static float RowTop(int index) {
        return index == LogoutRow ? LogoutTop : AccountCardTop + AccountRowHeight * index;
    }

    float PageHeight() const {
        RECT client{};
        GetClientRect(hwnd_, &client);
        return client.bottom * 96.0f / Dpi();
    }

    lume::remake::PageBounds Bounds() const {
        RECT client{};
        GetClientRect(hwnd_, &client);
        if (activePage_ == &wallpaperPage_) return {0.f, client.right * 96.f / Dpi() - SidebarDip(), PageHeight(), pageScroll_};
        return {SidebarDip() + 21.f, client.right * 96.f / Dpi() - 20.5f, PageHeight(), pageScroll_};
    }

    void RefreshPage() {
        pageScroll_ = std::clamp(pageScroll_, 0.f, MaxPageScroll());
        nameEditor_.Layout(Bounds(), searchFont_, searchLineHeight_);
        SyncWallpaperQuery();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    float MaterialEntryTop() const {
        const float errorHeight = ApplicationSettingsErrorMessage().empty() ? 0.f : 24.f;
        return GeneralOptionsBottom + errorHeight + GeneralGroupGap + GeneralHeadingHeight;
    }

    float UserDataEntryTop() const {
        return MaterialEntryTop() + GeneralDetailRowHeight + GeneralGroupGap + GeneralHeadingHeight;
    }

    float MaxPageScroll() const {
        float bottom = 0.0f;
        if (activePage_) bottom = activePage_->Bottom(Bounds());
        if (navigation_.Current() == Page::General) bottom = UserDataEntryTop() + GeneralDetailRowHeight;
        if (navigation_.Current() == Page::About) bottom = AboutSystemRowsTop + 2 * AboutRowHeight;
        return std::max(0.0f, bottom + 12.0f - PageHeight());
    }

    bool UpdateEnabled(int row) const {
        if (updates_.Installing()) return false;
        if (row == NotifyRow) return true;
        if (updates_.checking || updates_.Cancelling()) return false;
        if (updates_.Downloading()) return row == CancelRow;
        if (updates_.Ready()) return row == InstallRow;
        return row == CheckRow || (row == DownloadRow && updates_.Available());
    }

    float UpdateFooterTop() const {
        return updates_.Available() ? UpdateActionsTop : UpdateStatusTop;
    }

    // Keep Cancel away from Install, even if a transfer completes during a click.
    D2D1_RECT_F UpdateBounds(int row, float left, float right) const {
        const float center = UpdateFooterTop() + 23.f;
        if (row == NotifyRow) return D2D1::RectF(left, center + 33.5f, right, center + 87.5f);
        if (row == CancelRow) return D2D1::RectF(left + 10, center - 13, left + 130, center + 13);
        if (row == CheckRow) {
            const float edge = right - (updates_.Available() ? 158.f : 10.f);
            return D2D1::RectF(edge - 90, center - 13, edge, center + 13);
        }
        return D2D1::RectF(right - 150, center - 13, right - 10, center + 13);
    }

    int ContentRowAt(float x, float y) const {
        if (y < ToolbarHeight) return -1;
        y += pageScroll_;
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float right = client.right * 96.0f / Dpi() - 20.5f;
        if (x < SidebarDip() + 21.0f || x > right) return -1;
        if (navigation_.Current() == Page::General) {
            if (y >= GeneralRowsTop && y < GeneralRowsTop + 3 * GeneralRowHeight)
                return static_cast<int>((y - GeneralRowsTop) / GeneralRowHeight);
            if (applicationSettings_ && !applicationSettingsBusy_ &&
                lume::remake::HitGroupReset(right, GeneralOptionsHeadingTop, textRenderingLanguage_, x, y)) return 3;
            if (y >= GeneralOptionsTop && y < GeneralOptionsTop + GeneralPreferenceRowHeight) return 4;
            if (y >= GeneralStartupTop && y < GeneralStartupTop + GeneralStartupHeight) return 5;
            if (y >= GeneralLocationTop && y < GeneralOptionsBottom) return 6;
            const float entry = MaterialEntryTop();
            if (y >= entry && y < entry + GeneralDetailRowHeight) return 7;
            const float data = UserDataEntryTop();
            if (y >= data && y < data + GeneralDetailRowHeight) return 8;
            return -1;
        }
        if (navigation_.Current() == Page::Updates) {
            for (const auto row : UpdateFocusOrder) {
                if (!UpdateEnabled(row)) continue;
                const auto r = UpdateBounds(row, SidebarDip() + 21.f, right);
                if (x >= r.left && x <= r.right && y >= r.top && y < r.bottom) return row;
            }
            return -1;
        }
        if (navigation_.Current() != Page::Account || !CanAct()) return -1;
        for (int i = 0; i < (accountSignedIn_ ? static_cast<int>(SignedInRows.size()) : 1); ++i) {
            if (y >= RowTop(i) && y < RowTop(i) + AccountRowHeight) return i;
        }
        return -1;
    }

    void OpenLanguageMenu() {
        if (languagePopupOpen_ || !applicationSettings_ || applicationSettingsBusy_) return;
        FinishPageTransition();
        UpdateWindow(hwnd_);
        const auto bounds = Bounds();
        RECT anchor{DipToPixelInt(bounds.right - 145.f, Dpi()),
            DipToPixelInt(GeneralOptionsTop - pageScroll_, Dpi()),
            DipToPixelInt(bounds.right, Dpi()),
            DipToPixelInt(GeneralOptionsTop + GeneralPreferenceRowHeight - pageScroll_, Dpi())};
        MapWindowPoints(hwnd_, nullptr, reinterpret_cast<POINT*>(&anchor), 2);
        std::vector<std::wstring> options;
        int selected = 0;
        for (std::size_t index = 0; index < LanguageNames.size(); ++index) {
            options.emplace_back(LanguageNames[index]);
            if (applicationSettingsPreferences_.language == LanguageCodes[index])
                selected = static_cast<int>(index);
        }
        languagePopupOpen_ = true;
        const int selection = lume::remake::TrackChoiceMenu(hwnd_, anchor, options, selected, textRenderingLanguage_);
        languagePopupOpen_ = false;
        if (IsWindow(hwnd_) && navigation_.Current() == Page::General &&
            selection >= 0 && selection < static_cast<int>(LanguageCodes.size()))
            SetLanguage(LanguageCodes[static_cast<std::size_t>(selection)]);
    }

    void SetLanguage(const char* language) {
        if (!applicationSettings_ || applicationSettingsBusy_ || !language) return;
        lume::ui::ApplicationSettingsPageCommand command;
        command.action = lume::ui::ApplicationSettingsAction::Language;
        command.language = language;
        languagePopupOpen_ = false;
        focusedRow_ = -1;
        applicationSettings_->HandlePage(command, hwnd_);
        RefreshApplicationSettings();
    }

    void SetAutostart(bool enabled) {
        if (!applicationSettings_ || applicationSettingsBusy_) return;
        if (!startupUpgradeError.empty()) {
            startupUpgradeError = lume::remake::PrepareStartupUpgrade(
                lume::platform::windows::ApplicationSettingsExecutablePath(), enabled).error;
            if (!startupUpgradeError.empty()) {
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
        lume::ui::ApplicationSettingsPageCommand command;
        command.action = lume::ui::ApplicationSettingsAction::Autostart;
        command.flag = enabled;
        applicationSettings_->HandlePage(command, hwnd_);
        RefreshApplicationSettings();
    }

    bool SavePerformance(const lume::remake::PerformancePage::Settings& settings) {
        if (!applicationSettings_ || applicationSettingsBusy_ || applicationSettings_->HasWork()) return false;
        lume::ui::ApplicationSettingsPageCommand command;
        command.action = lume::ui::ApplicationSettingsAction::PerformanceSettings;
        command.performanceSettings = settings;
        if (!applicationSettings_->HandlePage(command, hwnd_) || !applicationSettings_->HasWork()) return false;
        applicationSettingsBusy_ = savingPerformance_ = true;
        performancePage_.SetStatus(true);
        return true;
    }

    std::wstring LanguageName() const {
        for (std::size_t index = 0; index < LanguageCodes.size(); ++index) {
            if (applicationSettingsPreferences_.language == LanguageCodes[index])
                return LanguageNames[index];
        }
        return LanguageNames[0];
    }

    std::wstring ApplicationSettingsErrorMessage() const {
        if (!startupUpgradeError.empty()) return Tr(labels::StartupMigrationFailed);
        if (applicationSettingsError_.empty() && startupDisabled_ && applicationSettingsPreferences_.autostart)
            return Tr(labels::StartupDisabled);
        if (applicationSettingsError_.empty() || applicationSettingsError_ == "cancelled") return {};
        if (applicationSettingsError_ == "autostart-conflict")
            return Tr(labels::StartupConflict);
        if (applicationSettingsError_ == "autostart-read")
            return Tr(labels::StartupReadFailed);
        if (applicationSettingsError_ == "autostart-rollback" || applicationSettingsError_ == "autostart-write")
            return Tr(labels::StartupSaveFailed);
        if (applicationSettingsError_ == "autostart-command")
            return Tr(labels::StartupPathFailed);
        if (applicationSettingsError_ == "preferences-save")
            return Tr(labels::SettingsSaveFailed);
        if (applicationSettingsError_ == "language-invalid")
            return Tr(labels::InvalidLanguage);
        if (applicationSettingsError_ == "busy") return Tr(labels::SettingsBusy);
        return Tr(labels::SettingsUnavailable);
    }

    void StartNameEdit(float center, const std::wstring& value, lume::remake::InlineNameEditor::Save save) {
        FinishPageTransition();
        pageScroll_ = std::clamp(pageScroll_, std::max(0.f, center + 20.f - PageHeight()),
            std::max(0.f, center - ToolbarHeight - 20.f));
        if (!nameEditor_.Begin(hwnd_, center, value, std::move(save), Bounds(), searchFont_, searchLineHeight_, layered_)) {
            if (activePage_) activePage_->SetError(true);
            else accountError_ = labels::AccountUnavailable;
        }
    }

    void EditIslandNumber(float center, int current, int low, int high, lume::remake::SettingsRows::Commit commit) {
        FinishPageTransition();
        const auto value = std::to_wstring(current);
        const auto range = std::to_wstring(low) + L"–" + std::to_wstring(high);
        numericError_ = std::wstring(Tr({L"请输入整数：", L"請輸入整數：", L"Enter a whole number: "})) + range;
        const auto save = [this,current,low,high,commit=std::move(commit)](const std::wstring& text) -> labels::Text {
            const auto message = numericError_.c_str();
            const labels::Text invalid{message, message, message};
            if (text.empty() || text.size()>4 || text.find_first_not_of(L"0123456789")!=std::wstring::npos) return invalid;
            const int next = std::stoi(text);
            if (next < low || next > high) return invalid;
            if (next == current) return labels::Empty;
            if (!commit(next)) return labels::SettingsSaveFailed;
            islandFeaturesPage_.Refresh(textRenderingLanguage_);
            RefreshPage();
            return labels::Empty;
        };
        pageScroll_=std::clamp(pageScroll_,std::max(0.f,center+20.f-PageHeight()),std::max(0.f,center-ToolbarHeight-20.f));
        if (!nameEditor_.Begin(hwnd_,center,value,save,Bounds(),searchFont_,searchLineHeight_,layered_,true))
            islandFeaturesPage_.SetError(true);
    }

    void EditOrganizerName(float center) {
        const auto state = desktopWidgets_.State(Widget::Organizer);
        const auto id = state.value("selectedCollectionId", "");
        const auto original = state.value("title", "");
        if (id.empty()) return;
        StartNameEdit(center, lume::account::Wide(original), [this, id, original](const std::wstring& value) {
            try {
                const auto title = lume::organizer::SanitizeTitle(lume::account::Utf8(value));
                if (!title) return labels::InvalidOrganizerName;
                if (!desktopWidgets_.RenameOrganizer(id, original, lume::account::Wide(*title)))
                    return labels::SettingsSaveFailed;
            } catch (...) { return labels::InvalidOrganizerName; }
            if (activePage_) activePage_->Refresh(textRenderingLanguage_);
            return labels::Empty;
        });
    }

    void ActivateAccountRow(int index) {
        if (index < 0 || index >= (accountSignedIn_ ? static_cast<int>(SignedInRows.size()) : 1) || !CanAct()) return;
        if (!accountSession_) { InitializeAccount(); return; }
        if (accountSignedIn_ && index == MembershipRow) {
            UpdateAccountState(accountSession_->MembershipState());
            membership_.Show(hwnd_, instance_, textRenderingLanguage_, accountDisplayName_, accountVip_ && accountVipExpiry_.empty(),
                [this](const lume::ui::AccountPageCommand& command) {
                    if (accountSession_ && accountSignedIn_) accountSession_->HandlePage(command, hwnd_);
                }, accountVip_, accountVipExpiry_);
            return;
        }
        const auto action = accountSignedIn_ ? SignedInRows[index].action : LoginRow().action;
        if (action == AccountAction::UpdateName) {
            accountError_ = labels::Empty;
            StartNameEdit(RowTop(index) + AccountRowHeight / 2, accountDisplayName_,
                [this, original = accountDisplayName_](const std::wstring& text) {
                    if (!accountSession_ || !accountSignedIn_ || accountBusy_ || original != accountDisplayName_)
                        return labels::AccountUnavailable;
                    std::string name;
                    try { name = lume::account::NormalizeName(lume::account::Utf8(text)); }
                    catch (...) { return labels::InvalidName; }
                    if (name == lume::account::Utf8(original)) return labels::Empty;
                    pendingAction_ = AccountAction::UpdateName;
                    nameEditor_.Wait();
                    accountSession_->HandlePage({AccountAction::UpdateName, std::move(name)}, hwnd_);
                    return labels::Empty;
                });
            return;
        }
        if (action == AccountAction::CancelLogin) login_.Stop();
        pendingAction_ = action;
        accountSession_->HandlePage({action, {}}, hwnd_);
        if (accountStatus_ != "authorizing") login_.Stop();
    }

    void ActivateContentRow(int row) {
        if (row < 0) return;
        if (navigation_.Current() == Page::Account) {
            ActivateAccountRow(row);
        } else if (navigation_.Current() == Page::General) {
            if (row == 2) OpenNews();
            else if (row < 2) SelectItem(lume::remake::GeneralPages[row]);
            else if (row == 3) {
                if (!applicationSettings_ || applicationSettingsBusy_ || applicationSettings_->HasWork()) return;
                applicationSettings_->HandlePage({lume::ui::ApplicationSettingsAction::ResetLanguageAndAutostart}, hwnd_);
                RefreshApplicationSettings();
            } else if (row == 4) OpenLanguageMenu();
            else if (row == 5) SetAutostart(!applicationSettingsPreferences_.autostart);
            else if (row == 6) SelectItem(Page::Location);
            else if (row == 7) SelectItem(Page::Materials);
            else if (row == 8) SelectItem(Page::UserData);
        } else if (navigation_.Current() == Page::Updates) {
            if (!UpdateEnabled(row)) return;
            switch (row) {
            case CheckRow: updates_.Check(); break;
            case NotifyRow: updates_.Toggle(false); break;
            case DownloadRow: updates_.Download(); break;
            case CancelRow: updates_.CancelDownload(); break;
            case InstallRow: updates_.Install(); break;
            }
            if (!UpdateEnabled(focusedRow_)) focusedRow_ = -1;
            updates_.SetNoticeSchedule(island_.UpdateNoticesEnabled());
            if (!updates_.ShowReminder()) ClearUpdateInteraction();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    bool HandleContentKey(WPARAM key) {
        if (wallpaperSearchEdit_) {
            if (key == VK_ESCAPE && !wallpaperPage_.Query().empty()) {
                SetWindowTextW(wallpaperSearchEdit_, L"");
                return true;
            }
            if (key == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000) && !(GetKeyState(VK_CONTROL) & 0x8000)) {
                SetFocus(wallpaperSearchEdit_);
                return true;
            }
        }
        if (activePage_ == &wallpaperPage_ && (key == VK_ESCAPE || key == VK_BACK)) {
            if (wallpaperPage_.DismissOverlay()) {
                RefreshPage();
                return true;
            }
            ExitWallpaper();
            return true;
        }
        if ((activePage_ == &islandWidgetsPage_ || activePage_ == &wallpaperSettingsPage_) &&
            activePage_->Dragging() && key != VK_ESCAPE)
            return true;
        if (key != VK_ESCAPE) FinishPageTransition();
        if (activePage_ != &wallpaperPage_ && !languagePopupOpen_ && (key == VK_NEXT || key == VK_PRIOR) && MaxPageScroll() > 0) {
            pageScroll_ = key == VK_NEXT ? MaxPageScroll() : 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return true;
        }
        if (activePage_) {
            if (key == VK_ESCAPE && !activePage_->Dragging() && Section(navigation_.Current()) != navigation_.Current()) {
                GoBack();
                return true;
            }
            if (!activePage_->Key(hwnd_, Bounds(), key, pageScroll_)) return false;
            RefreshPage();
            return true;
        }
        const int count = navigation_.Current() == Page::Account ? (accountSignedIn_ ? static_cast<int>(SignedInRows.size()) : 1) :
            navigation_.Current() == Page::General ? 9 : 0;
        if (key == VK_ESCAPE && Section(navigation_.Current()) != navigation_.Current() && focusedRow_ < 0) {
            GoBack();
        } else if (navigation_.Current() == Page::About) {
            return false;
        } else if (key == VK_ESCAPE && navigation_.Current() == Page::Account && accountStatus_ == "authorizing" && login_.Active()) {
            ActivateAccountRow(0);
        } else if (key == VK_ESCAPE && focusedRow_ >= 0) {
            focusedRow_ = -1;
        } else if (key == VK_DOWN || key == VK_UP || key == VK_TAB) {
            const bool reverse = key == VK_UP || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            if (navigation_.Current() == Page::Updates) {
                auto it = std::find(UpdateFocusOrder.begin(), UpdateFocusOrder.end(), focusedRow_);
                focusedRow_ = -1;
                for (std::size_t n = 0; n < UpdateFocusOrder.size(); ++n) {
                    if (reverse) it = (it == UpdateFocusOrder.begin() ? UpdateFocusOrder.end() : it) - 1;
                    else if (it == UpdateFocusOrder.end() || ++it == UpdateFocusOrder.end()) it = UpdateFocusOrder.begin();
                    if (UpdateEnabled(*it)) { focusedRow_ = *it; break; }
                }
            } else if (count) {
                focusedRow_ = reverse ? (focusedRow_ <= 0 ? count - 1 : focusedRow_ - 1) : (focusedRow_ + 1) % count;
            }
            if (navigation_.Current() == Page::General) {
                const float tops[]{GeneralRowsTop, GeneralRowsTop + GeneralRowHeight,
                    GeneralRowsTop + 2 * GeneralRowHeight, GeneralOptionsHeadingTop,
                    GeneralOptionsTop, GeneralStartupTop, GeneralLocationTop, MaterialEntryTop(), UserDataEntryTop()};
                const float top = tops[focusedRow_];
                const float height = focusedRow_ == 3 ? 25.f :
                    focusedRow_ >= 7 ? GeneralDetailRowHeight : GeneralPreferenceRowHeight;
                const float above = top - ToolbarHeight - 6.f;
                const float below = top + height + 10.f - PageHeight();
                pageScroll_ = focusedRow_ == 0 ? 0.f :
                    std::clamp(std::min(above, std::max(pageScroll_, below)), 0.f, MaxPageScroll());
            }
        } else if ((key == VK_RETURN || key == VK_SPACE) && focusedRow_ >= 0) {
            ActivateContentRow(focusedRow_);
        } else return false;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    void PaintAccountPage(float width, float sidebar) {
        const Palette palette;
        const float left = sidebar + 21.0f;
        const float right = width - 20.5f;
        if (right <= left) return;
        const float centerX = (left + right) * 0.5f;
        DrawAvatar(centerX, 116.5f, 40.0f, palette);
        const auto heading = std::wstring(AccountHeading());
        const float badgeSpace = accountVip_ ? lume::remake::membership::BadgeWidth + 9.f : 0.f;
        const float nameWidth = std::min(ui_.TextWidth(heading, ui_.profileName.Get()), right - left - badgeSpace);
        const float nameLeft = centerX - (nameWidth + badgeSpace) / 2;
        ui_.Text(heading.c_str(), ui_.profileName.Get(),
            nameLeft, 164.5f, nameLeft + nameWidth, 190.5f, palette.text);
        if (accountVip_) lume::remake::membership::Badge(ui_, nameLeft + nameWidth + 9.f, 168.f);

        if (accountVip_) {
            const auto text = lume::remake::membership::Status(true, accountVipExpiry_, textRenderingLanguage_);
            ui_.Text(text.c_str(), ui_.noteCentered.Get(), left, 192.0f, right, 214.0f, D2D1::ColorF(0x9C630B));
        }
        const int count = accountSignedIn_ ? static_cast<int>(SignedInRows.size()) : 1;
        ui_.FillRoundRect(left, AccountCardTop, right, AccountCardTop + (accountSignedIn_ ? 3 : 1) * AccountRowHeight,
            11.0f, palette.card);
        if (accountSignedIn_) {
            ui_.FillRect(left + 10.0f, RowTop(1), right - 10.0f, RowTop(1) + 0.75f, palette.divider);
            ui_.FillRect(left + 10.0f, RowTop(MembershipRow), right - 10.0f, RowTop(MembershipRow) + 0.75f, palette.divider);
            ui_.FillRoundRect(left, LogoutTop, right, LogoutTop + AccountRowHeight, 11.0f, palette.card);
        }
        for (int i = 0; i < count; ++i) {
            const auto row = accountSignedIn_ ? SignedInRows[i] : LoginRow();
            const float top = RowTop(i), bottom = top + AccountRowHeight, middle = (top + bottom) * 0.5f;
            if (i == focusedRow_ && GetFocus() == hwnd_)
                ui_.DrawRoundRect(left + 1, top + 1, right - 1, bottom - 1, 10.0f, palette.selected, 1.5f);
            ui_.FillRoundRect(left + 10.0f, middle - 11.0f, left + 32.0f, middle + 11.0f, 5.3f, row.iconColor);
            const wchar_t glyph[] = {row.glyph, L'\0'};
            ui_.Text(glyph, ui_.accountGlyph.Get(), left + 10.0f, middle - 11.0f,
                left + 32.0f, middle + 11.0f, palette.white);
            ui_.Text(Tr(row.title), ui_.body.Get(), left + 42.0f, top, right - 42.0f, bottom,
                CanAct() ? palette.text : palette.secondary);
            if (accountSignedIn_ && accountBusy_ && pendingAction_ == row.action) {
                ui_.Text(Tr(labels::Saving), ui_.detail.Get(), left + 110.0f, top, right - 30.0f, bottom, palette.secondary);
            } else if (row.action == AccountAction::UpdateName) {
                ui_.EditableValue(accountDisplayName_.c_str(), left, right, middle);
            } else if (row.action == AccountAction::ChooseAvatar) {
                DrawAvatar(right - 43.0f, middle, 15.0f, palette);
            }
            if (row.action != AccountAction::UpdateName)
                ui_.DrawChevron(right - 13.0f, middle, false, CanAct(), palette);
        }
        if (*Tr(accountError_)) {
            const float top = RowTop(count - 1) + AccountRowHeight + 4.0f;
            ui_.Text(Tr(accountError_), ui_.centered.Get(), left, top, right, top + 26.0f,
                accountReconnect_ ? palette.secondary : D2D1::ColorF(0xC6342B));
        }
    }

    void PaintFocus(int index, float left, float top, float right, float bottom) {
        if (focusedRow_ == index && GetFocus() == hwnd_)
            ui_.DrawRoundRect(left + 1, top + 1, right - 1, bottom - 1, 10, Palette{}.selected, 1.5f);
    }

    void PaintGeneral(float left, float right) {
        const Palette palette;
        const float cx = (left + right) / 2;
        const auto card = D2D1::ColorF(0xF7F7F7);
        ui_.FillRoundRect(left, GeneralTop, right, GeneralTop + GeneralHeroHeight, 11, card);
        DrawGeneralIcon(ui_.target.Get(), GeneralIcon::Gear, cx - 22, GeneralTop + 12, 44);
        ui_.Text(Tr(labels::General), ui_.hero.Get(), left, GeneralTop + 60, right, GeneralTop + 88, palette.text);
        ui_.Text(Tr(labels::GeneralDescription), ui_.noteCentered.Get(),
            left + 30, GeneralTop + 85, right - 30, GeneralTop + 117, D2D1::ColorF(0x000000, 0.5f));

        ui_.FillRoundRect(left, GeneralRowsTop, right, GeneralRowsTop + 3 * GeneralRowHeight, 11, card);
        for (int i = 0; i < 3; ++i) {
            const float y = GeneralRowsTop + i * GeneralRowHeight;
            const float center = y + GeneralRowHeight / 2;
            if (i) ui_.Divider(left, y, right);
            DrawGeneralIcon(ui_.target.Get(), GeneralIcons[i], left + 10, center - 11, 22);
            ui_.Text(Tr(GeneralTitles[i]), ui_.body.Get(), left + 42, y, right - 32, y + GeneralRowHeight, palette.text);
            ui_.Disclosure(right, center);
            PaintFocus(i, left, y, right, y + GeneralRowHeight);
        }

        lume::remake::PaintGroupHeading(ui_, labels::Preferences, left + 2, right, GeneralOptionsHeadingTop,
            textRenderingLanguage_, true, focusedRow_ == 3 && GetFocus() == hwnd_,
            applicationSettings_ && !applicationSettingsBusy_);

        ui_.FillRoundRect(left, GeneralOptionsTop, right, GeneralOptionsBottom, 11.0f, card);
        ui_.Text(Tr(labels::Language), ui_.body.Get(), left + 10.0f, GeneralOptionsTop,
            right - 150.0f, GeneralOptionsTop + GeneralPreferenceRowHeight,
            applicationSettingsBusy_ ? palette.secondary : palette.text);
        const float languagePillRight = right - 10.0f;
        const float languagePillLeft = languagePillRight - 120.0f;
        const float languagePillTop = GeneralOptionsTop + (GeneralPreferenceRowHeight - 25.f) / 2;
        ui_.FillRoundRect(languagePillLeft, languagePillTop, languagePillRight,
            languagePillTop + 25.0f, 8.0f, D2D1::ColorF(0xE9E9EB));
        ui_.Text(LanguageName().c_str(), ui_.detail.Get(), languagePillLeft + 8.0f,
            languagePillTop, languagePillRight - 23.0f, languagePillTop + 25.0f,
            applicationSettingsBusy_ ? palette.secondary : palette.text);
        ui_.DrawChevron(languagePillRight - 12.0f, languagePillTop + 12.5f, false,
            !applicationSettingsBusy_, palette);
        PaintFocus(4, left, GeneralOptionsTop, right,
            GeneralOptionsTop + GeneralPreferenceRowHeight);

        ui_.Divider(left, GeneralStartupTop, right);
        ui_.Text(Tr(labels::Startup), ui_.body.Get(), left + 10.0f, GeneralStartupTop,
            right - 60.0f, GeneralStartupTop + GeneralStartupHeight,
            applicationSettingsBusy_ ? palette.secondary : palette.text);
        ui_.Toggle(right, GeneralStartupTop + GeneralStartupHeight / 2,
            applicationSettingsPreferences_.autostart, applicationSettingsBusy_, 0x1001);
        PaintFocus(5, left, GeneralStartupTop, right,
            GeneralStartupTop + GeneralStartupHeight);

        ui_.Divider(left, GeneralLocationTop, right);
        ui_.Text(Tr(labels::Location), ui_.body.Get(), left + 10.f, GeneralLocationTop,
            left + 125.f, GeneralOptionsBottom, palette.text);
        const auto place = lume::remake::LocationPage::DisplayName(desktopWidgets_.WeatherCity(), textRenderingLanguage_);
        ui_.Text(place.c_str(), ui_.detail.Get(), left + 130.f, GeneralLocationTop, right - 30.f,
            GeneralOptionsBottom, palette.secondary);
        ui_.Disclosure(right, GeneralLocationTop + GeneralPreferenceRowHeight / 2);
        PaintFocus(6, left, GeneralLocationTop, right, GeneralOptionsBottom);

        const auto error = ApplicationSettingsErrorMessage();
        if (!error.empty()) {
            ui_.Text(error.c_str(), ui_.note.Get(), left + 2.0f,
                GeneralOptionsBottom + 3.0f, right - 2.0f,
                GeneralOptionsBottom + 24.0f, D2D1::ColorF(0xC6342B));
        }
        const auto detail = [&](int row, float entry, labels::Text heading, labels::Text title) {
            const float bottom = entry + GeneralDetailRowHeight;
            lume::remake::PaintGroupHeading(ui_, heading, left + 2, right, entry - GeneralHeadingHeight,
                textRenderingLanguage_, false, false);
            ui_.FillRoundRect(left, entry, right, bottom, 11, card);
            ui_.Text(Tr(title), ui_.body.Get(), left + 10, entry, right - 32, bottom, palette.text);
            ui_.Disclosure(right, (entry + bottom) / 2);
            PaintFocus(row, left, entry, right, bottom);
        };
        detail(7, MaterialEntryTop(), labels::Materials, labels::Materials);
        detail(8, UserDataEntryTop(), labels::UserSettings, labels::UserData);
    }

    void PaintAboutRow(const wchar_t* label, const std::wstring& value,
        float left, float top, float right) {
        const Palette palette;
        ui_.Text(label, ui_.body.Get(), left + 10.0f, top,
            left + 116.0f, top + AboutRowHeight, palette.text);
        const std::wstring displayValue = value.empty() ? L"—" : value;
        ui_.Text(displayValue.c_str(), ui_.detail.Get(), left + 114.0f, top,
            right - 10.0f, top + AboutRowHeight, palette.secondary);
    }

    void PaintAbout(float left, float right) {
        const Palette palette;
        const float centerX = (left + right) * 0.5f;
        const auto card = D2D1::ColorF(0xF7F7F8);
        ui_.FillRoundRect(left, GeneralTop, right, GeneralTop + AboutDeviceCardHeight,
            11.0f, card);
        DrawGeneralIcon(ui_.target.Get(), GeneralIcon::Computer,
            centerX - AboutComputerIconSize / 2, GeneralTop + (AboutDeviceCardHeight - AboutComputerIconSize) / 2,
            AboutComputerIconSize);

        ui_.FillRoundRect(left, AboutDeviceRowsTop, right,
            AboutDeviceRowsTop + 4.0f * AboutRowHeight, 11.0f, card);
        PaintAboutRow(Tr(labels::DeviceName), aboutInfo_.computer, left, AboutDeviceRowsTop, right);
        ui_.Divider(left, AboutDeviceRowsTop + AboutRowHeight, right);
        PaintAboutRow(Tr(labels::Processor), aboutInfo_.cpu, left,
            AboutDeviceRowsTop + AboutRowHeight, right);
        ui_.Divider(left, AboutDeviceRowsTop + 2.0f * AboutRowHeight, right);
        PaintAboutRow(Tr(labels::Memory), aboutInfo_.ram, left,
            AboutDeviceRowsTop + 2.0f * AboutRowHeight, right);
        ui_.Divider(left, AboutDeviceRowsTop + 3.0f * AboutRowHeight, right);
        PaintAboutRow(Tr(labels::Graphics), aboutInfo_.gpu, left,
            AboutDeviceRowsTop + 3.0f * AboutRowHeight, right);

        ui_.Text(Tr(labels::System), ui_.semibold.Get(), left + 2.0f, AboutSystemHeadingTop,
            right - 2.0f, AboutSystemRowsTop, palette.text);
        ui_.FillRoundRect(left, AboutSystemRowsTop, right,
            AboutSystemRowsTop + 2.0f * AboutRowHeight, 11.0f, card);
        PaintAboutRow(Tr(labels::WindowsVersion), aboutInfo_.windows, left, AboutSystemRowsTop, right);
        ui_.Divider(left, AboutSystemRowsTop + AboutRowHeight, right);
        PaintAboutRow(Tr(labels::BuildNumber), aboutInfo_.build, left,
            AboutSystemRowsTop + AboutRowHeight, right);
    }

    void PaintUpdates(float left, float right) {
        const Palette palette;
        const auto card = D2D1::ColorF(0xF7F7F7);
        const float bottom = UpdateFooterTop() + 46.f;
        ui_.Text(WindowTitle, ui_.semibold.Get(), left + 10, GeneralTop, right - 10, GeneralTop + 18, palette.text);
        ui_.FillRoundRect(left, VersionsTop, right, bottom, 11, card);
        for (int i = 0; i < 2; ++i) {
            const float y = VersionsTop + i * VersionRowHeight;
            ui_.Text(Tr(i == 0 ? labels::InstalledVersion : labels::LatestVersion), ui_.body.Get(),
                left + 10, y, left + 130, y + VersionRowHeight, palette.text);
            const auto latest = updates_.latest.empty() ? Tr(updates_.latestLabel) : updates_.latest.c_str();
            ui_.Text(i == 0 ? updates_.installed.c_str() : latest, ui_.detail.Get(),
                left + 130, y, right - 10, y + VersionRowHeight, palette.secondary);
            ui_.Divider(left, y + VersionRowHeight, right);
        }
        const auto button = [&](UpdateRow row, labels::Text label) {
            const auto r = UpdateBounds(row, left, right);
            const bool enabled = UpdateEnabled(row);
            const bool primary = enabled && (row == DownloadRow || row == InstallRow);
            ui_.FillRoundRect(r.left, r.top, r.right, r.bottom, 13, primary ? palette.selected : D2D1::ColorF(0xE6E6E6));
            ui_.Text(Tr(label), ui_.button.Get(), r.left, r.top, r.right, r.bottom,
                !enabled ? palette.secondary : primary ? palette.white : palette.text);
            if (enabled) PaintFocus(row, r.left - 3, r.top - 3, r.right + 3, r.bottom + 3);
        };
        const auto statusColor = updates_.Failed() ? D2D1::ColorF(0xBD342D) : palette.secondary;
        if (!updates_.Available()) {
            ui_.Text(Tr(updates_.status), ui_.body.Get(), left + 10, UpdateStatusTop, right - 108, bottom, statusColor);
        } else {
            const float center = UpdateActionsTop + 23.f;
            const auto tenths = (updates_.SizeBytes() + 50000) / 100000;
            auto size = std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10) + L" MB";
            ui_.Text(Tr(updates_.status), ui_.note.Get(), left + 10, UpdateStatusTop + 10, right - 10,
                UpdateActionsTop, statusColor);
            ui_.Divider(left, UpdateActionsTop, right);
            if (updates_.Downloading()) {
                button(CancelRow, labels::CancelUpdate);
                const float start = left + 146, end = right - 10;
                const int percent = std::clamp(updates_.Progress(), 0, 100);
                const auto caption = std::to_wstring(percent) + L"%  ·  " + size;
                ui_.Text(caption.c_str(), ui_.detail.Get(), start, center - 15, end, center + 3, palette.text);
                ui_.FillRoundRect(start, center + 7, end, center + 11, 2, palette.divider);
                if (percent > 0) ui_.FillRoundRect(start, center + 7, start + (end - start) * percent / 100.f,
                    center + 11, 2, palette.selected);
            } else {
                ui_.Text(size.c_str(), ui_.body.Get(), left + 10, UpdateActionsTop, right - 252, bottom, palette.secondary);
                if (updates_.Ready() || updates_.Installing()) button(InstallRow, labels::InstallUpdate);
                else button(DownloadRow, updates_.Failed() ? labels::RetryUpdateDownload : labels::DownloadUpdate);
            }
        }
        if (UpdateEnabled(CheckRow) || updates_.checking)
            button(CheckRow, updates_.checking ? labels::Checking : labels::CheckUpdates);
        const auto pref = UpdateBounds(NotifyRow, left, right);
        ui_.FillRoundRect(left, pref.top, right, pref.bottom, 11, card);
        ui_.Text(Tr(labels::UpdateNotify), ui_.body.Get(), left + 10, pref.top + 8, right - 60, pref.top + 29, palette.text);
        ui_.Text(Tr(labels::NotifyDescription), ui_.note.Get(), left + 10, pref.top + 28, right - 60, pref.bottom, palette.secondary);
        ui_.Toggle(right, (pref.top + pref.bottom) * .5f, updates_.notify, !UpdateEnabled(NotifyRow), 0x2001);
        PaintFocus(NotifyRow, left, pref.top, right, pref.bottom);
        ui_.Text(Tr(labels::UpdateInstallHint), ui_.note.Get(), left + 10, pref.bottom + 9, right - 10, pref.bottom + 65, palette.secondary);
    }

    void PaintPage(float width, float sidebar) {
        const float left = sidebar + 21.0f, right = width - 20.5f;
        if (right <= left) return;
        if (activePage_ == &wallpaperSettingsPage_) {
            const auto destination = wallpaperWindow_.DestinationWidth();
            const float target = destination ? destination * 96.f / Dpi() : width;
            wallpaperSettingsPage_.SetCoverViewport(target - SidebarWidthFor(target) - 41.5f,
                wallpaperPage_.Parked() ? &wallpaperPage_.Covers() : nullptr);
        }
        if (activePage_) activePage_->Paint(ui_, Bounds(), GetFocus() == hwnd_);
        else if (navigation_.Current() == Page::Account) PaintAccountPage(width, sidebar);
        else if (navigation_.Current() == Page::General) PaintGeneral(left, right);
        else if (navigation_.Current() == Page::Updates) PaintUpdates(left, right);
        else if (navigation_.Current() == Page::About) PaintAbout(left, right);
    }

    void UseSystemCorners() {
        nameEditor_.Cancel();
        searchSurface_.OnMessage(searchEdit_, WM_SHOWWINDOW, FALSE);
        if (wallpaperSearchEdit_) wallpaperSearchSurface_.OnMessage(wallpaperSearchEdit_, WM_SHOWWINDOW, FALSE);
        ResetRenderTarget();
        const auto style = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
        layered_ = false;
        const auto preference = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void FinishPageTransition() {
        pageTransition_.Snap(1.f);
        outgoingPage_.Reset();
    }

    void RefreshMotionPreference() {
        BOOL enabled = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
        animationsEnabled_ = enabled != FALSE;
        if (activePage_) activePage_->SetAnimationsEnabled(animationsEnabled_);
        if (!animationsEnabled_) {
            tour_.Snap();
            wallpaperWindow_.Finish(hwnd_);
            FinishPageTransition();
            navigationTop_.Snap(navigationTop_.Target());
            navigationHeight_.Snap(navigationHeight_.Target());
            navigationOpacity_.Snap(navigationOpacity_.Target());
            if (activePage_) activePage_->SnapAnimations();
        }
    }

    ComPtr<ID2D1Bitmap> CapturePage(float fromTop) {
        if (tour_.Active() || !animationsEnabled_ || !layered_ || !IsWindowVisible(hwnd_) ||
            IsIconic(hwnd_) || !ui_.target || !surface_.Pixels()) return {};
        const UINT dpi = Dpi();
        const int left = DipToPixelInt(SidebarDip(), dpi);
        const int top = DipToPixelInt(fromTop, dpi);
        const int width = static_cast<int>(surface_.Width()) - left;
        const int height = static_cast<int>(surface_.Height()) - top;
        if (width <= 0 || height <= 0) return {};
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi), static_cast<float>(dpi));
        const auto* pixels = surface_.Pixels() + static_cast<std::size_t>(top) * surface_.Width() + left;
        ComPtr<ID2D1Bitmap> image;
        if (FAILED(ui_.target->CreateBitmap(
                D2D1::SizeU(static_cast<UINT>(width), static_cast<UINT>(height)),
                pixels, surface_.Width() * 4, properties, image.GetAddressOf()))) return {};
        return image;
    }

    void StartPageTransition(int direction) {
        pageTransition_.Snap(1.f);
        outgoingPage_ = CapturePage(ToolbarHeight);
        if (!outgoingPage_) return;
        pageDirection_ = direction < 0 ? -1.f : 1.f;
        pageTransition_.Snap(0.f);
        pageTransition_.Retarget(1.f, MotionValue::Clock::now(), MotionValue::Duration(240));
    }

    void UpdateAnimationTimer() {
        const bool moving = IsWindowVisible(hwnd_) && !IsIconic(hwnd_) && animationsEnabled_ &&
            (tour_.Moving(frameTime_) || wallpaperWindow_.Moving() || pageTransition_.Active(frameTime_) || navigationTop_.Active(frameTime_) ||
             navigationHeight_.Active(frameTime_) || navigationOpacity_.Active(frameTime_) ||
             windowButtonHover_.Active(frameTime_) || updateHover_.Active(frameTime_) || ui_.HasAnimations(frameTime_) ||
             (activePage_ && activePage_->HasAnimations(frameTime_)));
        if (moving && !animationTimerRunning_)
            animationTimerRunning_ = SetTimer(hwnd_, AnimationTimer, 15, nullptr) != 0;
        if (!moving && animationTimerRunning_) {
            KillTimer(hwnd_, AnimationTimer);
            animationTimerRunning_ = false;
        }
    }

    void Paint() {
        RECT client{};
        GetClientRect(hwnd_, &client);
        if (client.right <= 0 || client.bottom <= 0) return;
        const UINT dpi = Dpi();
        if ((layered_ && !surface_.EnsureSize(client.right, client.bottom)) ||
            FAILED(ui_.EnsureRenderTarget(hwnd_, dpi, surface_.Dc()))) {
            if (layered_) UseSystemCorners();
            return;
        }
        const D2D1_SIZE_F size = ui_.target->GetSize();
        const float width = size.width;
        const float height = size.height;
        const float sidebar = SidebarDip();
        const Palette palette;
        frameTime_ = MotionValue::Clock::now();
        ui_.BeginFrame(frameTime_, animationsEnabled_, static_cast<std::uint64_t>(navigation_.Current()) + 1);

        D2D1_RECT_F destination{};
        if (tour_.Active() && activePage_!=&wallpaperPage_ && tour_.Current()!=Page::Guide) {
            // Keep space below the highlighted control. At the end of a short page
            // the card can flip above it instead. Re-evaluate on resize and reflow.
            const auto r = TourTarget();
            const float top = r.top+pageScroll_;
            const float extent = r.bottom-r.top;
            const float clearance = Tour::CardHeight(height)+32;
            float desired = std::clamp(top-89.f,0.f,MaxPageScroll());
            if (top-desired+extent+clearance > height && top-desired < clearance) {
                // A compact page can need extra room for the callout even when
                // its ordinary content does not scroll. EndTour restores the limit.
                desired = top >= clearance ? top-clearance : top+extent+clearance-height;
            }
            destination = r;
            destination.top = top-desired;
            destination.bottom = destination.top+extent;
            pageScroll_ = tourScrollFrom_+(desired-tourScrollFrom_)*tour_.Progress(frameTime_);
        }
        ui_.target->BeginDraw();
        ui_.target->Clear(palette.page);
        PaintSettings(width, height, sidebar, palette);
        // Draw hints with the same font fallback and DPI as the page labels.
        // Non-layered windows still use the EDIT's native cue banner.
        const bool sidebarCue = layered_ && searchSurface_.ShowCue(searchEdit_);
        const bool wallpaperCue = layered_ && wallpaperSearchSurface_.ShowCue(wallpaperSearchEdit_);
        const auto cueColor = D2D1::ColorF(0x5E6066);
        ui_.target->SetTransform(D2D1::Matrix3x2F::Identity());
        const auto drawSearchText = [&](HWND edit, const wchar_t* value, D2D1_COLOR_F color) {
            RECT text{};
            SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&text));
            MapWindowPoints(edit, hwnd_, reinterpret_cast<POINT*>(&text), 2);
            const float unit = 96.f / dpi;
            ui_.Text(value, ui_.body.Get(), text.left * unit, text.top * unit, text.right * unit, text.bottom * unit, color);
        };
        if (sidebarCue || (tour_.Active() && !IsWindowVisible(searchEdit_)))
            drawSearchText(searchEdit_, Tr(labels::Search), cueColor);
        if (wallpaperCue || (tour_.Active() && wallpaperSearchEdit_ && !IsWindowVisible(wallpaperSearchEdit_))) {
            const auto& query = wallpaperPage_.Query();
            const bool hint = wallpaperCue || query.empty();
            drawSearchText(wallpaperSearchEdit_, hint ? Tr(labels::wall::Search) : query.c_str(), hint ? cueColor : palette.text);
        }
        if (tour_.Active()) {
            if (activePage_==&wallpaperPage_) destination = TourTarget();
            tour_.Paint(ui_,textRenderingLanguage_,width,height,sidebar,destination,PreviewOnly(),frameTime_);
        }
        if (noticeOpen_) ui_.FillRect(0,0,width,height,D2D1::ColorF(0x11141B,.215f));

        const HRESULT result = ui_.target->EndDraw();
        ui_.EndFrame();
        if (!pageTransition_.Active(frameTime_)) outgoingPage_.Reset();
        if (result == D2DERR_RECREATE_TARGET) {
            ResetRenderTarget();
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (layered_) {
            if (FAILED(result)) { UseSystemCorners(); return; }
            searchSurface_.Draw(searchEdit_, surface_.Dc(), surface_.Pixels(), client.right, client.bottom, sidebarCue);
            nameEditor_.Composite(surface_.Dc(), surface_.Pixels(), client.right, client.bottom);
            if (wallpaperSearchEdit_)
                wallpaperSearchSurface_.Draw(wallpaperSearchEdit_, surface_.Dc(), surface_.Pixels(), client.right, client.bottom, wallpaperCue);
            if (!IsZoomed(hwnd_)) windowCorners_.Apply(surface_.Pixels(), client.right, client.bottom, dpi);
            if (!surface_.PresentFrame(hwnd_)) UseSystemCorners();
        }
        UpdateAnimationTimer();
    }

    void RefreshClockWeather() {
        if(!timeWidget_.NeedsWeather())return;
        const auto reading=desktopWidgets_.IslandWeather();
        lume::clock::Weather value;
        value.available=reading.available;value.failed=reading.failed;value.hasRange=reading.hasRange;
        value.isDay=reading.isDay;value.temperature=reading.temperature;value.low=reading.low;value.high=reading.high;
        value.city=reading.city;value.condition=reading.condition;
        timeWidget_.SetWeather(std::move(value));
    }
    void RequestLocation() {
        if (!desktopWidgets_.WeatherCity().empty()) return;
        locationNotice_ = true;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool HitLocationNotice(float x, float y) const {
        if (!locationNotice_) return false;
        const auto b = Bounds();
        return x >= b.left && x <= b.right && y >= b.height - 65 && y < b.height - 16;
    }

    void PaintLocationNotice(const Palette& palette) {
        const auto b = Bounds();
        const float y = b.height - 40, button = b.right - 132;
        ui_.FillRoundRect(b.left, y - 24, b.right, y + 24, 12, D2D1::ColorF(0xEFF5FF));
        ui_.DrawRoundRect(b.left, y - 24, b.right, y + 24, 12, D2D1::ColorF(0xCCDFFF));
        ui_.Text(Tr(labels::LocationHint), ui_.body.Get(), b.left + 12, y - 18, button - 5, y + 18, palette.text);
        ui_.FillRoundRect(button, y - 14, b.right - 36, y + 14, 8, palette.selected);
        ui_.Text(Tr(labels::ChooseLocation), ui_.centered.Get(), button, y - 14, b.right - 36, y + 14, palette.white);
        ui_.SetBrush(palette.secondary);
        for (float d : {-4.f, 4.f})
            ui_.target->DrawLine({b.right - 22, y - d}, {b.right - 14, y + d}, ui_.brush.Get(), 1.5f);
    }

    void PaintSettings(float width, float height, float sidebar, const Palette& palette) {
        ui_.FillRect(0.0f, 0.0f, sidebar, height, palette.sidebar);
        ui_.FillRect(sidebar - 0.5f, 0.0f, sidebar + 0.5f, height, palette.divider);
        PaintWindowButtons();
        ui_.FillRoundRect(10.0f, SearchTop - 1.0f, sidebar - 10.0f, SearchTop + SearchHeight,
            14.5f, palette.search);
        if (searchFocused_)
            ui_.DrawRoundRect(8.5f, SearchTop - 1.5f, sidebar - 8.5f, SearchTop + SearchHeight + 1.5f,
                15.5f, D2D1::ColorF(0x3478F6, 0.58f), 2.5f);
        DrawSearchIcon(17.0f, SearchTop + 7.0f);
        const float navigationHeight = NavigationHeight(height);
        PaintNavigationSelection(navigationHeight, sidebar);
        if (searchText_.empty()) PaintAccount(palette, sidebar);
        PaintNavigation(navigationHeight, sidebar);
        if (ShowUpdateReminder()) PaintUpdateReminder(height, sidebar, palette);
        if (navigation_.Current()==Page::Guide) return;
        if (activePage_ == &wallpaperPage_) {
            ui_.target->PushAxisAlignedClip(D2D1::RectF(sidebar, 0, width, height), D2D1_ANTIALIAS_MODE_ALIASED);
            wallpaperPage_.SetViewport(sidebar, wallpaperWindow_.Moving());
            wallpaperPage_.Paint(ui_, Bounds(), GetFocus() == hwnd_);
            ui_.target->SetTransform(D2D1::Matrix3x2F::Identity());
            ui_.target->PopAxisAlignedClip();
            return;
        }
        PaintToolbar(sidebar, width);
        ui_.target->PushAxisAlignedClip(D2D1::RectF(sidebar, ToolbarHeight, width, height),
            D2D1_ANTIALIAS_MODE_ALIASED);
        const float progress = pageTransition_.Value(frameTime_);
        const float travel = width - sidebar;
        if (outgoingPage_ && progress < 1.f) {
            const auto outgoingSize = outgoingPage_->GetSize();
            const float x = sidebar - pageDirection_ * travel * progress;
            ui_.target->DrawBitmap(outgoingPage_.Get(),
                D2D1::RectF(x, ToolbarHeight, x + outgoingSize.width, ToolbarHeight + outgoingSize.height));
        }
        const float incoming = outgoingPage_ ? pageDirection_ * travel * (1.f - progress) : 0.f;
        ui_.target->SetTransform(D2D1::Matrix3x2F::Translation(incoming, 0.f));
        ui_.FillRect(sidebar, ToolbarHeight, width, height, palette.page);
        ui_.target->SetTransform(D2D1::Matrix3x2F::Translation(incoming, -pageScroll_));
        PaintPage(width, sidebar);
        nameEditor_.Paint(ui_, Bounds());
        ui_.target->SetTransform(D2D1::Matrix3x2F::Identity());
        ui_.target->PopAxisAlignedClip();
        if (locationNotice_) PaintLocationNotice(palette);

    }

    LRESULT HitTest(LONG screenX, LONG screenY) const {
        POINT point{screenX, screenY};
        ScreenToClient(hwnd_, &point);
        RECT client{};
        GetClientRect(hwnd_, &client);
        const UINT dpi = Dpi();
        if (!IsZoomed(hwnd_)) {
            // The continuous curve clips most of the old 6 x 6 DIP resize targets.
            const LONG corner = DipToPixelInt(15.0f, dpi);
            const LONG border = DipToPixelInt(6.0f, dpi);
            if (point.y < corner && point.x < corner) return HTTOPLEFT;
            if (point.y < corner && point.x >= client.right - corner) return HTTOPRIGHT;
            if (point.y >= client.bottom - corner && point.x < corner) return HTBOTTOMLEFT;
            if (point.y >= client.bottom - corner && point.x >= client.right - corner) return HTBOTTOMRIGHT;
            if (point.x < border) return HTLEFT;
            if (point.x >= client.right - border) return HTRIGHT;
            if (point.y < border) return HTTOP;
            if (point.y >= client.bottom - border) return HTBOTTOM;
        }
        const float dipX = static_cast<float>(point.x) * 96.0f / static_cast<float>(dpi);
        const float dipY = static_cast<float>(point.y) * 96.0f / static_cast<float>(dpi);
        if (tour_.Active() && tour_.Hit(dipX,dipY)!=Tour::Action::None) return HTCLIENT;
        if (activePage_ == &wallpaperPage_) {
            if (HitWallpaperSearch(dipX, dipY)) return HTCLIENT;
            if (dipY < ToolbarHeight && dipX >= 86.f && !wallpaperPage_.Hit(Bounds(), dipX - SidebarDip(), dipY)) return HTCAPTION;
            return HTCLIENT;
        }
        const float sidebar = SidebarDip();
        if (dipY < ToolbarHeight && dipX >= sidebar + 14.0f && dipX <= sidebar + 80.0f)
            return HTCLIENT;
        if (dipY < 42.0f && dipX < 86.0f) return HTCLIENT;
        if (dipY < ToolbarHeight) return HTCAPTION;
        return HTCLIENT;
    }

    void OnClick(int x, int y) {
        updateFocused_ = false;
        const UINT dpi = Dpi();
        const float dipX = static_cast<float>(x) * 96.0f / static_cast<float>(dpi);
        const float dipY = static_cast<float>(y) * 96.0f / static_cast<float>(dpi);
        if (tour_.Active() && !(dipY<=42.f && dipX<86.f)) {
            TourClick(dipX,dipY);
            return;
        }
        if (nameEditor_.Click(dipX, dipY)) return;
        if (HitLocationNotice(dipX, dipY)) {
            locationNotice_ = false;
            if (dipX < Bounds().right - 33) SelectItem(Page::Location);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        locationNotice_ = false;
        if (HitWallpaperSearch(dipX, dipY)) {
            SetFocus(wallpaperSearchEdit_);
            return;
        }
        SetFocus(hwnd_);
        focusedRow_ = -1;
        InvalidateRect(hwnd_, nullptr, FALSE);
        const float sidebar = SidebarDip();
        if (activePage_ == &wallpaperPage_ && dipX < sidebar) wallpaperPage_.DismissOverlay();
        if (HitUpdateReminder(dipX, dipY)) {
            OpenUpdateReminder();
            return;
        }
        if (dipY <= 42.0f && dipX < 86.0f) {
            if (dipX < 38.0f) {
                SendMessageW(hwnd_, WM_CLOSE, 0, 0);
            } else if (dipX < 62.0f) {
                ShowWindow(hwnd_, SW_MINIMIZE);
            } else {
                ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
            }
            return;
        }
        if (activePage_ == &wallpaperPage_ && dipX >= sidebar) {
            wallpaperPage_.Click(hwnd_, Bounds(), dipX - sidebar, dipY);
            RefreshPage();
            return;
        }
        if (dipY >= 10.0f && dipY <= 40.0f &&
            dipX >= sidebar + 14.0f && dipX <= sidebar + 80.0f) {
            if (dipX < sidebar + 46.0f) GoBack();
            else GoForward();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }

        if (dipX < sidebar && searchText_.empty() &&
            dipY >= AccountTop && dipY <= AccountTop + AccountHeight) {
            SelectItem(Page::Account);
            return;
        }
        if (dipX >= sidebar) {
            FinishPageTransition();
            if (activePage_) {
                activePage_->Click(hwnd_, Bounds(), dipX, dipY);
                RefreshPage();
                return;
            }
            ActivateContentRow(ContentRowAt(dipX, dipY));
            return;
        }
        if (dipY < SearchTop + SearchHeight + 6.0f) return;
        if (const auto item=SidebarItemAt(dipY)) SelectItem(*item);
    }

    void SelectItem(Page page) {
        if (page == Page::Guide) { StartTour(); return; }
        if (tour_.Active() && tour_.Current()!=page) EndTour(false);
        const auto previous = navigation_.Current();
        if (!navigation_.Visit(page)) return;
        if (Section(page) == Page::Wallpaper && Section(previous) != Page::Wallpaper)
            wallpaperReturn_ = previous == Page::Guide ? Page::Account : previous;
        int direction = 1;
        if (Section(previous) != Section(page))
            direction = static_cast<int>(Section(page)) > static_cast<int>(Section(previous)) ? 1 : -1;
        else if (page == Section(previous)) direction = -1;
        ShowPage(direction);
    }
    void GoBack() { if (navigation_.Back()) ShowPage(-1); }
    void GoForward() { if (navigation_.Forward()) ShowPage(1); }

    void ExitWallpaper() {
        if (navigation_.CanGoBack()) GoBack();
        else SelectItem(Section(wallpaperReturn_) == Page::Island && !island_.Enabled() ? Page::Island : wallpaperReturn_);
    }

    void SyncIslandFeatures(bool visible) {
        if (activePage_ != &islandFeaturesPage_ || visible == islandFeaturesVisible_) return;
        islandFeaturesVisible_ = visible;
        island_.SetFeaturesVisible(visible);
        if (visible) islandFeaturesPage_.Refresh(textRenderingLanguage_);
        else { nameEditor_.Cancel(); islandFeaturesPage_.Hide(); }
    }

    void SyncTodoVisibility(bool visible) {
        if (activePage_ != &todoPage_ || visible == todoPage_.Visible()) return;
        if (visible) {
            todoPage_.Show(hwnd_);
            todoPage_.Refresh(textRenderingLanguage_);
        } else todoPage_.Hide();
    }

    void WarmWallpaper() {
        if (!IsWindowVisible(hwnd_) || IsIconic(hwnd_)) return;
        const auto size=wallpaperWindow_.GallerySize(hwnd_);
        const float unit=96.f/Dpi(), width=size.cx*unit;
        wallpaperPage_.Warm(hwnd_,WallpaperImageMessage,
            {0,width-SidebarWidthFor(width),size.cy*unit,0},textRenderingLanguage_);
    }

    void SyncWallpaperVisibility(bool visible) {
        // The gallery and its settings share one local library projection.
        // A parked gallery retains ownership until the whole window is hidden.
        if (activePage_ == &wallpaperSettingsPage_) {
            if (visible) {
                if (!wallpaperPage_.Parked()) wallpaper_.Open(true);
                wallpaperSettingsPage_.DataChanged();
            } else {
                if (wallpaperPage_.Parked()) wallpaperPage_.Hide();
                else wallpaper_.Close();
            }
            return;
        }
        if (activePage_ != &wallpaperPage_) {
            if (!visible) wallpaperPage_.Hide();
            return;
        }
        if (visible) wallpaperPage_.Show(hwnd_, WallpaperImageMessage, navigation_.Current() == Page::WallpaperPreview);
        else wallpaperPage_.Hide();
        if (visible && wallpaperPage_.SearchVisible()) CreateWallpaperSearch();
        else ReleaseWallpaperSearch();
    }

    void ShowPage(int direction = 1) {
        updateFocused_ = false;
        locationNotice_ = false;
        nameEditor_.Cancel();
        const bool gallery = Section(navigation_.Current()) == Page::Wallpaper;
        if (gallery || activePage_ == &wallpaperPage_) FinishPageTransition();
        else StartPageTransition(direction);
        SyncIslandFeatures(false);
        if (activePage_ == &todoPage_) todoPage_.Hide();
        if (activePage_ == &wallpaperPage_ && !gallery) {
            ReleaseWallpaperSearch();
            wallpaperPage_.Park();
        }
        if (activePage_ == &wallpaperSettingsPage_ && !gallery && !wallpaperPage_.Parked())
            wallpaper_.Close();
        // Park releases drawing resources but keeps the two tab viewports
        // until the settings window is minimized or hidden.
        if (activePage_ && activePage_ != &wallpaperPage_) activePage_->Leave(hwnd_);
        activePage_ = nullptr;
        pageScroll_ = 0.0f;
        if (gallery) {
            if (!wallpaperPage_.Parked()) WarmWallpaper();
            activePage_ = &wallpaperPage_;
            SyncWallpaperVisibility(IsWindowVisible(hwnd_) && !IsIconic(hwnd_));
        }
        if (navigation_.Current() == Page::WallpaperSettings) {
            activePage_ = &wallpaperSettingsPage_;
            SyncWallpaperVisibility(IsWindowVisible(hwnd_) && !IsIconic(hwnd_));
        }
        if (navigation_.Current() == Page::Island) activePage_ = &islandPage_;
        if (navigation_.Current() == Page::IslandWidgets) activePage_ = &islandWidgetsPage_;
        if (navigation_.Current() == Page::IslandFeatures) {
            activePage_ = &islandFeaturesPage_;
            SyncIslandFeatures(IsWindowVisible(hwnd_) && !IsIconic(hwnd_));
        }
        if (navigation_.Current() == Page::Materials) activePage_ = &materialPage_;
        if (navigation_.Current() == Page::UserData) activePage_ = &userStoragePage_;
        if (navigation_.Current() == Page::Location) activePage_ = &locationPage_;
        if (navigation_.Current() == Page::Performance) activePage_ = &performancePage_;
        if (navigation_.Current() == Page::Taskbar) activePage_ = &taskbarPage_;
        if (navigation_.Current() == Page::StageManager) activePage_ = &stageManagerPage_;
        if (navigation_.Current() == Page::MenuBar) activePage_ = &menuBarPage_;
        if (navigation_.Current() == Page::Dock) activePage_ = &dockPage_;
        if (navigation_.Current() == Page::DesktopIcons) activePage_ = &desktopIconsPage_;
        if (navigation_.Current() == Page::MouseAppearance) activePage_ = &mouseAppearancePage_;
        if (navigation_.Current() == Page::DesktopWidgets) activePage_ = &desktopWidgetCatalogPage_;
        if (navigation_.Current() == Page::Todos) {
            activePage_ = &todoPage_;
            if (IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) todoPage_.Show(hwnd_);
        }
        if (const auto widget = WidgetForPage(navigation_.Current())) {
            if (*widget == Widget::Time) activePage_ = &timeWidgetPage_;
            else {
                auto& page = widgetPages_[static_cast<size_t>(*widget)];
                if (!page) page = std::make_unique<lume::remake::DesktopWidgetPage>(
                    *widget, desktopWidgets_, materialSettings_,
                    [this](float center) { EditOrganizerName(center); },
                    [this] { SelectItem(Page::Location); });
                activePage_ = page.get();
            }
        }
        if (activePage_) {
            activePage_->SetAnimationsEnabled(animationsEnabled_);
            activePage_->Refresh(textRenderingLanguage_);
        }
        if (gallery) PositionWallpaperSearch();
        if (navigation_.Current() == Page::About) aboutInfo_ = lume::remake::ReadAboutInfo();
        wallpaperWindow_.Set(hwnd_, gallery || activePage_ == &todoPage_, animationsEnabled_);
        pageScroll_ = std::min(pageScroll_, MaxPageScroll());
        focusedRow_ = -1;
        languagePopupOpen_ = false;
        if (navigation_.Current() == Page::Updates && !checkedUpdates_) {
            checkedUpdates_ = true;
            if (!updates_.Available()) updates_.Check();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    static LRESULT CALLBACK SearchSubclass(
        HWND edit, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR data) {
        auto* self = reinterpret_cast<SettingsShell*>(data);
        const bool wallpaper = subclassId == WallpaperSearchId;
        auto& surface = wallpaper ? self->wallpaperSearchSurface_ : self->searchSurface_;
        if (message == WM_KEYDOWN && !surface.Composing()) {
            if (SearchShortcut(wParam)) {
                self->FocusSearch();
                return 0;
            }
            if (!wallpaper && wParam == VK_TAB && GetKeyState(VK_SHIFT) < 0 &&
                GetKeyState(VK_CONTROL) >= 0 && self->ShowUpdateReminder()) {
                self->updateFocused_ = true;
                self->focusedRow_ = -1;
                SetFocus(self->hwnd_);
                InvalidateRect(self->hwnd_, nullptr, FALSE);
                return 0;
            }
            if (wParam == VK_TAB && self->wallpaperSearchEdit_ && !(GetKeyState(VK_CONTROL) & 0x8000)) {
                const bool reverse = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                SetFocus(self->tour_.Active() ? self->hwnd_ : wallpaper ? (reverse ? self->searchEdit_ : self->hwnd_) :
                    (reverse ? self->hwnd_ : self->wallpaperSearchEdit_));
                return 0;
            }
            if (wParam == VK_ESCAPE && (wallpaper || !self->searchText_.empty())) {
                SetWindowTextW(edit, L"");
                if (wallpaper) SetFocus(self->hwnd_);
                return 0;
            }
            if (wParam == VK_RETURN) {
                if (!wallpaper && self->navigation_.Visible().size() == 1)
                    self->SelectItem(self->navigation_.Visible().front()->page);
                SetFocus(self->hwnd_);
                return 0;
            }
        }
        // TranslateMessage can already have posted the character to the
        // original EDIT before a navigation key transfers focus.
        if (message == WM_CHAR && !surface.Composing() && (wallpaper || self->wallpaperSearchEdit_) &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB || wParam == 6)) return 0;
        if (message == WM_NCDESTROY) RemoveWindowSubclass(edit, SearchSubclass, subclassId);
        const auto result = DefSubclassProc(edit, message, wParam, lParam);
        surface.OnMessage(edit, message, wParam, self->layered_);
        return result;
    }

    void ResetRenderTarget() {
        if (activePage_ && activePage_->Dragging()) activePage_->Cancel(hwnd_);
        KillTimer(hwnd_, AnimationTimer);
        animationTimerRunning_ = false;
        FinishPageTransition();
        navigationTop_ = MotionValue{};
        navigationHeight_ = MotionValue{};
        navigationOpacity_ = MotionValue{};
        ClearUpdateInteraction();
        if (activePage_) activePage_->ReleaseGraphics();
        avatarBitmap_.Reset();
        ui_.Reset();
        surface_.Release();
    }

    void ScrollAtCursor(short wheelDelta, POINT cursor) {
        ScreenToClient(hwnd_, &cursor);
        if (static_cast<float>(cursor.x) * 96.0f / static_cast<float>(Dpi()) >= SidebarDip()) {
            languagePopupOpen_ = false;
            if (activePage_ == &wallpaperSettingsPage_) {
                const float unit = 96.f / Dpi();
                if (wallpaperSettingsPage_.Wheel(Bounds(), cursor.x * unit, cursor.y * unit, wheelDelta)) {
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return;
                }
            }
            if (activePage_ == &mouseAppearancePage_) {
                const float unit = 96.f / Dpi();
                if (mouseAppearancePage_.Wheel(Bounds(), cursor.x * unit, cursor.y * unit, wheelDelta)) {
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return;
                }
            }
            const float delta = -static_cast<float>(wheelDelta) / WHEEL_DELTA * 64;
            if (activePage_ == &wallpaperPage_) wallpaperPage_.Wheel(delta, MaxPageScroll());
            else pageScroll_ = std::clamp(pageScroll_ + delta, 0.0f, MaxPageScroll());
            if (activePage_ == &todoPage_) {
                const float unit = 96.f / static_cast<float>(Dpi());
                todoPage_.Hover(Bounds(), cursor.x * unit, cursor.y * unit);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float height = NavigationHeight(static_cast<float>(client.bottom - client.top) * 96.0f / static_cast<float>(Dpi()));
        const float rowHeight = NavigationRowHeight(height);
        const float total = static_cast<float>(navigation_.Visible().size()) * rowHeight + 3*NavigationGap(height);
        const float maxScroll = std::max(0.0f, total - (height - NavigationStart() - 8.0f));
        sidebarScroll_ = std::clamp(sidebarScroll_ -
            static_cast<float>(wheelDelta) / WHEEL_DELTA * rowHeight * 2.0f, 0.0f, maxScroll);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    HINSTANCE instance_ = nullptr;
    const bool existingProfile_;
    SettingsTray tray_;
    HWND hwnd_ = nullptr;
    HWND searchEdit_ = nullptr;
    HWND wallpaperSearchEdit_ = nullptr;
    RECT wallpaperSearchBounds_{};
    HFONT searchFont_ = nullptr;
    int searchLineHeight_ = 0;
    UINT searchFontDpi_ = 0;
    std::string searchFontLanguage_;
    HBRUSH searchBrush_ = nullptr;
    lume::remake::SettingsCanvas ui_;
    std::string textRenderingLanguage_ = "zh-CN";
    lume::remake::RemakeUpdates updates_;
    std::string newsMarker_;
    bool newsPending_ = false, newsOpen_ = false;
    bool noticeOpen_ = false, quotaNoticeQueued_ = false, updateNoticeQueued_ = false;
    bool featureNoticeQueued_ = false;
    bool checkedUpdates_ = false;
    std::unique_ptr<lume::shell::ApplicationSettingsSession> applicationSettings_;
    lume::application_settings::Preferences applicationSettingsPreferences_;
    std::wstring applicationSettingsState_;
    std::string applicationSettingsError_;
    bool applicationSettingsBusy_ = false;
    bool savingPerformance_ = false;
    lume::remake::AboutInfo aboutInfo_;
    ComPtr<IWICImagingFactory> wicFactory_;
    ComPtr<ID2D1Bitmap> avatarBitmap_;
    ComPtr<ID2D1Bitmap> outgoingPage_;
    std::string avatarUrl_;
    lume::account::Bytes avatarBytes_;
    lume::remake::LoginLoopback login_;
    std::unique_ptr<lume::shell::AccountSession> accountSession_;
    lume::remake::MembershipDialog membership_;
    std::string accountStatus_ = "signed-out";
    std::string accountId_;
    std::wstring accountDisplayName_, accountVipExpiry_, restoringName_;
    labels::Text accountError_ = labels::Empty;
    AccountAction pendingAction_ = AccountAction::Snapshot;
    bool accountSignedIn_ = false, accountBusy_ = false, accountVip_ = false, accountReconnect_ = false;
    int focusedRow_ = -1;
    std::wstring searchText_;
    lume::remake::Navigation navigation_;
    Tour tour_;
    float tourScrollFrom_ = 0;
    bool tourPending_ = false, initialPagePending_ = true;
    lume::remake::WindowCorners windowCorners_;
    lume::remake::SearchSurface searchSurface_;
    lume::remake::InlineNameEditor nameEditor_;
    lume::remake::SearchSurface wallpaperSearchSurface_;
    lume::platform::windows::LayeredSurface surface_;
    bool layered_ = true;
    bool animationsEnabled_ = true, animationTimerRunning_ = false;
    MotionValue::TimePoint frameTime_{}, lastNavigationFrame_{};
    MotionValue pageTransition_{1.f}, navigationTop_, navigationHeight_, navigationOpacity_;
    MotionValue windowButtonHover_{0.f};
    MotionValue updateHover_{0.f};
    bool updateFocused_ = false;
    float pageDirection_ = 1.f;
    lume::remake::MaterialSettings materialSettings_;
    lume::remake::TaskbarController taskbar_;
    lume::remake::TaskbarPage taskbarPage_{taskbar_};
    lume::remake::StageManagerController stageManager_;
    lume::remake::StageManagerPage stageManagerPage_{stageManager_};
    lume::remake::MenuBarController menuBar_;
    std::size_t menuBarCheck_=0;
    lume::remake::MenuBarPage menuBarPage_{menuBar_};
    lume::remake::DockController dock_;
    lume::remake::DockPage dockPage_{dock_, materialSettings_};
    lume::shell::DesktopIconsSession desktopIcons_{instance_, RemakeSettingsPreferencesPath(L"desktop-icons.json"),
        [this](const std::wstring&, bool) {
            if (activePage_ == &desktopIconsPage_ && IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {
                activePage_->Refresh(textRenderingLanguage_);
                RefreshPage();
            }
        }};
    lume::remake::DesktopIconsPage desktopIconsPage_{desktopIcons_};
    lume::remake::mouse::WindowsCursorRegistry mouseCursorRegistry_;
    const std::filesystem::path cursorStorage_ = privateSettings / L"Cursors";
    lume::remake::mouse::MidnightProcess midnight_{cursorStorage_ / L"Downloads"};
    lume::remake::mouse::MidnightProcess deskPet_{cursorStorage_ / L"Downloads", lume::remake::mouse::Theme::DeskPet};
    lume::remake::mouse::MouseAppearanceController mouseAppearanceController_{
        mouseCursorRegistry_, ExecutableDirectory() / L"ui/assets/cursors",
        cursorStorage_};
    lume::remake::MouseAppearancePage mouseAppearancePage_{mouseAppearanceController_};
    lume::remake::TimeWidgetController timeWidget_;
    lume::remake::TimeWidgetPage timeWidgetPage_{timeWidget_, materialSettings_};
    lume::remake::DesktopWidgetController desktopWidgets_;
    lume::remake::IslandTodos islandTodos_{desktopWidgets_};
    lume::remake::LocationPage locationPage_{desktopWidgets_};
    bool locationNotice_ = false;
    std::array<std::unique_ptr<lume::remake::DesktopWidgetPage>,
        static_cast<size_t>(Widget::Organizer) + 1> widgetPages_;
    lume::remake::DesktopWidgetCatalogPage desktopWidgetCatalogPage_{
        [this](Widget component) { SelectItem(PageForWidget(component)); },
        [this](Widget component) {
            return component == Widget::Time ? timeWidget_.Settings().enabled : desktopWidgets_.Enabled(component);
        },
        [this](Widget component, bool enabled) {
            if (component == Widget::Time)
                return timeWidget_.Apply(enabled ? lume::ui::PageCommand::ClockEnable : lume::ui::PageCommand::ClockDisable)
                    && timeWidget_.Settings().enabled == enabled;
            return desktopWidgets_.Toggle(component, enabled);
        }};
    lume::platform::windows::desktop_level::Watcher desktopLevelWatcher_;
    bool desktopLevelWatcherStarted_ = false;
    lume::remake::MaterialPage materialPage_{materialSettings_};
    lume::remake::UserStoragePage userStoragePage_{
        [](bool wallpaper) {
            return lume::remake::UserStoragePage::Folder{userStorage.Directory(wallpaper),
                userStorage.Pending(wallpaper), userStorage.MoveFailed(wallpaper)};
        },
        [this](const std::filesystem::path& folder) {
            std::error_code ec;
            return folder.is_absolute() && std::filesystem::is_directory(folder, ec) &&
                reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
        },
        [this](bool wallpaper, const std::filesystem::path& initial) {
            return ChangeStorageFolder(hwnd_, wallpaper, initial, textRenderingLanguage_);
        }};
    lume::remake::PerformancePage performancePage_{applicationSettingsPreferences_.performanceSettings,
        [this](const auto& settings) { return SavePerformance(settings); }};
    lume::remake::IslandController island_;
    lume::remake::IslandPage islandPage_{island_, [this] { SelectItem(Page::IslandWidgets); },
        [this] { SelectItem(Page::IslandFeatures); }};
    std::wstring numericError_;
    lume::remake::IslandFeaturesPage islandFeaturesPage_{island_, [this](float center, int value, int low, int high, auto commit) {
        EditIslandNumber(center, value, low, high, std::move(commit));
    }};
    bool islandFeaturesVisible_ = false;
    lume::remake::IslandWidgetsPage islandWidgetsPage_{island_, wicFactory_, [this] { RequestMembership(); }};
    lume::remake::SettingsPage* activePage_ = nullptr;
    float sidebarScroll_ = 0.0f;
    float pageScroll_ = 0.0f;
    lume::remake::TodoPage todoPage_{desktopWidgets_, pageScroll_, [this](float top) { return CapturePage(top); }};
    Page wallpaperReturn_ = Page::Account;
    lume::remake::WallpaperWindow wallpaperWindow_;
    lume::remake::WallpaperController wallpaper_;
    lume::remake::WallpaperPlaylist wallpaperPlaylist_{wallpaper_};
    lume::remake::WallpaperSettingsPage wallpaperSettingsPage_{wallpaper_, wallpaperPlaylist_, [this] {
        SelectItem(Page::Wallpaper);
        wallpaperPage_.PickForPlaylist();
        RefreshPage();
    }};
    lume::remake::WallpaperPanel wallpaperPanel_{wallpaper_};
    lume::remake::WidgetGalleryPanel widgetGalleryPanel_;
    lume::remake::WallpaperPage wallpaperPage_{wallpaper_, materialSettings_, pageScroll_, [this](bool open) {
        if (open) SelectItem(Page::WallpaperPreview);
        else ExitWallpaper();
    }, [this](float top) { return CapturePage(top); }, wallpaperPlaylist_,
        [this] { return ConfirmNotice(NoticeKind::RemoveWallpaper); }};
    bool active_ = true;
    bool startupDisabled_ = false;
    bool maximizedFitPending_ = false;
    bool searchFocused_ = false;
    bool languagePopupOpen_ = false;
};
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto launch = lume::platform::windows::CurrentShellLaunch();
    const bool trayOnly = launch.kind == lume::platform::windows::ShellLaunchKind::TrayOnly;
    // A previously registered logon task can outlive the Task Manager switch.
    if (trayOnly && lume::platform::windows::RunEntryDisabledByUser(StartupName)) return 0;
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, WindowMutex);
    if (!mutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // The Run entry and the logon task can arrive together. Neither should
        // raise a hidden instance; only an interactive launch requests a window.
        if (!trayOnly) {
            for (int attempt = 0; attempt < 60; ++attempt) {
                if (HWND existing = FindWindowW(WindowClassName, nullptr)) {
                    DWORD pid = 0;
                    GetWindowThreadProcessId(existing, &pid);
                    if (pid) AllowSetForegroundWindow(pid);
                    PostMessageW(existing, SettingsTray::Open, 0, 0);
                    break;
                }
                Sleep(50);
            }
        }
        CloseHandle(mutex);
        return 0;
    }
    int result = 1;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        const auto currentAccount = std::filesystem::u8path(RemakeAccountStorageDirectory());
        privateSettings = PrivateSettingsDirectory();
        const auto program = ExecutableDirectory();
        legacyRoots = lume::platform::windows::GetLegacyProfileRoots(program.wstring());
        const auto originalLocation = [](bool wallpaper) -> std::optional<std::filesystem::path> {
            if (legacyRoots.settings.empty()) return std::nullopt;
            if (!wallpaper) return std::filesystem::u8path(legacyRoots.customData);
            return lume::remake::LegacyWallpaperPaths::Preferred(std::filesystem::u8path(legacyRoots.settings));
        };
        if (privateSettings.empty() ||
            !userStorage.Initialize(program, privateSettings.parent_path(), true, originalLocation)) {
            if (!trayOnly)
                MessageBoxW(nullptr, L"无法打开用户数据或壁纸目录。请检查存储位置和访问权限，然后重新启动 Lume。",
                    L"Lume", MB_OK | MB_ICONWARNING);
            CoUninitialize();
            CloseHandle(mutex);
            return 1;
        }
        const auto& currentSettings = userStorage.Directory(false);
        upgradeProfile = lume::remake::PrepareUpgradeProfile({
            std::filesystem::u8path(legacyRoots.settings), currentSettings, currentAccount,
            std::filesystem::u8path(legacyRoots.account), legacyRoots.settings.empty(), legacyRoots.account.empty(),
            privateSettings});
        upgradeProfileInitialized = true;
        std::optional<bool> savedAutostart;
        lume::platform::windows::LocalSettingsFileStore startupFiles;
        std::string startupPreferences;
        if (startupFiles.ReadBounded((currentSettings / L"application-settings.json").u8string(),
                65536, startupPreferences)) {
            const auto decoded = lume::application_settings::DecodePreferences(startupPreferences);
            if (decoded.error.empty()) savedAutostart = decoded.preferences.autostart;
        }
        if (upgradeProfile.CanRestore(L"application-settings.json")) {
            const auto startupUpgrade = lume::remake::PrepareStartupUpgrade(
                lume::platform::windows::ApplicationSettingsExecutablePath(), savedAutostart);
            startupUpgradeError = startupUpgrade.error;
            if (!startupUpgrade.ok && !trayOnly)
                MessageBoxW(nullptr, L"开机启动接续未完成，原启动项已保留。退出后重新打开 Lume 可重试。",
                    L"Lume", MB_OK | MB_ICONWARNING);
        }
        if (trayOnly && lume::platform::windows::RunEntryDisabledByUser(StartupName)) {
            CoUninitialize();
            CloseHandle(mutex);
            return 0;
        }
        // Decide whether this is an upgrade before creating any first-run defaults.
        bool existingProfile = false;
        for (const auto* name : {L"application-settings.json", L"materials.json", L"dock.json", L"taskbar.json",
                L"desktop-icons.json", L"dynamic-island.json", L"desktop-clock.json"}) {
            if (startupFiles.Exists(RemakeSettingsPreferencesPath(name))) {
                existingProfile = true;
                break;
            }
        }
        const bool defaultsReady = lume::remake::ApplyDesktopDefaults120(currentSettings, upgradeProfile);
        if (!trayOnly && !upgradeProfile.settingsError.empty())
            MessageBoxW(nullptr, L"部分旧版设置未能读取，原文件已保留。退出后重新打开 Lume 可重试。",
                L"Lume", MB_OK | MB_ICONWARNING);
        else if (!defaultsReady && !trayOnly)
            MessageBoxW(nullptr, L"部分桌面设置未能更新，原设置已保留。退出后重新打开 Lume 可重试。",
                L"Lume", MB_OK | MB_ICONWARNING);
        SetCurrentProcessExplicitAppUserModelID(L"Lumedesktop.Settings");
        {
            SettingsShell shell(instance, existingProfile);
            result = shell.Run(showCommand, trayOnly);
        }
        CoUninitialize();
    }
    CloseHandle(mutex);
    return result;
}
