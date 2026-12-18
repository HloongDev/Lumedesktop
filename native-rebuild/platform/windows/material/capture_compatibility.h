#pragma once

#include <windows.h>

namespace lume_glass {

// A persistent capture capability/permission failure must retire the scene,
// rather than keep sessions alive behind a transparent material fallback.
struct CaptureCompatibilityFailure { HRESULT error; };

// Known system conditions that will not recover on the next capture attempt.
// Keep the classification and the diagnostic guidance together.
inline constexpr const char* PersistentCaptureFailureDetails(HRESULT error) noexcept {
    switch (error) {
    case HRESULT_FROM_WIN32(ERROR_SERVICE_DISABLED):
        return "reason=capture-service-disabled fallback=transparent retry=off "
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

// An unpackaged process (a portable build, or Lume's own shell) has no app
// identity to prompt for, so Windows leaves its capability at
// UserPromptRequired forever. Borderless capture is still allowed there: on
// 26H2 an unpackaged process reports 3 and does capture without a border.
// Treating that value as a refusal is what made the material fall back to a
// transparent surface for every unpackaged build.
inline bool CapturePermissionSatisfied(int status, LONG identity) {
    return status == CapturePermissionAllowed ||
           (status == CapturePermissionPromptRequired && identity == APPMODEL_ERROR_NO_PACKAGE);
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
