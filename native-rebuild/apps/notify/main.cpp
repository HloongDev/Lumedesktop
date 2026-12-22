#include "platform/windows/reminder/cli_reminders.h"
#include "platform/windows/reminder/cli_transport.h"
#include "platform/windows/text_util.h"
#include "platform/windows/todo/windows_local_time.h"
#include "vendor/nlohmann/json.hpp"
#include <iostream>

using namespace lume::platform::windows;

namespace {
const char* Help = R"(LumeNotify - local reminders / 本地提醒
  LumeNotify [--dry-run] add --message TEXT [--title TEXT] [--id ID]
             [--after DURATION | --at [YYYY-MM-DDT]HH:MM[:SS]]
             [--every DURATION [--count N]] [--channel auto|island|popup|tray]
  LumeNotify list
  LumeNotify cancel ID

Durations / 时长: 30s, 10m, 2h, 1d. Minimum repeat / 最短重复间隔: 10s.
Without a start time, send now or after one repeat interval.
未指定开始时间时立即提醒，周期提醒默认在一个间隔后首次触发。
Use local time. A clock without a date means its next occurrence.
使用本地时间，省略日期时取下一次到达该时刻的时间。
)";

void Print(const std::string& value) {
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(output, &mode)) {
        const auto wide = lume::text::Wide(value + "\n");
        WriteConsoleW(output, wide.data(), static_cast<DWORD>(wide.size()), nullptr, nullptr);
    } else
        std::cout << value << '\n';
}

struct Client {
    HWND shell = nullptr;
    std::string reply;

    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto* self = reinterpret_cast<Client*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_COPYDATA && self && reinterpret_cast<HWND>(w) == self->shell) {
            const auto data = cli_transport::Read(reinterpret_cast<COPYDATASTRUCT*>(l), cli_transport::Reply);
            if (data.empty()) return 0;
            self->reply.assign(data);
            return 1;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    std::string Run(const std::string& request) {
        while ((shell = FindWindowExW(nullptr, shell, cli_transport::RuntimeClass, nullptr)) != nullptr)
            if (cli_transport::Sibling(shell, L"LumeShell.exe")) break;
        if (!shell) return R"({"ok":false,"error":"shell-not-running"})";
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = Procedure;
        wc.lpszClassName = L"LumeNotifyClient";
        if (!RegisterClassW(&wc)) return R"({"ok":false,"error":"client-window"})";
        const auto client =
            CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (!client) return R"({"ok":false,"error":"client-window"})";
        const bool sent = cli_transport::Send(shell, client, cli_transport::Request, request);
        DestroyWindow(client);
        return sent ? reply : R"({"ok":false,"error":"unconfirmed"})";
    }
};
} // namespace

int wmain(int argc, wchar_t** argv) {
    using Json = nlohmann::json;
    if (argc == 1 || (argc == 2 && std::wstring_view(argv[1]) == L"--help")) {
        Print(Help);
        return 0;
    }
    const bool preview = std::wstring_view(argv[1]) == L"--dry-run";
    auto args = Json::array();
    for (int i = preview ? 2 : 1; i < argc; ++i) args.push_back(lume::text::Utf8(argv[i]));
    const auto request = args.dump();
    if (request.size() > cli_transport::MaxRequest) {
        Print(R"({"ok":false,"error":"request-too-large"})");
        return 2;
    }
    const auto result = preview ? CliReminders::Preview(request, WindowsLocalTime::NowMillis(), WindowsLocalTime{})
                                : Client{}.Run(request);
    const auto reply = Json::parse(result, nullptr, false);
    if (!reply.is_object()) {
        Print(R"({"ok":false,"error":"invalid-reply"})");
        return 1;
    }
    Print(result);
    return reply.contains("ok") && reply["ok"] == true ? 0 : 1;
}
