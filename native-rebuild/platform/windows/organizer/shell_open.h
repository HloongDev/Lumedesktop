#pragma once
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <shobjidl.h>
#include <filesystem>
#include <string>
#include <string_view>

namespace lume::platform::windows {
inline std::wstring QuoteWindowsArgument(std::wstring_view value) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto character : value) {
        if (character == L'\\') {
            ++slashes;
            continue;
        }
        result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result.push_back(character);
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

// Called in the disposable helper, or on a dedicated Lume thread when the
// helper cannot start; never on the manager's UI thread. Explorer
// and Shell extension verbs can require an STA even for ordinary directories.
inline bool OpenShellTarget(const wchar_t* path,
    BOOL (WINAPI* execute)(SHELLEXECUTEINFOW*) = ShellExecuteExW) {
    if (!path || !*path) return false;
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(apartment)) return false;
    struct Apartment { ~Apartment() { CoUninitialize(); } } lease;
    std::wstring target = path;
    const auto length = target.size();
    if (length >= 4 && _wcsicmp(target.c_str() + length - 4, L".lnk") == 0) {
        IShellLinkW* shortcut = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&shortcut)))) {
            IPersistFile* file = nullptr;
            if (SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(&file)))) {
                if (SUCCEEDED(file->Load(target.c_str(), STGM_READ))) {
                    wchar_t resolved[MAX_PATH * 4]{};
                    if (SUCCEEDED(shortcut->GetPath(resolved, ARRAYSIZE(resolved), nullptr, 0)) && resolved[0]) {
                        const auto attributes = GetFileAttributesW(resolved);
                        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
                            target = resolved;
                    }
                }
                file->Release();
            }
            shortcut->Release();
        }
    }
    // Relative-path applications need a useful starting directory. Keep .lnk
    // execution with the Shell so its arguments and explicit Start in still win.
    std::wstring workingDirectory;
    const std::filesystem::path file(target);
    std::wstring explorer;
    std::wstring parameters;
    if (file.is_absolute()) {
        const DWORD attributes = GetFileAttributesW(target.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            // Opening a directory by its Shell verb can succeed without
            // bringing up a window. Pass the directory to Explorer explicitly.
            wchar_t windowsDirectory[MAX_PATH]{};
            const auto windowsLength = GetWindowsDirectoryW(windowsDirectory, ARRAYSIZE(windowsDirectory));
            if (windowsLength && windowsLength < ARRAYSIZE(windowsDirectory)) {
                explorer = (std::filesystem::path(windowsDirectory) / L"explorer.exe").wstring();
                parameters = QuoteWindowsArgument(target);
            }
        } else if (attributes != INVALID_FILE_ATTRIBUTES) {
            const auto extension = file.extension().wstring();
            if (_wcsicmp(extension.c_str(), L".exe") == 0 || _wcsicmp(extension.c_str(), L".lnk") == 0)
                workingDirectory = file.parent_path().wstring();
        }
    }
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC;
    request.lpVerb = L"open";
    request.lpFile = explorer.empty() ? target.c_str() : explorer.c_str();
    request.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
    request.lpDirectory = workingDirectory.empty() ? nullptr : workingDirectory.c_str();
    request.nShow = SW_SHOWNORMAL;
    const bool opened = execute(&request) != FALSE;
    if (request.hProcess) CloseHandle(request.hProcess);
    return opened;
}
}
