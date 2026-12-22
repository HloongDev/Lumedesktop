#include "platform/windows/reminder/cli_transport.h"
#include <filesystem>

namespace lume::platform::windows::cli_transport {
bool Sibling(HWND window, const wchar_t* executable) {
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid)) return false;
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t other[32768]{}, self[32768]{};
    DWORD size = static_cast<DWORD>(std::size(other));
    const bool read = QueryFullProcessImageNameW(process, 0, other, &size) != FALSE;
    CloseHandle(process);
    const auto length = GetModuleFileNameW(nullptr, self, static_cast<DWORD>(std::size(self)));
    if (!read || !length || length >= std::size(self)) return false;
    const auto expected = std::filesystem::path(self).parent_path() / executable;
    return CompareStringOrdinal(other, static_cast<int>(size), expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::string_view Read(const COPYDATASTRUCT* data, ULONG_PTR tag) {
    if (!data || data->dwData != tag || !data->lpData || !data->cbData ||
        data->cbData > (tag == Request ? MaxRequest : MaxReply))
        return {};
    return {static_cast<const char*>(data->lpData), data->cbData};
}

bool Send(HWND target, HWND sender, ULONG_PTR tag, const std::string& data) {
    if (data.empty() || data.size() > (tag == Request ? MaxRequest : MaxReply)) return false;
    COPYDATASTRUCT packet{tag, static_cast<DWORD>(data.size()), const_cast<char*>(data.data())};
    DWORD_PTR accepted = 0;
    // The client must dispatch the synchronous reply during the request.
    const UINT flags = SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT | (tag == Reply ? SMTO_BLOCK : 0);
    return SendMessageTimeoutW(target, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
                               reinterpret_cast<LPARAM>(&packet), flags, tag == Request ? 5000 : 500, &accepted) &&
           accepted == 1;
}
} // namespace lume::platform::windows::cli_transport
