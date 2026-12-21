#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace lume::platform::windows {

namespace frame_clock_logic {
inline constexpr double kBoostHoldCooldownSec = 2.0;
inline constexpr int kFastSpinThreshold = 4;
inline constexpr double kFallbackRetrySec = 15.0;

inline bool IsFastSpin(double waitElapsedMs, double frameIntervalMs) {
    return waitElapsedMs < 0.35 && frameIntervalMs < 1.5;
}

inline int ClampDisplayRefreshHz(DWORD rawHz) {
    if (rawHz < 60) return 120;
    if (rawHz > 240) return 240;
    return static_cast<int>(rawHz);
}

inline bool ShouldReleaseHighRefreshBoost(bool boosted, bool animating, double nowSec, double holdUntilSec) {
    return boosted && !animating && nowSec >= holdUntilSec;
}

inline bool ShouldRetryHardwareVBlank(double nowSec, double fallbackSinceSec) {
    return fallbackSinceSec > 0.0 && (nowSec - fallbackSinceSec) >= kFallbackRetrySec;
}

inline double ComputeNextFrameDeadline(double nowSec, double prevDeadlineSec, double periodSec) {
    const double safePeriod = std::clamp(periodSec, 1.0 / 240.0, 1.0 / 60.0);
    if (prevDeadlineSec <= 0.0 || nowSec >= prevDeadlineSec + safePeriod * 1.5 ||
        prevDeadlineSec > nowSec + safePeriod * 2.0) {
        return nowSec + safePeriod;
    }
    double next = prevDeadlineSec + safePeriod;
    if (next <= nowSec + 0.0004) {
        next = nowSec + safePeriod;
    }
    return next;
}
}  // namespace frame_clock_logic

// Posts `message` to `window` once per refresh of the display the window is on
// (that output's vblank) while running, so animations step in time with the
// screen instead of a 15.6 ms timer.
// Features:
//  - Win11 DRR boost via DCompositionBoostCompositorClock with a 2.0s idle
//    hysteresis cooldown so brief pauses don't thrash display refresh rate.
//  - Occluded / virtual-display fast-spin detection with automatic fallback
//    to a CREATE_WAITABLE_TIMER_HIGH_RESOLUTION anchored deadline loop locked
//    to the display's actual refresh rate (60..240 Hz).
class FrameClock final {
public:
    FrameClock() = default;
    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;
    ~FrameClock() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
            active_ = false;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
        ReleaseBoostResources();
        if (highResTimer_) {
            CloseHandle(highResTimer_);
            highResTimer_ = nullptr;
        }
    }
    void Start(HWND window, UINT message) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            window_ = window;
            message_ = message;
            active_ = true;
            // A queued frame may belong to the previous target window. Start a
            // new generation and clear the latch so a destroyed target can
            // never leave the next target waiting forever.
            pending_ = false;
            ++generation_;
            boostHoldUntilSec_ = NowSec() + frame_clock_logic::kBoostHoldCooldownSec;
        }
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        wake_.notify_all();
    }
    void Pause() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_ = false;
            pending_ = false;
            if (boosted_) {
                boostHoldUntilSec_ = NowSec() + frame_clock_logic::kBoostHoldCooldownSec;
            }
        }
        wake_.notify_all();
    }
    void Consumed() { pending_ = false; }
    bool Running() const { return active_; }
    // QueryPerformanceCounter value of the last vblank of the window's display
    // the clock waited for; 0 before the first one, or while only fallback works.
    std::int64_t LastVBlank() const { return lastVBlank_; }

