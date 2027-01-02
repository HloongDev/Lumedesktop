#pragma once
#include "liquid_support.h"

#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace lume_glass {

// A persistent capture capability/permission failure retires live capture,
// without preventing a wallpaper-only scene from using the graphics device.
struct CaptureCompatibilityFailure { HRESULT error; };

struct LiquidCapturePolicy {
    bool allowDesktopProjection = false;
    bool fastStartupPreview = false;
};

// Frost still needs a single wallpaper frame on these Explorer layouts.
// This is independent of whether a live liquid scene is permitted.
inline constexpr bool WallpaperStillProjection(DWORD build) noexcept {
    return build == 22621 || build == 26100;
}

inline constexpr LiquidCapturePolicy LiquidCaptureFor(DWORD build, std::uint32_t request) noexcept {
    if (!lume::platform::windows::SupportsLiquidGlass(build) || (request != 0 && request != 3)) return {};
    return {WallpaperStillProjection(build), build == 22621};
}

// The desktop projection repairs one unsupported HWND layout, never a
// permission, service, device or ordinary application capture error.
inline constexpr bool CanProjectDesktop(bool allowProjection, bool shellDesktop, HRESULT createResult) noexcept {
    return allowProjection && shellDesktop && createResult == E_INVALIDARG;
}

// A retained texture is still drawable after the private desktop stream
// stops. Count only consecutive empty reads while a visible consumer polls.
// Time spent covered/asleep isn't evidence of a stall, nor are identical
// pixels in successive frames (e.g. a paused wallpaper).
class ProjectionFrameWatch {
public:
    static constexpr std::uint64_t RecoveryFrames = 120;
    static bool ExpectFrames(std::uint64_t frames, HWND wallpaper, HWND stalledWallpaper) noexcept {
        return !frames || (wallpaper && wallpaper != stalledWallpaper);
    }
    void Reset() noexcept { since_ = lastPoll_ = 0; }
    bool Empty(std::uint64_t now, bool expectFrames) noexcept {
        if (!expectFrames) { Reset(); return false; }
        if (!lastPoll_ || now - lastPoll_ > 1000) since_ = now;
        lastPoll_ = now;
        return now - since_ >= 1500;
    }
private:
    std::uint64_t since_ = 0, lastPoll_ = 0;
};

// Let the control center present before its 1200 ms startup deadline. Once
// anything is on screen, slow sources still get the full acquisition window.
inline constexpr std::uint64_t MissingFrameTimeout(bool fastStartupPreview, bool presentable) noexcept {
    return fastStartupPreview && !presentable ? 250 : 1250;
}

// Known system conditions that will not recover on the next capture attempt.
// Keep the classification and the diagnostic guidance together.
inline constexpr const char* PersistentCaptureFailureDetails(HRESULT error) noexcept {
    switch (error) {
    case HRESULT_FROM_WIN32(ERROR_SERVICE_DISABLED):
        return "reason=capture-service-disabled fallback=wallpaper-frost retry=off "
               "action=check Windows CaptureService startup type and restart Windows after restoring it";
    default:
        return nullptr;
    }
}

inline void StopOnPersistentCaptureFailure(HRESULT error) {
    if (PersistentCaptureFailureDetails(error)) throw CaptureCompatibilityFailure{error};
}

inline constexpr int CapturePermissionAllowed = 4;
inline constexpr int CapturePermissionPromptRequired = 3;

// Windows keeps a packaged process at UserPromptRequired until the user has
// answered its consent prompt once. Only that case may be asked; identity is
// the GetCurrentPackageFullName result.
inline bool CapturePermissionRequestable(int status, LONG identity) {
    return status == CapturePermissionPromptRequired && identity != APPMODEL_ERROR_NO_PACKAGE;
}

template<class Permission, class ErrorCode>
void RequireCapturePermission(Permission&& permission, ErrorCode&& errorCode) {
    try {
        // CheckAccess does not prompt. A successful IsBorderRequired(false)
        // setter/getter alone is not proof that Windows granted borderless use.
        if (static_cast<int>(permission()) != CapturePermissionAllowed)
            throw CaptureCompatibilityFailure{E_ACCESSDENIED};
    } catch (const CaptureCompatibilityFailure&) {
        throw;
    } catch (...) {
        throw CaptureCompatibilityFailure{errorCode()};
    }
}

template<class Available, class ErrorCode>
void RequireCaptureBorderControl(Available&& available, ErrorCode&& errorCode) {
    try {
        if (!available())
            throw CaptureCompatibilityFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)};
    } catch (const CaptureCompatibilityFailure&) {
        throw;
    } catch (...) {
        throw CaptureCompatibilityFailure{errorCode()};
    }
}

template<class Session, class Permission, class ErrorCode>
void StartMaterialCapture(Session& session, Permission&& permission, ErrorCode&& errorCode) {
    try {
        // Respect the system's capability and permission decision. If the
        // request is rejected or ignored, this decorative effect must not
        // start a capture that marks other applications with a border.
        session.IsBorderRequired(false);
        if (session.IsBorderRequired()) throw CaptureCompatibilityFailure{E_ACCESSDENIED};
    } catch (const CaptureCompatibilityFailure&) {
        throw;
    } catch (...) {
        throw CaptureCompatibilityFailure{errorCode()};
    }
    // The permission check must be fresh here, after configuration and before
    // StartCapture. Windows can accept the setter while ignoring its request.
    RequireCapturePermission(permission, errorCode);
    // Ordinary source/device failures retain the existing retry policy.
    session.StartCapture();
}

} // namespace lume_glass
