#pragma once
#include "capture_compatibility.h"
#include "material_diagnostics.h"
#include <windows.h>
#include <appmodel.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
#include <atomic>
#include <cstdio>

namespace lume_glass {
struct CaptureAccessObservation {
    int status = -1;
    LONG identity = APPMODEL_ERROR_NO_PACKAGE;
    HRESULT error = S_OK;
};
struct CaptureAccessCache {
    CaptureAccessObservation observation;
    ULONGLONG checkedAt = 0;
    bool valid = false, logged = false;
};
inline thread_local CaptureAccessCache captureAccessCache;

// Material workers own WinRT apartments. Keep only plain status metadata in
// their short-lived caches, never apartment-bound capability objects.
inline void ResetMaterialCaptureAccess() { captureAccessCache = {}; }
inline int MaterialCaptureAccessStatus(bool fresh = false) {
    auto& cache = captureAccessCache;
    const auto now = GetTickCount64();
    if (fresh || !cache.valid || now - cache.checkedAt >= 1000) {
        CaptureAccessObservation next;
        UINT32 length = 0;
        next.identity = GetCurrentPackageFullName(&length, nullptr);
        try {
            using winrt::Windows::Foundation::Metadata::ApiInformation;
            using winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapability;
            if (!ApiInformation::IsTypePresent(L"Windows.Security.Authorization.AppCapabilityAccess.AppCapability"))
                next.error = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            else
                next.status = static_cast<int>(AppCapability::Create(L"graphicsCaptureWithoutBorder").CheckAccess());
        } catch (...) { next.error = static_cast<HRESULT>(winrt::to_hresult()); }
        if (!cache.logged || next.status != cache.observation.status || next.error != cache.observation.error ||
            next.identity != cache.observation.identity) {
            char details[128]{};
            std::snprintf(details, sizeof(details), "access=%d identityResult=%ld", next.status, next.identity);
            lume::platform::windows::material_diagnostics::Write("CaptureBorderlessPermission",
                FAILED(next.error) ? next.error : next.status == CapturePermissionAllowed ? S_OK : E_ACCESSDENIED, details);
            cache.logged = true;
        }
        cache.observation = next; cache.checkedAt = GetTickCount64(); cache.valid = true;
    }
    if (FAILED(cache.observation.error)) throw CaptureCompatibilityFailure{cache.observation.error};
    return cache.observation.status;
}
enum class CapturePrompt { Idle, Pending, Finished };
inline std::atomic<CapturePrompt> capturePrompt{CapturePrompt::Idle};

// Call after this worker's start was refused. The first material that needs the
// answer asks Windows once per process; the others wait for it. Returns true
// when borderless capture is now allowed and the scene may start again.
template<class Stopped, class Wait>
bool AwaitMaterialCaptureAccess(Stopped&& stopped, Wait&& wait) {
    const auto seen = captureAccessCache.observation;
    if (FAILED(seen.error) || !CapturePermissionRequestable(seen.status, seen.identity)) return false;
    try {
        using namespace winrt::Windows;
        // Publish ownership and the pending state in one operation. A second
        // worker must not read the old permission while the first checks APIs.
        auto idle = CapturePrompt::Idle;
        if (capturePrompt.compare_exchange_strong(idle, CapturePrompt::Pending)) {
            struct Finished { ~Finished() { capturePrompt = CapturePrompt::Finished; } } finished;
            if (!Foundation::Metadata::ApiInformation::IsTypePresent(L"Windows.Graphics.Capture.GraphicsCaptureAccess"))
                return false;
            lume::platform::windows::material_diagnostics::Write("CaptureBorderlessRequest", S_OK, "started");
            const auto operation = Graphics::Capture::GraphicsCaptureAccess::RequestAccessAsync(
                Graphics::Capture::GraphicsCaptureAccessKind::Borderless);
            while (operation.Status() == Foundation::AsyncStatus::Started) {
                if (stopped()) return false;
                wait();
            }
        } else {
            while (capturePrompt == CapturePrompt::Pending) {
                if (stopped()) return false;
                wait();
            }
        }
        return !stopped() && MaterialCaptureAccessStatus(true) == CapturePermissionAllowed;
    } catch (...) {
        lume::platform::windows::material_diagnostics::Write("CaptureBorderlessRequest",
            static_cast<HRESULT>(winrt::to_hresult()), "failed");
        return false;
    }
}
inline void RequireMaterialCaptureAccess(bool fresh = false) {
    RequireCapturePermission([fresh] { return MaterialCaptureAccessStatus(fresh); },
        [] { return static_cast<HRESULT>(winrt::to_hresult()); });
}
} // namespace lume_glass
