#pragma once

#include <cstdint>
#include <unordered_map>

namespace lume_glass {

// Owned by the surface thread. Window events on unrelated applications can
// arrive every frame even when this lens has no usable background at all.
class CaptureActivity {
public:
    bool locked = false, displayOff = false, suspended = false;
    bool Paused() const noexcept { return locked || displayOff || suspended; }
    void Resume() noexcept { nextScan_ = 0; }
    void NoSource(std::uint64_t now) noexcept { nextScan_ = now + 1000; }
    unsigned Delay(std::uint64_t now) const noexcept {
        return nextScan_ > now ? static_cast<unsigned>(nextScan_ - now) : 0;
    }
private:
    std::uint64_t nextScan_ = 0;
};

// Only the parts of the HWND identity that affect capture. Moving/resizing a
// window or changing its title must not restart a failed activation loop.
struct CaptureTarget {
    std::uint32_t process, thread, windowClass, style;

    bool operator==(const CaptureTarget& other) const noexcept {
        return process == other.process && thread == other.thread &&
            windowClass == other.windowClass && style == other.style;
    }
};

struct CaptureFailure {
    std::uint32_t error = 0;
    unsigned count = 0;
    std::uint64_t retryAt = 0;

    bool Stopped() const noexcept { return retryAt == UINT64_MAX; }
    bool Due(std::uint64_t now) const noexcept { return !Stopped() && now >= retryAt; }
};

// Use the original 32-bit result, including NTSTATUS values returned directly
// by WGC. A rejected HWND must not disable capture of other applications.
inline constexpr bool RejectedCaptureTarget(std::uint32_t error) noexcept {
    switch (error) {
    case 0xc000000du: // STATUS_INVALID_PARAMETER
    case 0xd000000du: // HRESULT_FROM_NT(STATUS_INVALID_PARAMETER)
    case 0x80070057u: // E_INVALIDARG
    case 0x80070005u: // E_ACCESSDENIED for a source, not the permission gate
    case 0x80070006u: // E_HANDLE
    case 0x80070578u: // ERROR_INVALID_WINDOW_HANDLE
        return true;
    default: return false;
    }
}

inline constexpr bool CaptureServiceError(std::uint32_t error) noexcept {
    return error == 0x80070422u || // HRESULT_FROM_WIN32(ERROR_SERVICE_DISABLED)
           error == 0x80080005u || // CO_E_SERVER_EXEC_FAILURE
           error == 0x800706bau || // HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)
           error == 0x80010108u;   // RPC_E_DISCONNECTED
}

// Protected by the registry mutex. Entries contain no GPU/COM resources and
// outlive failed sessions, idle pruning and individual widget lifetimes.
template<class Window>
class CaptureRecovery {
public:
    bool CanStart(Window window, CaptureTarget target, std::uint64_t now) {
        if (probe_ || !service_.Due(now)) return false;
        const auto it = targets_.find(window);
        if (it == targets_.end()) return true;
        if (it->second.target == target) return it->second.failure.Due(now);
        targets_.erase(it);
        return true;
    }

    // Called under the same lock as CanStart, only after reserving a slot.
    void Starting(Window window) noexcept {
        if (service_.count) probe_ = window;
    }

    // StartCapture can succeed and the first frame can still fail.
    void FrameReady(Window window) {
        targets_.erase(window);
        if (probe_ == window) {
            service_ = {};
            probe_ = {};
        }
    }

    void Retired(Window window) noexcept {
        if (probe_ == window) probe_ = {};
    }

    CaptureFailure Failed(Window window, CaptureTarget target, std::uint32_t error, std::uint64_t now) {
        Retired(window);
        if (CaptureServiceError(error)) {
            // Coalesce errors from calls already in flight during an outage.
            if (error == 0x80070422u) service_ = {error, 1, UINT64_MAX};
            else if (service_.Due(now)) {
                service_.error = error;
                ++service_.count;
                service_.retryAt = service_.count >= 3 ? UINT64_MAX :
                    now + (service_.count == 1 ? 30000 : 60000);
            }
            return service_;
        }

        auto& entry = targets_[window];
        if (!(entry.target == target)) entry = {target, {}};
        auto& failure = entry.failure;
        constexpr unsigned delays[] = {1000, 2000, 4000, 8000, 16000, 30000, 60000};
        failure.error = error;
        ++failure.count;
        const unsigned limit = RejectedCaptureTarget(error) ? 2 : 8;
        failure.retryAt = failure.count >= limit ? UINT64_MAX : now + delays[failure.count - 1];
        return failure;
    }

    template<class IsLive>
    void Prune(IsLive live) {
        if (probe_ && !live(probe_)) probe_ = {};
        for (auto it = targets_.begin(); it != targets_.end();) {
            if (!live(it->first)) it = targets_.erase(it);
            else ++it;
        }
    }

    void Reset() {
        targets_.clear();
        service_ = {};
        probe_ = {};
    }

private:
    struct Entry { CaptureTarget target{}; CaptureFailure failure; };
    std::unordered_map<Window, Entry> targets_;
    CaptureFailure service_;
    Window probe_{};
};
} // namespace lume_glass
