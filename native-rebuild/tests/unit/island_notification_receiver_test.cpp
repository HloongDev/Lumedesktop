#include "platform/windows/dynamic_island/notification_receiver.h"
#include "platform/windows/dynamic_island/notification_text.h"
#include "platform/windows/dynamic_island/qq_notification_signal.h"
#include "platform/windows/dynamic_island/qq_tray_activation.h"
#include <windows.h>
#include <appmodel.h>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace lume::platform::windows;
namespace {
void CheckAt(bool condition, int line) {
    if (!condition) { std::cerr << "notification receiver invariant failed at line " << line << '\n'; throw std::runtime_error("notification receiver invariant failed"); }
}
#define Check(condition) CheckAt((condition), __LINE__)
void PumpMessages() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
}
template<class Predicate> void EventuallyAt(Predicate predicate, int line, ULONGLONG timeout = 4000) {
    const auto deadline = GetTickCount64() + timeout;
    while (!predicate()) { CheckAt(GetTickCount64() < deadline, line); PumpMessages(); Sleep(10); }
}
#define Eventually(predicate) EventuallyAt((predicate), __LINE__)
constexpr UINT ReceiverWakeMessage = WM_APP + 0x390;
struct WakeProbe {
    HWND window = nullptr;
    unsigned count = 0;
    WPARAM cookie = 0;
    bool valid = true;
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<WakeProbe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<WakeProbe*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && message == ReceiverWakeMessage) {
            ++self->count; self->cookie = wparam; self->valid = self->valid && lparam == 0;
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    WakeProbe() {
        WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = Proc;
        type.lpszClassName = L"LumeNotificationWakeProbe";
        Check(RegisterClassW(&type) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS);
        window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP,
                                  0, 0, 0, 0, nullptr, nullptr, type.hInstance, this);
        Check(window != nullptr);
    }
    ~WakeProbe() { if (window) DestroyWindow(window); }
};
HWND FindWindowForProcess(DWORD processId, const wchar_t* className) {
    struct Search { DWORD processId; const wchar_t* className; HWND found = nullptr; } search{processId, className};
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto& context = *reinterpret_cast<Search*>(parameter);
        DWORD process = 0; GetWindowThreadProcessId(window, &process);
        wchar_t name[128]{};
        if (process == context.processId && GetClassNameW(window, name, 128) && std::wcscmp(name, context.className) == 0) {
            context.found = window; return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
constexpr UINT HideMainFrames = WM_APP + 0x391;
constexpr int ContentControl = 101;
constexpr wchar_t TrayHostClass[] = L"Electron_NotifyIconHostWindow";
thread_local HWND expectedTrayHost = nullptr;
HRESULT WINAPI FixtureIconRect(const NOTIFYICONIDENTIFIER* icon, RECT* area) {
    if (!icon || !area || !expectedTrayHost || icon->hWnd != expectedTrayHost || icon->uID != 3) return E_FAIL;
    *area = {12, 12, 28, 28};
    return S_OK;
}
LRESULT CALLBACK TrayHostProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_APP + 1 && wparam == 3 && lparam == WM_LBUTTONDOWN) {
        const auto frame = reinterpret_cast<HWND>(GetWindowLongPtrW(window, GWLP_USERDATA));
        ShowWindow(frame, SW_SHOW);
        EnableWindow(GetDlgItem(frame, ContentControl), TRUE);
        return 1;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
LRESULT CALLBACK FixtureProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    // Like a minimized or tray-resident client, the outer frame can be shown
    // independently of its content. Only an app-handled restore reactivates it.
    if (message == WM_SIZE && wparam == SIZE_MINIMIZED) {
        if (const auto content = GetDlgItem(window, ContentControl)) EnableWindow(content, FALSE);
    }
    if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_RESTORE && IsIconic(window)) {
        const auto result = DefWindowProcW(window, message, wparam, lparam);
        if (const auto content = GetDlgItem(window, ContentControl)) EnableWindow(content, TRUE);
        return result;
    }
    if (message == HideMainFrames) {
        for (const auto key : {L"Main", L"Helper"}) {
            const auto frame = static_cast<HWND>(GetPropW(window, key));
            ShowWindow(frame, SW_HIDE);
            if (!SetWindowTextW(frame, L"Auxiliary")) return 0;
        }
        return 1;
    }
    if (message == WM_GETMINMAXINFO && GetWindowLongPtrW(window, GWLP_USERDATA)) {
        auto& limits = *reinterpret_cast<MINMAXINFO*>(lparam);
        limits.ptMinTrackSize = {static_cast<LONG>(GetWindowLongPtrW(window, GWLP_USERDATA)), 580};
        return 0;
    }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(window, message, wparam, lparam);
}
int FixtureMain(bool tray) {
    WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr); type.lpfnWndProc = FixtureProc;
    type.lpszClassName = L"LumeNotificationAttentionFixture";
    if (!RegisterClassW(&type)) return 2;
    const auto window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"",
                                       WS_OVERLAPPEDWINDOW, 0, 0, 10, 10, nullptr, nullptr, type.hInstance, nullptr);
    if (!window) return 3;
    if (tray) {
        type.lpszClassName = L"Chrome_WidgetWin_1";
        if (!RegisterClassW(&type)) return 4;
        // Both frames share the caption and styles. The helper is physically
        // larger and ahead of the hidden main frame in enumeration order.
        for (const int minimum : {820, 400}) {
            const auto frame = CreateWindowExW(0, type.lpszClassName, L"QQ", WS_OVERLAPPEDWINDOW,
                0, 0, minimum == 820 ? 900 : 1200, 700, nullptr, nullptr, type.hInstance, nullptr);
            if (!frame) return 5;
            SetWindowLongPtrW(frame, GWLP_USERDATA, minimum);
            ShowWindow(frame, SW_HIDE);
            if (!SetPropW(window, minimum == 820 ? L"Main" : L"Helper", frame)) return 6;
        }
        const auto frame = static_cast<HWND>(GetPropW(window, L"Main"));
        if (!CreateWindowExW(0, L"BUTTON", L"Content", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_AUTOCHECKBOX,
                24, 24, 120, 40, frame, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ContentControl)),
                type.hInstance, nullptr)) return 7;
        type.lpszClassName = TrayHostClass;
        type.lpfnWndProc = TrayHostProc;
        if (!RegisterClassW(&type)) return 8;
        const auto host = CreateWindowExW(WS_EX_TOOLWINDOW, TrayHostClass, L"", WS_POPUP,
            0, 0, 0, 0, nullptr, nullptr, type.hInstance, nullptr);
        if (!host) return 9;
        SetWindowLongPtrW(host, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(frame));
        if (!SetPropW(window, L"TrayHost", host)) return 10;
    }
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    return 0;
}
struct AttentionFixture {
    std::wstring directory, executable;
    PROCESS_INFORMATION process{};
    HWND window = nullptr;
    ~AttentionFixture() {
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        if (process.hProcess) {
            if (WaitForSingleObject(process.hProcess, 1000) == WAIT_TIMEOUT) { TerminateProcess(process.hProcess, 5); WaitForSingleObject(process.hProcess, 1000); }
            CloseHandle(process.hProcess);
        }
        if (process.hThread) CloseHandle(process.hThread);
        if (!executable.empty()) DeleteFileW(executable.c_str());
        if (!directory.empty()) RemoveDirectoryW(directory.c_str());
    }
    void Start(const wchar_t* name = L"QQ.exe", wchar_t* desktop = nullptr) {
        wchar_t temporary[MAX_PATH]{}, source[32768]{};
        Check(GetTempPathW(MAX_PATH, temporary) != 0);
        Check(GetModuleFileNameW(nullptr, source, static_cast<DWORD>(std::size(source))) != 0);
        directory = std::wstring(temporary) + L"LumeAttentionTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        Check(CreateDirectoryW(directory.c_str(), nullptr) != FALSE);
        executable = directory + L"\\" + name;
        Check(CopyFileW(source, executable.c_str(), TRUE) != FALSE);
        auto command = L"\"" + executable + (desktop ? L"\" --tray-fixture" : L"\" --attention-fixture");
        STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
        startup.lpDesktop = desktop;
        Check(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, directory.c_str(), &startup, &process) != FALSE);
        Eventually([&] { window = FindWindowForProcess(process.dwProcessId, L"LumeNotificationAttentionFixture"); return window != nullptr; });
    }
};
void CheckTrayActivation() {
    auto name = L"LumeNotificationTray-" + std::to_wstring(GetCurrentProcessId());
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr);
    std::thread run([&] {
        Check(SetThreadDesktop(desktop) != FALSE);
        AttentionFixture app;
        app.Start(L"QQ.exe", name.data());
        Eventually([&] { return GetPropW(app.window, L"TrayHost") != nullptr; });
        const auto main = static_cast<HWND>(GetPropW(app.window, L"Main"));
        const auto helper = static_cast<HWND>(GetPropW(app.window, L"Helper"));
        const auto content = GetDlgItem(main, ContentControl);
        expectedTrayHost = static_cast<HWND>(GetPropW(app.window, L"TrayHost"));
        DWORD hostPid = 0;
        const auto hostThread = GetWindowThreadProcessId(expectedTrayHost, &hostPid);
        Check(hostPid == app.process.dwProcessId && hostThread && hostThread == GetWindowThreadProcessId(main, nullptr));
        wchar_t hostClass[64]{};
        Check(GetClassNameW(expectedTrayHost, hostClass, 64) && !std::wcscmp(hostClass, TrayHostClass));
        Check(main && helper && content && !IsWindowVisible(main) && !IsWindowEnabled(content));
        const auto checkContentClick = [&] {
            Eventually([&] { return IsWindowVisible(main) && !IsIconic(main) && IsWindowEnabled(content); });
            Check(IsWindowEnabled(main) && IsWindowVisible(content));
            Check(!IsWindowVisible(helper) && !IsWindowVisible(app.window) && !IsWindowVisible(expectedTrayHost));
            Check(WaitForSingleObject(app.process.hProcess, 0) == WAIT_TIMEOUT);
            RECT bounds{};
            Check(GetWindowRect(content, &bounds));
            POINT center{(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
            Check(WindowFromPoint(center) == content);
            Check(ScreenToClient(content, &center));
            const auto point = MAKELPARAM(center.x, center.y);
            const auto before = SendMessageW(content, BM_GETCHECK, 0, 0);
            SendMessageW(content, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(content, WM_LBUTTONUP, 0, point);
            Check(SendMessageW(content, BM_GETCHECK, 0, 0) == (before == BST_CHECKED ? BST_UNCHECKED : BST_CHECKED));
        };
        IslandNotificationReceiver receiver;
        receiver.Configure({true, true, false, false});
        // The fixture never registers a real shell icon. Neither route should
        // force the hidden Chromium frame onscreen or launch a second process.
        Check(!receiver.OpenApp("qq"));
        Check(!receiver.OpenApp("qq", NotificationOpenOrigin::History));
        Check(!qq_tray::RequestOpen(main, GetCurrentProcessId(), FixtureIconRect));
        Check(!IsWindowVisible(main) && !IsWindowVisible(helper) && !IsWindowEnabled(content));
        Check(qq_tray::RequestOpen(main, app.process.dwProcessId, FixtureIconRect));
        checkContentClick();
        for (const auto origin : {NotificationOpenOrigin::Popup, NotificationOpenOrigin::History}) {
            Check(ShowWindowAsync(main, SW_MINIMIZE));
            Eventually([&] { return IsWindowVisible(main) && IsIconic(main) && !IsWindowEnabled(content); });
            Check(receiver.OpenApp("qq", origin));
            checkContentClick();
        }
        // A running process with only non-activatable windows is not an
        // invitation to start a second copy through the history shortcut.
        Check(SendMessageW(app.window, HideMainFrames, 0, 0) == 1);
        Check(!receiver.OpenApp("qq", NotificationOpenOrigin::History));
        Check(!IsWindowVisible(main) && !IsWindowVisible(helper) && !IsWindowVisible(app.window));
        expectedTrayHost = nullptr;
        receiver.Shutdown();
    });
    run.join();
    CloseDesktop(desktop);
}
void CheckNotificationText() {
    ReceivedIslandNotification notice{"qq", "qq:1", {}, {}};
    Check(SetNotificationPreview(notice, {L" 。 ", L"3"}));
    Check(notice.title == L"。" && notice.body == L"3");
    Check(SetNotificationPreview(notice, {L"。\r\n3"}));
    Check(notice.title == L"。" && notice.body == L"3");
    Check(SetNotificationPreview(notice, {L"发送人", L"QQ"}));
    Check(notice.body == L"QQ");
    Check(SetNotificationPreview(notice, {L" \r\n。 \r\n 3 \n\t第二行", L"", L"  末行 "}));
    Check(notice.title == L"。" && notice.body == L"3 第二行 末行");
    Check(SetNotificationPreview(notice, {L"  3 \r\n"}));
    Check(notice.title.empty() && notice.body == L"3");
    Check(SetNotificationPreview(notice, {L"\t", L"3"}));
    Check(notice.title.empty() && notice.body == L"3");
    Check(SetNotificationPreview(notice, {L"发送人", L" ", L"3", L"4"}));
    Check(notice.title == L"发送人" && notice.body == L"3 4");
    Check(!SetNotificationPreview(notice, {L"发送人", L" \t"}));
    Check(notice.title == L"发送人" && notice.body.empty());
    Check(!SetNotificationPreview(notice, {L" qQ "}));
    Check(!SetNotificationPreview(notice, {L"腾讯 QQ", L""}));
    Check(!SetNotificationPreview(notice, {L"\n\u3000\u00a0\t"}));
    Check(!SetNotificationPreview(notice, {}));
    Check(notice.title.empty() && notice.body.empty() && notice.id == "qq:1");
    notice.source = "mail";
    Check(!SetNotificationPreview(notice, {L"网易邮箱大师"}));
    Check(!SetNotificationPreview(notice, {L"MailMaster"}));
    Check(SetNotificationPreview(notice, {L"发件人", L"一封新邮件"}));
    Check(notice.title == L"发件人" && notice.body == L"一封新邮件");
    notice.source = "wechat";
    Check(!SetNotificationPreview(notice, {L"WeChat"}));
    Check(!SetNotificationPreview(notice, {L"微信"}));
    Check(SetNotificationPreview(notice, {L"微信", L"你好"}));
    Check(notice.title == L"微信" && notice.body == L"你好");
    const std::wstring emoji{static_cast<wchar_t>(0xd83d), static_cast<wchar_t>(0xde00)};
    Check(SetNotificationPreview(notice, {std::wstring(119, L'a') + emoji, std::wstring(239, L'b') + emoji}));
    Check(notice.title == std::wstring(119, L'a') && notice.body == std::wstring(239, L'b'));
    Check(SetNotificationPreview(notice, {std::wstring(238, L'c') + emoji + L"!"}));
    Check(notice.body == std::wstring(238, L'c') + emoji);
    Check(SetNotificationPreview(notice, {L"3" + emoji.substr(0, 1)}));
    Check(notice.body == L"3");
}
void CheckQQSignal() {
    // Only this process's temporary key is used, never the real notification database.
    const auto path = L"Software\\LumeQQSignalTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    HKEY key = nullptr; DWORD disposition = 0;
    Check(RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS,
        nullptr, &key, &disposition) == ERROR_SUCCESS && disposition == REG_CREATED_NEW_KEY);
    const auto write = [&](std::int64_t stamp) {
        Check(RegSetValueExW(key, L"LastNotificationAddedTime", 0, REG_QWORD,
            reinterpret_cast<const BYTE*>(&stamp), sizeof(stamp)) == ERROR_SUCCESS);
    };
    QQNotificationSignal signal;
    const auto read = [&] {
        Check(WaitForSingleObject(signal.Handle(), 500) == WAIT_OBJECT_0);
        return signal.Consume();
    };
    write(1000);
    Check(signal.Open(HKEY_CURRENT_USER, path.c_str()));
    Check(WaitForSingleObject(signal.Handle(), 0) == WAIT_TIMEOUT);
    write(1010); Check(read() == 1010);
    // Windows may elide a write of identical data. Change a different value
    // to verify that a wake with the same notification time is ignored.
    DWORD extra = 7;
    Check(RegSetValueExW(key,L"Unrelated",0,REG_DWORD,reinterpret_cast<const BYTE*>(&extra),sizeof(extra)) == ERROR_SUCCESS);
    Check(read() == 0);
    write(1009); Check(read() == 0);
    write(1020); Check(read() == 1020);
    DWORD disabled = 0;
    Check(RegSetValueExW(key,L"Enabled",0,REG_DWORD,reinterpret_cast<const BYTE*>(&disabled),sizeof(disabled)) == ERROR_SUCCESS);
    Check(read() == 0);
    write(1030); Check(read() == 0);
    signal.Close();
    Check(!signal.Handle());
    RegCloseKey(key);
    Check(RegDeleteKeyW(HKEY_CURRENT_USER, path.c_str()) == ERROR_SUCCESS);

    QQNotificationPairs pairs;
    Check(!pairs.Signal(100000000)); Check(!pairs.Signal(105000000));
    Check(pairs.Preview(103000000) == 105000000);
    Check(pairs.Preview(98000000) == 100000000);
    Check(!pairs.Preview(200000000)); Check(pairs.Signal(201000000) == 200000000);
    Check(!pairs.Signal(202000000)); Check(!pairs.Preview(300000000));
}
void SendAttention(HWND receiver, HWND source) {
    DWORD_PTR result = 0;
    Check(SendMessageTimeoutW(receiver, RegisterWindowMessageW(L"SHELLHOOK"), HSHELL_FLASH,
                              reinterpret_cast<LPARAM>(source), SMTO_ABORTIFHUNG, 1000, &result) != 0);
}
}
int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--attention-fixture") == 0) return FixtureMain(false);
    if (argc == 2 && std::strcmp(argv[1], "--tray-fixture") == 0) return FixtureMain(true);
    if (argc == 2 && std::strcmp(argv[1], "--tray-activation") == 0) {
        CheckTrayActivation();
        std::cout << "PASS: QQ tray and minimized restores keep content clickable for popup and history\n";
        return 0;
    }
    CheckNotificationText();
    CheckQQSignal();
    Check(IsQQNotificationSource(L"QQ"));
    for (const auto* source : {L"", L"qq", L"QQMusic", L"Tencent.QQMusic", L"NotQQ", L"QQ.exe", L"QQ "})
        Check(!IsQQNotificationSource(source));
    Check(IsQQExecutablePath(L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQMusic", L"C:\\Apps\\Tencent\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\Tencent\\QQMusic.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"\\\\remote\\share\\QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"qq://open/QQ.exe"));
    Check(!MatchesInstalledNotificationApp("qq", L"QQ", L"C:\\Apps\\QQ.exe --payload"));
    Check(MatchesInstalledNotificationApp("wechat", L"D:\\Apps\\Weixin\\WEIXIN.EXE", L"d:\\apps\\weixin\\Weixin.exe"));
    Check(!MatchesInstalledNotificationApp("wechat", L"D:\\Other\\Weixin.exe", L"D:\\Apps\\Weixin\\Weixin.exe"));
    for (const auto* path : {L"", L"C:\\QQMusic.exe", L"C:\\NotQQ.exe", L"C:\\QQ.exe.bak", L"C:\\QQ.exe\\Other.exe"})
        Check(!IsQQExecutablePath(path));
    using A = QQNotificationAccess; using C = QQNotificationChannel;
    Check(SelectQQNotificationChannel(true, false, A::Allowed, true) == C::System);
    Check(SelectQQNotificationChannel(true, true, A::Allowed, true) == C::System);
    Check(SelectQQNotificationChannel(true, false, A::Denied, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Denied, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Denied, true) == C::Attention);
    Check(SelectQQNotificationChannel(true, false, A::Unspecified, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, false, A::Unavailable, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Unspecified, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Allowed, false) == C::Attention);
    Check(SelectQQNotificationChannel(true, true, A::Unavailable, false) == C::Attention);
    Check(SelectQQNotificationChannel(false, false, A::Allowed, true) == C::Disabled);
    {
        QQNotificationDeduplicator seen;
        seen.Reset(1000);
        Check(!seen.Accept(10, 999));  // Initial baseline does not replay history.
        Check(seen.CanAccept(10, 1000));
        Check(seen.CanAccept(10, 1000)); // Failed payload construction does not consume a key.
        Check(seen.Accept(10, 1000));  // An event during baseline loading survives.
        Check(!seen.Accept(10, 1000)); // Event then full snapshot is one delivery.
        Check(seen.Accept(11, 1001));  // Full snapshot then event also deduplicates.
        Check(!seen.Accept(11, 1001));
        Check(seen.Accept(10, 1002));  // Windows numeric IDs may be reused.
        Check(!seen.Accept(10, 1000)); // Removal never forgets the old delivery.
        seen.Reset(2000);             // Disable/re-enable establishes a new baseline.
        Check(!seen.Accept(10, 1002));
        Check(seen.Accept(10, 2000));
        seen.Reset(1000);
        for (std::uint32_t id = 0; id < QQNotificationDeduplicator::Capacity + 4; ++id)
            Check(seen.Accept(id, 1000 + id));
        Check(!seen.Accept(0, 1000));  // Evicted keys cannot be replayed by snapshots.
        Check(seen.Accept(9000, 9999));
    }
    Check(IsWeChatExecutablePath(L"C:\\Program Files\\Tencent\\WeChat\\WeChat.exe"));
    Check(IsWeChatExecutablePath(L"D:\\Apps\\Weixin\\WEIXIN.EXE"));
    Check(IsWeChatNotificationSource(L"C:\\Program Files\\Tencent\\WeChat\\WeChat.exe"));
    Check(IsWeChatNotificationSource(L"D:\\Apps\\Tencent\\Weixin\\WEIXIN.EXE"));
    Check(IsWeChatNotificationSource(L"{6D809377-6AF0-444B-8957-A3773F02200E}\\Tencent\\Weixin\\Weixin.exe"));
    Check(!IsWeChatNotificationSource(L"C:\\Other\\WeChat.exe"));
    Check(!IsWeChatNotificationSource(L"{6D809377-6AF0-444B-8957-A3773F02200E}\\Other\\Weixin\\Weixin.exe"));
    Check(!IsWeChatNotificationSource(L"weixin.exe"));
    Check(!IsWeChatNotificationSource(L"C:\\Tencent\\Weixin\\WeChat.exe --body"));
    for (const auto* path : {L"", L"C:\\WeChat.exe\\Other.exe", L"C:\\NotWeChat.exe", L"C:\\WeChat.exe.bak"})
        Check(!IsWeChatExecutablePath(path));
    Check(IsMailMasterExecutablePath(L"C:\\Program Files (x86)\\Netease\\MailMaster\\Application\\5.2\\mailmaster.exe"));
    Check(IsMailMasterExecutablePath(L"D:\\Apps\\MailMaster\\mailmaster.exe"));
    Check(IsMailMasterExecutablePath(L"mailmaster.exe"));
    for (const auto* path : {L"", L"C:\\MailMaster.exe\\Other.exe", L"C:\\NotMailMaster.exe", L"C:\\mailmaster.exe.bak"})
        Check(!IsMailMasterExecutablePath(path));
    Check(IsMailMasterNotificationSource(L"C:\\Program Files (x86)\\Netease\\MailMaster\\Application\\5.2\\mailmaster.exe"));
    Check(IsMailMasterNotificationSource(L"{7C5A40EF-A0FB-4BFC-874A-C0F2E0B9FA8E}\\Netease\\MailMaster\\Application\\5.2\\mailmaster.exe"));
    Check(IsMailMasterNotificationSource(L"NetEase.MailMaster"));
    Check(IsMailMasterNotificationSource(L"NetEase.MailMaster.Desktop"));
    Check(!IsMailMasterNotificationSource(L"C:\\Other\\mailmaster.exe"));
    Check(!IsMailMasterNotificationSource(L"Other.MailMaster"));
    Check(!IsMailMasterNotificationSource(L"网易邮箱大师"));
    Check(MatchesInstalledNotificationApp("mail", L"NetEase.MailMaster", L"C:\\Program Files (x86)\\Netease\\MailMaster\\Application\\5.2\\mailmaster.exe"));
    Check(!MatchesInstalledNotificationApp("mail", L"NetEase.MailMaster", L"C:\\Other\\mailmaster.exe"));
    Check(!MatchesInstalledNotificationApp("mail", L"NetEase.MailMaster", L"C:\\Program Files\\Netease\\MailMaster\\Other.exe"));
    const auto start = std::chrono::steady_clock::now();
    IslandNotificationReceiver receiver;
    const auto state = receiver.Snapshot();
    Check(state.qq == "disabled" && state.wechat == "disabled" && state.mail == "disabled");
    Check(!state.qqRealtime);
    Check(!receiver.RequestAccess());
    Check(receiver.Drain().empty());
    receiver.Configure({false, true, true, true});
    Check(receiver.Snapshot().qq == "disabled");
    Check(receiver.Snapshot().wechat == "disabled");
    Check(receiver.Snapshot().mail == "disabled");
    Check(!receiver.Snapshot().qqRealtime);
    Check(!receiver.RequestAccess());
    Check(!receiver.OpenApp("wechat"));
    Check(!receiver.OpenApp("qq"));
    Check(!receiver.OpenApp("mail"));
    UINT32 packageLength = 0;
    if (GetCurrentPackageFullName(&packageLength, nullptr) == APPMODEL_ERROR_NO_PACKAGE) {
        AttentionFixture fixture; fixture.Start();
        receiver.Configure({true, true, false, false});
        Check(!receiver.RequestAccess());
        // The real listener can spend up to ten seconds waiting for the initial Windows snapshot.
        EventuallyAt([&] { const auto value = receiver.Snapshot().qq; return value != "access-required" && value != "requesting"; },
                     __LINE__, 12000);
        Check(receiver.Snapshot().wechat == "disabled");
        if (receiver.Snapshot().qq == "attention") {
            const auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
            Check(hook != nullptr);
            SendAttention(hook, hook);
            Check(receiver.Drain().empty());
            SendAttention(hook, fixture.window);
            const auto first = receiver.Drain();
            Check(first.size() == 1 && first[0].source == "qq" && first[0].title.empty() && first[0].body.empty());
            SendAttention(hook, fixture.window);
            Check(receiver.Drain().empty());
        } else Check(receiver.Snapshot().qq == "connected" || receiver.Snapshot().qq == "package-required");
        receiver.Configure({true, false, true, false});
        EventuallyAt([&] {
            const auto status = receiver.Snapshot().wechat;
            return status == "connected" || status == "listening";
        }, __LINE__);
        Check(receiver.Snapshot().qq == "disabled");
        Check(receiver.Snapshot().mail == "disabled");
        Check(!receiver.Snapshot().qqRealtime);
        const auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        Check(receiver.Drain().empty());
        receiver.Configure({});
        Eventually([&] { return FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver") == nullptr; });
        Check(receiver.Snapshot().qq == "disabled" && receiver.Snapshot().wechat == "disabled" &&
              receiver.Snapshot().mail == "disabled");
        receiver.Configure({true, false, false, false, true});
        EventuallyAt([&] {
            const auto status = receiver.Snapshot().mail;
            return status == "connected" || status == "error";
        }, __LINE__, 12000);
        if (receiver.Snapshot().mail == "connected")
            Check(receiver.Snapshot().wechat == "disabled" && receiver.Snapshot().qq == "disabled");
        receiver.Configure({});
    }
    {
        // The application source is an isolated, hidden test child. No real
        // chat content, Windows permission prompt or user application is used.
        AttentionFixture fixture; fixture.Start(L"WeChat.exe");
        WakeProbe probe;
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 17);
        receiver.Configure({true, false, true, false});
        Eventually([&] {
            const auto status = receiver.Snapshot().wechat;
            return status == "connected" || status == "listening";
        });
        auto hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        Eventually([&] { return probe.count == 1; });
        Check(probe.cookie == 17 && probe.valid);
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 17);
        SendAttention(hook, fixture.window);
        PumpMessages(); Check(probe.count == 1);
        const auto pending = receiver.Drain();
        Check(pending.size() == 1 && pending[0].source == "wechat" && pending[0].title.empty() && pending[0].body.empty());

        receiver.SetWakeTarget(nullptr, 0, 0);
        receiver.Configure({});
        receiver.Configure({true, false, true, false});
        Eventually([&] {
            const auto status = receiver.Snapshot().wechat;
            return status == "connected" || status == "listening";
        });
        hook = FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver");
        Check(hook != nullptr);
        SendAttention(hook, fixture.window);
        PumpMessages(); Check(probe.count == 1);
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 29);
        Eventually([&] { return probe.count == 2; });
        Check(probe.cookie == 29 && probe.valid);
        Check(receiver.Drain().size() == 1);

        receiver.Configure({});
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 31);
        PumpMessages(); Check(probe.count == 2);
        receiver.SetWakeTarget(nullptr, 0, 0);
        const auto shutdown = std::chrono::steady_clock::now();
        receiver.Shutdown();
        Check(std::chrono::steady_clock::now() - shutdown < std::chrono::seconds(2));
        receiver.SetWakeTarget(probe.window, ReceiverWakeMessage, 41);
        receiver.Configure({true, false, true, false});
        PumpMessages(); Check(probe.count == 2);
        Check(FindWindowForProcess(GetCurrentProcessId(), L"LumeIslandNotificationReceiver") == nullptr);
    }
    receiver.Shutdown();
    Check(receiver.Drain().empty());
    Check(!receiver.RequestAccess());
    Check(!receiver.Snapshot().qqRealtime);
    Check(std::chrono::steady_clock::now() - start < std::chrono::seconds(18));
}
