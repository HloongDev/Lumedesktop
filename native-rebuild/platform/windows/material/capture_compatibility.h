#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace lume_glass {

// A persistent capture capability/permission failure retires live capture,
// without preventing a wallpaper-only scene from using the graphics device.
struct CaptureCompatibilityFailure { HRESULT error; };

// Known system conditions that will not recover on the next capture attempt.
// Keep the classification and the diagnostic guidance together.
inline constexpr const char* PersistentCaptureFailureDetails(HRESULT error) noexcept {
    switch (error) {
    case HRESULT_FROM_WIN32(ERROR_SERVICE_DISABLED):
        return "reason=capture-service-disabled fallback=wallpaper-liquid retry=off "
               "action=check Windows CaptureService startup type and restart Windows after restoring it";
    case HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):
        // Win10 没有 GraphicsCaptureSession.IsBorderRequired，液态捕获在这类系统上
        // 不会恢复；直接停在壁纸液态兜底，不再定时重试。
        return "reason=capture-unsupported fallback=wallpaper-liquid retry=off "
               "action=liquid capture needs a newer Windows build; the static wallpaper liquid fallback stays active";
    default:
        return nullptr;
    }
}

// A temporary startup or permission failure must not pin a liquid selection
// to its wallpaper fallback for the rest of the process lifetime.
class CaptureFallbackRetry {
public:
    void Failed(HRESULT error, std::uint64_t now) noexcept {
        pending_ = PersistentCaptureFailureDetails(error) == nullptr;
        next_ = now + delay_;
        delay_ = (std::min)(delay_ * 2, std::uint64_t{30000});
    }
    bool Due(std::uint64_t now) const noexcept { return pending_ && now >= next_; }
    void Reset() noexcept { pending_ = false; next_ = 0; delay_ = 1000; }
private:
    bool pending_ = false;
    std::uint64_t next_ = 0, delay_ = 1000;
};

inline void StopOnPersistentCaptureFailure(HRESULT error) {
    // 仅在捕获服务被禁用时终止整个场景；单个窗口返回“不支持”时只放弃该窗口，
    // 场景级的选择（含 Win10 的壁纸液态兜底）仍由 material_engine 决定。
    if (error == HRESULT_FROM_WIN32(ERROR_SERVICE_DISABLED)) throw CaptureCompatibilityFailure{error};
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
