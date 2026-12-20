#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cwchar>

namespace lume::platform::windows::perf {

// Three-tier power & resource scheduling state machine inspired by MacDock:
// - Interactive: UI spring animation in progress -> run at native refresh rate,
//   background telemetry / non-essential timers yield to avoid contention.
// - SilentIdle: Desktop settled -> 0% idle CPU, trim VRAM & working set after
//   a sustained idle interval.
// - FrozenBackground: Session locked or fullscreen exclusive game -> pause
//   background telemetry and glass compositor wakeups until unlocked/resumed.
enum class PowerTier : std::uint8_t {
    Interactive = 0,
    SilentIdle = 1,
    FrozenBackground = 2,
};

struct StateStorage {
    std::atomic<int> activeAnimations{0};
    std::atomic<bool> sessionLocked{false};
    std::atomic<bool> fullscreenOrGame{false};
    std::atomic<bool> powerSaver{false};
    std::atomic<ULONGLONG> lastActivityMs{0};
    std::atomic<ULONGLONG> lastTrimMs{0};
};

inline StateStorage& Storage() noexcept {
    static StateStorage s;
    return s;
}

inline void TouchActivity(ULONGLONG nowMs = GetTickCount64()) noexcept {
    Storage().lastActivityMs.store(nowMs, std::memory_order_relaxed);
}

inline void BeginUiAnimation() noexcept {
    Storage().activeAnimations.fetch_add(1, std::memory_order_relaxed);
    TouchActivity();
}

inline void EndUiAnimation() noexcept {
    auto& count = Storage().activeAnimations;
    int prev = count.load(std::memory_order_relaxed);
    while (prev > 0 && !count.compare_exchange_weak(prev, prev - 1, std::memory_order_relaxed)) {
    }
    TouchActivity();
}

class ScopedUiAnimation final {
public:
    ScopedUiAnimation() noexcept = default;
    explicit ScopedUiAnimation(bool active) noexcept { SetActive(active); }
    ~ScopedUiAnimation() { SetActive(false); }
    ScopedUiAnimation(const ScopedUiAnimation&) = delete;
    ScopedUiAnimation& operator=(const ScopedUiAnimation&) = delete;

    void SetActive(bool active) noexcept {
        if (active_ == active) return;
        active_ = active;
        if (active_) BeginUiAnimation();
        else EndUiAnimation();
    }
    bool Active() const noexcept { return active_; }

private:
    bool active_ = false;
};

inline bool IsUiAnimating() noexcept {
    return Storage().activeAnimations.load(std::memory_order_relaxed) > 0;
}

inline void SetSessionLocked(bool locked) noexcept {
    Storage().sessionLocked.store(locked, std::memory_order_relaxed);
    if (!locked) TouchActivity();
}

inline bool IsSessionLocked() noexcept {
    return Storage().sessionLocked.load(std::memory_order_relaxed);
}

inline void SetFullscreenOrGameActive(bool active) noexcept {
    Storage().fullscreenOrGame.store(active, std::memory_order_relaxed);
    if (!active) TouchActivity();
}

inline bool IsFullscreenOrGameActive() noexcept {
    return Storage().fullscreenOrGame.load(std::memory_order_relaxed);
}

inline void SetPowerSaverActive(bool active) noexcept {
    Storage().powerSaver.store(active, std::memory_order_relaxed);
}

inline bool IsPowerSaverActive() noexcept {
    return Storage().powerSaver.load(std::memory_order_relaxed);
}

inline void RefreshSystemPowerSaver() noexcept {
    SYSTEM_POWER_STATUS status{};
    if (GetSystemPowerStatus(&status)) {
        SetPowerSaverActive((status.SystemStatusFlag & 1) != 0);
    }
}

inline PowerTier CurrentPowerTier() noexcept {
    if (IsSessionLocked() || IsFullscreenOrGameActive()) {
        return PowerTier::FrozenBackground;
    }
    if (IsUiAnimating()) {
        return PowerTier::Interactive;
    }
    return PowerTier::SilentIdle;
}

inline bool IsFrozen() noexcept {
    return IsSessionLocked() || IsFullscreenOrGameActive();
}

// Background UI ticks (spectrum bars, tray polling, non-critical refreshes)
// yield while animations play or when the session is frozen.
inline bool ShouldSkipBackgroundTick() noexcept {
    return IsUiAnimating() || IsFrozen();
}

// Heavy telemetry (CPU/GPU/RAM/network polling) pauses when frozen or in OS
// Battery Saver mode.
inline bool ShouldSkipHeavyTelemetry() noexcept {
    return IsFrozen() || IsPowerSaverActive();
}

// Returns true once after the UI has been silently idle for `idleThresholdMs`,
// rate-limited by `minIntervalMs` so working-set trimming does not thrash.
inline bool ConsumeIdleTrimDue(ULONGLONG nowMs,
                               ULONGLONG idleThresholdMs = 20000,
                               ULONGLONG minIntervalMs = 60000) noexcept {
    if (IsUiAnimating()) return false;
    auto& s = Storage();
    const ULONGLONG lastActivity = s.lastActivityMs.load(std::memory_order_relaxed);
    if (lastActivity == 0) {
        s.lastActivityMs.store(nowMs, std::memory_order_relaxed);
        return false;
    }
    if (nowMs < lastActivity || (nowMs - lastActivity) < idleThresholdMs) return false;
    const ULONGLONG lastTrim = s.lastTrimMs.load(std::memory_order_relaxed);
    if (lastTrim != 0 && nowMs >= lastTrim && (nowMs - lastTrim) < minIntervalMs) return false;
    if (lastTrim >= lastActivity && !IsFrozen()) return false;
    s.lastTrimMs.store(nowMs, std::memory_order_relaxed);
    return true;
}

// Releases unused physical pages back to the OS standby list without
// discarding live allocations.
inline void TrimProcessWorkingSet() noexcept {
    SetProcessWorkingSetSizeEx(GetCurrentProcess(),
                               static_cast<SIZE_T>(-1),
                               static_cast<SIZE_T>(-1),
                               0);
}

// Pure heuristic to classify integrated / shared-memory GPUs (Intel UHD/Iris,
// AMD Radeon iGPU, Qualcomm Adreno, or WARP software adapter) vs discrete GPUs.
// Integrated GPUs share system memory bandwidth with CPU, so glass shaders
// benefit significantly from lighter blur kernels and tighter shadow bounds.
inline bool IsIntegratedGpuAdapter(UINT vendorId,
                                   std::uint64_t dedicatedVideoMemoryBytes,
                                   const wchar_t* description) noexcept {
    constexpr std::uint64_t kDiscreteThreshold = 1536ull * 1024ull * 1024ull;  // 1.5 GB
    // Microsoft Basic Render Driver (WARP) -> always light profile
    if (vendorId == 0x1414) return true;
    // Less than 1.5 GB dedicated VRAM is almost universally an iGPU / shared-RAM GPU
    if (dedicatedVideoMemoryBytes < kDiscreteThreshold) return true;
    if (description) {
        if (std::wcsstr(description, L"UHD Graphics") != nullptr ||
            std::wcsstr(description, L"Iris") != nullptr ||
            std::wcsstr(description, L"HD Graphics") != nullptr ||
            std::wcsstr(description, L"Radeon(TM) Graphics") != nullptr ||
            std::wcsstr(description, L"Radeon Graphics") != nullptr ||
            std::wcsstr(description, L"Adreno") != nullptr) {
            return true;
        }
    }
    return false;
}

}  // namespace lume::platform::windows::perf