private:
    static double NowSec() {
        static const double invFreq = [] {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f.QuadPart > 0 ? 1.0 / static_cast<double>(f.QuadPart) : 1e-7;
        }();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart) * invFreq;
    }

    static int QueryMonitorRefreshHz(HWND window) {
        const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency >= 24) {
                return frame_clock_logic::ClampDisplayRefreshHz(mode.dmDisplayFrequency);
            }
        }
        return 120;
    }

    void EnsureBoostLoaded() {
        if (dcompLoaded_) return;
        dcompLoaded_ = true;
        dcomp_ = LoadLibraryW(L"dcomp.dll");
        if (dcomp_) {
            boostClock_ = reinterpret_cast<BoostClockFn>(
                reinterpret_cast<void*>(GetProcAddress(dcomp_, "DCompositionBoostCompositorClock")));
        }
    }

    void SetBoost(bool on) {
        if (boosted_ == on) return;
        EnsureBoostLoaded();
        if (boostClock_) {
            boostClock_(on ? TRUE : FALSE);
        }
        boosted_ = on;
    }

    void ReleaseBoostResources() {
        if (boosted_ && boostClock_) {
            boostClock_(FALSE);
            boosted_ = false;
        }
        if (dcomp_) {
            FreeLibrary(dcomp_);
            dcomp_ = nullptr;
            boostClock_ = nullptr;
        }
        dcompLoaded_ = false;
    }

    void WaitHighResTimer(HWND window, double& deadlineSec) {
        if (!highResTimer_) {
            highResTimer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                   TIMER_ALL_ACCESS);
            if (!highResTimer_) highResTimer_ = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        }
        const double now = NowSec();
        const int hz = QueryMonitorRefreshHz(window);
        const double periodSec = 1.0 / static_cast<double>(hz);
        deadlineSec = frame_clock_logic::ComputeNextFrameDeadline(now, deadlineSec, periodSec);
        const double waitSec = deadlineSec - now;
        if (waitSec > 0.0002 && highResTimer_) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(std::llround(waitSec * 1e7));
            if (due.QuadPart < 0 && SetWaitableTimer(highResTimer_, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(highResTimer_, 50);
                return;
            }
        }
        Sleep(static_cast<DWORD>(std::clamp(std::lround(periodSec * 1000.0), 4L, 16L)));
    }

    void Run() {
        int fastSpinStreak = 0;
        bool useTimerPacing = false;
        double fallbackSinceSec = 0.0;
        double timerDeadlineSec = 0.0;
        double lastFrameSec = 0.0;

        for (;;) {
            HWND window = nullptr;
            UINT message = 0;
            std::uint64_t generation = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                while (!quit_ && !active_) {
                    if (boosted_) {
                        const double now = NowSec();
                        if (frame_clock_logic::ShouldReleaseHighRefreshBoost(boosted_, false, now, boostHoldUntilSec_)) {
                            SetBoost(false);
                            continue;
                        }
                        const auto remainMs = static_cast<int>(
                            std::clamp(std::ceil((boostHoldUntilSec_ - now) * 1000.0), 10.0, 2500.0));
                        wake_.wait_for(lock, std::chrono::milliseconds(remainMs),
                                       [this] { return quit_ || active_; });
                    } else {
                        wake_.wait(lock, [this] { return quit_ || active_; });
                    }
                }
                if (quit_) {
                    SetBoost(false);
                    return;
                }
                window = window_;
                message = message_;
                generation = generation_;
                if (!useTimerPacing) SetBoost(true);
            }

            const double beforeWait = NowSec();
            if (useTimerPacing && frame_clock_logic::ShouldRetryHardwareVBlank(beforeWait, fallbackSinceSec)) {
                useTimerPacing = false;
                fastSpinStreak = 0;
                fallbackSinceSec = 0.0;
                timerDeadlineSec = 0.0;
            }

            bool synced = false;
            if (useTimerPacing) {
                WaitHighResTimer(window, timerDeadlineSec);
            } else {
                synced = vblank_.Wait(window);
                if (!synced) {
                    if (FAILED(DwmFlush())) {
                        useTimerPacing = true;
                        fallbackSinceSec = NowSec();
                        WaitHighResTimer(window, timerDeadlineSec);
                    }
                }
                const double afterWait = NowSec();
                const double waitElapsedMs = (afterWait - beforeWait) * 1000.0;
                const double frameIntervalMs = lastFrameSec > 0.0 ? (afterWait - lastFrameSec) * 1000.0 : 16.0;
                if (frame_clock_logic::IsFastSpin(waitElapsedMs, frameIntervalMs)) {
                    if (++fastSpinStreak >= frame_clock_logic::kFastSpinThreshold) {
                        useTimerPacing = true;
                        fallbackSinceSec = afterWait;
                        timerDeadlineSec = afterWait;
                        SetBoost(false);
                    }
                } else {
                    fastSpinStreak = 0;
                }
            }

            const double afterFrame = NowSec();
            lastFrameSec = afterFrame;
            if (synced) {
                LARGE_INTEGER at{};
                QueryPerformanceCounter(&at);
                lastVBlank_ = at.QuadPart;
            }
            if (!active_ || generation_.load() != generation) continue;
            if (!pending_.exchange(true) && !PostMessageW(window, message, 0, 0)) pending_ = false;
        }
    }

    // The vblank of the output showing a window. Used only on the clock
    // thread; DXGI is loaded on demand so users need no extra link library.
    class VBlank final {
    public:
        VBlank() = default;
        VBlank(const VBlank&) = delete;
        VBlank& operator=(const VBlank&) = delete;
        ~VBlank() { Reset(); if (factory_) factory_->Release(); if (dxgi_) FreeLibrary(dxgi_); }
        bool Wait(HWND window) {
            const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY);
            if (!output_ || monitor != monitor_ || (factory_ && !factory_->IsCurrent())) Resolve(monitor);
            if (output_ && SUCCEEDED(output_->WaitForVBlank())) return true;
            Reset();  // a removed or changed display: resolve again next frame
            return false;
        }
    private:
        void Reset() { if (output_) { output_->Release(); output_ = nullptr; } monitor_ = nullptr; }
        void Resolve(HMONITOR monitor) {
            Reset();
            if (factory_ && !factory_->IsCurrent()) { factory_->Release(); factory_ = nullptr; }
            if (!factory_) {
                if (!dxgi_) dxgi_ = LoadLibraryW(L"dxgi.dll");
                using Create = HRESULT(WINAPI*)(REFIID, void**);
                const auto create = dxgi_ ? reinterpret_cast<Create>(
                    reinterpret_cast<void*>(GetProcAddress(dxgi_, "CreateDXGIFactory1"))) : nullptr;
                if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory_)))) {
                    factory_ = nullptr;
                    return;
                }
            }
            IDXGIAdapter1* adapter = nullptr;
            for (UINT a = 0; !output_ && SUCCEEDED(factory_->EnumAdapters1(a, &adapter)); ++a) {
                IDXGIOutput* candidate = nullptr;
                for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &candidate)); ++o) {
                    DXGI_OUTPUT_DESC description{};
                    if (SUCCEEDED(candidate->GetDesc(&description)) && description.Monitor == monitor) {
                        output_ = candidate;
                        break;
                    }
                    candidate->Release();
                }
                adapter->Release();
            }
            if (output_) monitor_ = monitor;
        }
        HMODULE dxgi_ = nullptr;
        IDXGIFactory1* factory_ = nullptr;
        IDXGIOutput* output_ = nullptr;
        HMONITOR monitor_ = nullptr;
    };

    using BoostClockFn = DWORD(WINAPI*)(BOOL);

    VBlank vblank_;
    HMODULE dcomp_ = nullptr;
    BoostClockFn boostClock_ = nullptr;
    HANDLE highResTimer_ = nullptr;
    bool dcompLoaded_ = false;
    bool boosted_ = false;
    double boostHoldUntilSec_ = 0.0;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    HWND window_ = nullptr;
    UINT message_ = 0;
    std::atomic<bool> active_{false}, pending_{false};
    std::atomic<std::uint64_t> generation_{0};
    std::atomic<std::int64_t> lastVBlank_{0};
    bool quit_ = false;
};
}  // namespace lume::platform::windows
