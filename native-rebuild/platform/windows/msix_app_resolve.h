#pragma once
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#pragma push_macro("ShellExecute")
#include <shellapi.h>
#pragma pop_macro("ShellExecute")
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {

struct ResolvedMsixApp {
    std::wstring familyName;
    std::wstring aumid;
    std::wstring currentExePath;
    std::wstring displayName;
};

namespace msix_detail {

inline std::wstring ToLowerW(std::wstring_view value) {
    std::wstring out(value);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return out;
}

inline bool SplitWindowsAppsPath(std::wstring_view path,
                                 std::wstring& packageFullName,
                                 std::wstring& familyName,
                                 std::wstring& relativeSubPath) {
    packageFullName.clear();
    familyName.clear();
    relativeSubPath.clear();
    if (path.empty()) return false;
    std::wstring normalized(path);
    std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
    const std::wstring lower = ToLowerW(normalized);
    constexpr std::wstring_view marker = L"\\windowsapps\\";
    const auto pos = lower.find(marker);
    if (pos == std::wstring::npos) return false;
    const auto pkgStart = pos + marker.size();
    if (pkgStart >= normalized.size()) return false;
    const auto pkgEnd = normalized.find(L'\\', pkgStart);
    packageFullName = pkgEnd == std::wstring::npos
        ? normalized.substr(pkgStart)
        : normalized.substr(pkgStart, pkgEnd - pkgStart);
    if (pkgEnd != std::wstring::npos && pkgEnd + 1 < normalized.size()) {
        relativeSubPath = normalized.substr(pkgEnd + 1);
    }
    const auto firstUnderscore = packageFullName.find(L'_');
    const auto lastUnderscore = packageFullName.rfind(L'_');
    if (firstUnderscore == std::wstring::npos || lastUnderscore == std::wstring::npos ||
        lastUnderscore <= firstUnderscore || lastUnderscore + 1 >= packageFullName.size()) {
        return false;
    }
    const auto name = packageFullName.substr(0, firstUnderscore);
    const auto publisherId = packageFullName.substr(lastUnderscore + 1);
    if (name.empty() || publisherId.empty()) return false;
    familyName = name + L"_" + publisherId;
    return true;
}

inline std::wstring CurrentPackageInstallLocation(const std::wstring& familyName) {
    if (familyName.empty()) return {};
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!kernel32) return {};
    using GetPackagesFn = LONG(WINAPI*)(PCWSTR, UINT32*, PWSTR*, UINT32*, WCHAR*);
    using GetPathFn = LONG(WINAPI*)(PCWSTR, UINT32*, PWSTR);
    const auto getPackages = reinterpret_cast<GetPackagesFn>(
        GetProcAddress(kernel32, "GetPackagesByPackageFamily"));
    const auto getPath = reinterpret_cast<GetPathFn>(
        GetProcAddress(kernel32, "GetPackagePathByFullName"));
    if (!getPackages || !getPath) return {};

    UINT32 count = 0;
    UINT32 bufferLength = 0;
    const LONG probe = getPackages(familyName.c_str(), &count, nullptr, &bufferLength, nullptr);
    if (probe != ERROR_INSUFFICIENT_BUFFER || count == 0 || bufferLength == 0) return {};

    std::vector<PWSTR> names(count, nullptr);
    std::vector<WCHAR> buffer(bufferLength, L'\0');
    if (getPackages(familyName.c_str(), &count, names.data(), &bufferLength, buffer.data()) != ERROR_SUCCESS ||
        count == 0 || !names[0]) {
        return {};
    }

    UINT32 pathLength = 0;
    if (getPath(names[0], &pathLength, nullptr) != ERROR_INSUFFICIENT_BUFFER || pathLength == 0) {
        return {};
    }
    std::wstring installLocation(pathLength, L'\0');
    if (getPath(names[0], &pathLength, installLocation.data()) != ERROR_SUCCESS) {
        return {};
    }
    while (!installLocation.empty() && installLocation.back() == L'\0') {
        installLocation.pop_back();
    }
    return installLocation;
}

inline bool FindAppsFolderEntry(const std::wstring& familyName,
                                std::wstring& outAumid,
                                std::wstring& outDisplayName) {
    outAumid.clear();
    outDisplayName.clear();
    if (familyName.empty()) return false;

    Microsoft::WRL::ComPtr<IShellItem> appsFolder;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr,
                                    IID_PPV_ARGS(&appsFolder))) || !appsFolder) {
        return false;
    }
    Microsoft::WRL::ComPtr<IEnumShellItems> enumerator;
    if (FAILED(appsFolder->BindToHandler(nullptr, BHID_EnumItems,
                                         IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }
    const std::wstring prefixLower = ToLowerW(familyName) + L"!";
    Microsoft::WRL::ComPtr<IShellItem> item;
    ULONG fetched = 0;
    while (enumerator->Next(1, &item, &fetched) == S_OK && fetched == 1) {
        PWSTR parsing = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsing)) && parsing) {
            const std::wstring parsingStr(parsing);
            CoTaskMemFree(parsing);
            const std::wstring lower = ToLowerW(parsingStr);
            if (lower.size() > prefixLower.size() &&
                lower.compare(0, prefixLower.size(), prefixLower) == 0) {
                outAumid = parsingStr;
                PWSTR display = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display)) && display) {
                    outDisplayName = display;
                    CoTaskMemFree(display);
                }
                return true;
            }
        }
        item.Reset();
    }
    return false;
}

}  // namespace msix_detail

