#pragma once
#include <windows.h>
#include <string>
#include <string_view>

namespace lume::platform::windows::cli_transport {
inline constexpr wchar_t RuntimeClass[] = L"LumeLocalReminderRuntime";
inline constexpr ULONG_PTR Request = 0x4c4e5101, Reply = 0x4c4e5201;
inline constexpr DWORD MaxRequest = 8192, MaxReply = 256 * 1024;

// Use the matching installation on this desktop, even if a development
// build and the installed release both have a reminder window.
bool Sibling(HWND window, const wchar_t* executable);
std::string_view Read(const COPYDATASTRUCT*, ULONG_PTR tag);
bool Send(HWND target, HWND sender, ULONG_PTR tag, const std::string& data);
} // namespace lume::platform::windows::cli_transport
