#pragma once
#include "platform/windows/material/liquid_support.h"
#include "platform/windows/material/material_api.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace lume::platform::windows {
namespace material_detail {
// Only query already attached surfaces. Opening settings must never load the
// renderer, ask for capture access, or interpret a starting frame as frost.
inline bool FrostFallback(HWND owner, bool retry) {
    HMODULE module = nullptr;
    if (!owner || !GetModuleHandleExW(0, L"LumeGlass.dll", &module)) return false;
    const auto address = GetProcAddress(module, "LumeMaterialFrostFallback");
    LumeMaterialFrostFallbackFn inspect = nullptr;
    static_assert(sizeof(inspect) == sizeof(address));
    std::memcpy(&inspect, &address, sizeof(inspect));
    const bool result = inspect && inspect(owner, retry ? 1 : 0);
    FreeLibrary(module);
    return result;
}

// Owner windows forward changes on their UI thread, including during modal
// menu loops. Only open editors need the message, never a polling timer.
inline thread_local std::vector<HWND> listeners;
}

inline bool IsFrostFallback(HWND owner) { return material_detail::FrostFallback(owner, false); }
inline bool RetryLiquid(HWND owner) { return SupportsLiquidGlass() && material_detail::FrostFallback(owner, true); }
inline bool AnyFrostFallback(const std::vector<HWND>& owners) {
    // A saved liquid choice is already frost on old systems even if the
    // component is disabled or has not opened its first window yet.
    return !SupportsLiquidGlass() || std::any_of(owners.begin(), owners.end(), IsFrostFallback);
}
inline bool RetryFrostFallbacks(const std::vector<HWND>& owners) {
    bool retried = false;
    for (const auto owner : owners) if (RetryLiquid(owner)) retried = true;
    return retried;
}

inline constexpr UINT MaterialFallbackChangedMessage = WM_APP + 0x5a2;
class MaterialFallbackListener final {
public:
    MaterialFallbackListener() = default;
    MaterialFallbackListener(const MaterialFallbackListener&) = delete;
    MaterialFallbackListener& operator=(const MaterialFallbackListener&) = delete;
    ~MaterialFallbackListener() { Listen(nullptr); }
    void Listen(HWND window) {
        if (window_ == window) return;
        auto& windows = material_detail::listeners;
        if (window_) windows.erase(std::remove(windows.begin(), windows.end(), window_), windows.end());
        window_ = window;
        if (window_) windows.push_back(window_);
    }
private:
    HWND window_ = nullptr;
};

inline void NotifyMaterialFallbackChanged(HWND owner) {
    for (const auto window : material_detail::listeners)
        PostMessageW(window, MaterialFallbackChangedMessage, 0, reinterpret_cast<LPARAM>(owner));
}
}