inline bool IsWindowsAppsPath(std::wstring_view path) {
    std::wstring pkg, family, rel;
    return msix_detail::SplitWindowsAppsPath(path, pkg, family, rel);
}

// Returns a version-independent canonical key for WindowsApps paths so that
// a pinned MSIX app (whose version folder changed after a Store update) still
// matches its currently running process window.
inline std::optional<std::wstring> CanonicalMsixKey(std::wstring_view path) {
    std::wstring pkg, family, rel;
    if (!msix_detail::SplitWindowsAppsPath(path, pkg, family, rel)) return std::nullopt;
    std::wstring key = L"msix:" + msix_detail::ToLowerW(family);
    if (!rel.empty()) {
        key += L"\\";
        key += msix_detail::ToLowerW(rel);
    }
    return key;
}

inline std::optional<ResolvedMsixApp> ResolveMsixApp(std::wstring_view windowsAppsPath) {
    std::wstring pkg, family, rel;
    if (!msix_detail::SplitWindowsAppsPath(windowsAppsPath, pkg, family, rel)) return std::nullopt;

    ResolvedMsixApp result;
    result.familyName = family;
    const std::wstring installDir = msix_detail::CurrentPackageInstallLocation(family);
    if (!installDir.empty() && !rel.empty()) {
        result.currentExePath = installDir;
        if (result.currentExePath.back() != L'\\') result.currentExePath.push_back(L'\\');
        result.currentExePath += rel;
    }
    msix_detail::FindAppsFolderEntry(family, result.aumid, result.displayName);
    if (result.aumid.empty() && result.currentExePath.empty()) return std::nullopt;
    return result;
}

inline bool LaunchMsixAppByAumid(const std::wstring& aumid) {
    if (aumid.empty()) return false;
    Microsoft::WRL::ComPtr<IApplicationActivationManager> manager;
    if (SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
                                   CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager))) && manager) {
        CoAllowSetForegroundWindow(manager.Get(), nullptr);
        DWORD pid = 0;
        if (SUCCEEDED(manager->ActivateApplication(aumid.c_str(), nullptr, AO_NONE, &pid))) {
            return true;
        }
    }
    const std::wstring arg = L"shell:AppsFolder\\" + aumid;
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL));
    return res > 32;
}

}  // namespace lume::platform::windows
