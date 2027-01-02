#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace lume::platform::windows {

// Use the OS build, not its servicing revision or localized release name.
// An unknown version must never start a live liquid capture.
inline DWORD MaterialWindowsBuild() noexcept {
    static const DWORD build = []() -> DWORD {
        using VersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        const auto ntdll = GetModuleHandleW(L"ntdll.dll");
        const auto address = ntdll ? GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
        VersionFn get = nullptr;
        static_assert(sizeof(get) == sizeof(address));
        std::memcpy(&get, &address, sizeof(get));
        OSVERSIONINFOW version{};
        version.dwOSVersionInfoSize = sizeof(version);
        return get && get(&version) == 0 ? version.dwBuildNumber : 0;
    }();
    return build;
}

inline constexpr bool SupportsLiquidGlass(DWORD build) noexcept {
    return build >= 26200; // Windows 11 25H2
}

inline bool SupportsLiquidGlass() noexcept {
    return SupportsLiquidGlass(MaterialWindowsBuild());
}

// The material ABI uses 1 for normal frost and 2 for the frosted panel.
// All other modes enter the liquid renderer, including legacy mode 4.
inline constexpr std::uint32_t EffectiveGlassMode(DWORD build, std::uint32_t requested) noexcept {
    return requested == 2 || SupportsLiquidGlass(build) ? requested : 1u;
}

} // namespace lume::platform::windows
