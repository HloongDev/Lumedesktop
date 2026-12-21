#pragma once
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <ole2.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lume::platform::windows {
inline std::wstring QuoteCommandLineArg(std::wstring_view value) {
    if (value.empty()) return L"\"\"";
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'"') result.append(slashes * 2 + 1, L'\\');
        else result.append(slashes, L'\\');
        result.push_back(ch);
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

inline bool HasExtensionCaseInsensitive(std::wstring_view path, std::wstring_view ext) {
    if (path.size() <= ext.size()) return false;
    const auto tail = path.substr(path.size() - ext.size());
    for (std::size_t i = 0; i < ext.size(); ++i) {
        wchar_t a = tail[i], b = ext[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

inline bool IsLaunchableFileExtension(std::wstring_view path) {
    return HasExtensionCaseInsensitive(path, L".exe") ||
           HasExtensionCaseInsensitive(path, L".lnk") ||
           HasExtensionCaseInsensitive(path, L".url") ||
           HasExtensionCaseInsensitive(path, L".com") ||
           HasExtensionCaseInsensitive(path, L".bat") ||
           HasExtensionCaseInsensitive(path, L".cmd") ||
           HasExtensionCaseInsensitive(path, L".appref-ms");
}

inline bool IsExecutableFileExtension(std::wstring_view path) {
    return HasExtensionCaseInsensitive(path, L".exe") ||
           HasExtensionCaseInsensitive(path, L".com") ||
           HasExtensionCaseInsensitive(path, L".bat") ||
           HasExtensionCaseInsensitive(path, L".cmd");
}

// Resolves whether `path` is an executable application (or a shortcut pointing
// to one) capable of opening dropped files/folders.
inline bool CanApplicationAcceptDroppedPaths(const std::wstring& path) {
    if (path.empty() || path.compare(0, 2, L"::") == 0) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if (IsExecutableFileExtension(path)) return true;
    if (!HasExtensionCaseInsensitive(path, L".lnk")) return false;
    const auto hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool uninit = SUCCEEDED(hrInit);
    bool accepts = false;
    IShellLinkW* shortcut = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut))) && shortcut) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(&file))) && file) {
            if (SUCCEEDED(file->Load(path.c_str(), STGM_READ))) {
                wchar_t raw[MAX_PATH * 4]{};
                if (SUCCEEDED(shortcut->GetPath(raw, ARRAYSIZE(raw), nullptr, SLGP_RAWPATH)) && raw[0]) {
                    wchar_t expanded[MAX_PATH * 4]{};
                    const DWORD n = ExpandEnvironmentStringsW(raw, expanded, ARRAYSIZE(expanded));
                    const std::wstring target = (n > 0 && n < ARRAYSIZE(expanded)) ? std::wstring(expanded) : std::wstring(raw);
                    const DWORD targetAttrs = GetFileAttributesW(target.c_str());
                    const bool isDir = targetAttrs != INVALID_FILE_ATTRIBUTES && (targetAttrs & FILE_ATTRIBUTE_DIRECTORY);
                    accepts = !isDir && IsExecutableFileExtension(target);
                }
            }
            file->Release();
        }
        shortcut->Release();
    }
    if (uninit) CoUninitialize();
    return accepts;
}

// Opens files/folders with a target application (.exe, .cmd, .bat, or .lnk).
// Preserves shortcut arguments/working directory and handles cmd.exe /c wrappers
// (such as launch-antigravity.cmd) cleanly without breaking quoted paths.
inline bool OpenShellPathsWithApplication(const std::wstring& appPath, const std::vector<std::wstring>& files) {
    if (appPath.empty() || files.empty()) return false;
    const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool uninit = SUCCEEDED(apartment);
    struct Apartment { bool active; ~Apartment() { if (active) CoUninitialize(); } } lease{uninit};

    std::wstring executable = appPath;
    std::wstring baseArgs;
    std::wstring workDir;
    int showCmd = SW_SHOWNORMAL;

    if (HasExtensionCaseInsensitive(appPath, L".lnk")) {
        IShellLinkW* shortcut = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shortcut))) && shortcut) {
            IPersistFile* file = nullptr;
            if (SUCCEEDED(shortcut->QueryInterface(IID_PPV_ARGS(&file))) && file) {
                if (SUCCEEDED(file->Load(appPath.c_str(), STGM_READ))) {
                    wchar_t buf[MAX_PATH * 4]{};
                    if (SUCCEEDED(shortcut->GetPath(buf, ARRAYSIZE(buf), nullptr, SLGP_RAWPATH)) && buf[0]) {
                        wchar_t expanded[MAX_PATH * 4]{};
                        const DWORD n = ExpandEnvironmentStringsW(buf, expanded, ARRAYSIZE(expanded));
                        executable = (n > 0 && n < ARRAYSIZE(expanded)) ? std::wstring(expanded) : std::wstring(buf);
                    }
                    buf[0] = L'\0';
                    if (SUCCEEDED(shortcut->GetArguments(buf, ARRAYSIZE(buf))) && buf[0]) baseArgs = buf;
                    buf[0] = L'\0';
                    if (SUCCEEDED(shortcut->GetWorkingDirectory(buf, ARRAYSIZE(buf))) && buf[0]) {
                        wchar_t expanded[MAX_PATH * 4]{};
                        const DWORD n = ExpandEnvironmentStringsW(buf, expanded, ARRAYSIZE(expanded));
                        workDir = (n > 0 && n < ARRAYSIZE(expanded)) ? std::wstring(expanded) : std::wstring(buf);
                    }
                    int sc = SW_SHOWNORMAL;
                    if (SUCCEEDED(shortcut->GetShowCmd(&sc)) && sc > 0) showCmd = sc;
                }
                file->Release();
            }
            shortcut->Release();
        }
    }

    // If the resolved target is still a .lnk (e.g. Store/UWP shortcut with no file path),
    // try Shell IDropTarget delegation directly before giving up.
    if (HasExtensionCaseInsensitive(executable, L".lnk")) {
        std::vector<PIDLIST_ABSOLUTE> pidls;
        for (const auto& f : files) {
            PIDLIST_ABSOLUTE id = nullptr;
            if (!f.empty() && SUCCEEDED(SHParseDisplayName(f.c_str(), nullptr, &id, 0, nullptr)) && id)
                pidls.push_back(id);
        }
        bool dropped = false;
        if (!pidls.empty()) {
            IShellItemArray* arr = nullptr;
            IDataObject* data = nullptr;
            IShellItem* targetItem = nullptr;
            IDropTarget* dropTarget = nullptr;
            if (SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(pidls.size()),
                    const_cast<PCIDLIST_ABSOLUTE_ARRAY>(pidls.data()), &arr)) && arr &&
                SUCCEEDED(arr->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))) && data &&
                SUCCEEDED(SHCreateItemFromParsingName(appPath.c_str(), nullptr, IID_PPV_ARGS(&targetItem))) && targetItem &&
                SUCCEEDED(targetItem->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&dropTarget))) && dropTarget) {
                DWORD effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
                POINTL pt{0, 0};
                if (SUCCEEDED(dropTarget->DragEnter(data, 0, pt, &effect)) && effect != DROPEFFECT_NONE) {
                    effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
                    dropped = SUCCEEDED(dropTarget->Drop(data, 0, pt, &effect));
                } else {
                    dropTarget->DragLeave();
                }
            }
            if (dropTarget) dropTarget->Release();
            if (targetItem) targetItem->Release();
            if (data) data->Release();
            if (arr) arr->Release();
        }
        for (auto id : pidls) CoTaskMemFree(id);
        return dropped;
    }

    if (workDir.empty()) {
        const std::filesystem::path exePath(executable);
        if (exePath.is_absolute()) workDir = exePath.parent_path().wstring();
    }

    std::wstring quotedFiles;
    for (const auto& f : files) {
        if (f.empty()) continue;
        if (!quotedFiles.empty()) quotedFiles.push_back(L' ');
        quotedFiles += QuoteCommandLineArg(f);
    }
    if (quotedFiles.empty()) return false;

    const auto filename = std::filesystem::path(executable).filename().wstring();
    const bool isCmdExe = _wcsicmp(filename.c_str(), L"cmd.exe") == 0;
    const bool isBatch = HasExtensionCaseInsensitive(executable, L".cmd") || HasExtensionCaseInsensitive(executable, L".bat");

    // Special care for cmd.exe /c "..." and .cmd/.bat wrappers: cmd.exe strips
    // the outermost quotes when more than two quotes appear, so wrap the whole
    // command line in an outer pair of quotes after /c.
    if (isCmdExe && !baseArgs.empty()) {
        std::wstring trimmed = baseArgs;
        while (!trimmed.empty() && (trimmed.front() == L' ' || trimmed.front() == L'\t')) trimmed.erase(trimmed.begin());
        if (trimmed.size() >= 3 && (trimmed[0] == L'/' || trimmed[0] == L'-') &&
            (trimmed[1] == L'c' || trimmed[1] == L'C' || trimmed[1] == L'k' || trimmed[1] == L'K') &&
            (trimmed[2] == L' ' || trimmed[2] == L'\t')) {
            const wchar_t flag = trimmed[1];
            std::wstring rest = trimmed.substr(3);
            while (!rest.empty() && (rest.front() == L' ' || rest.front() == L'\t')) rest.erase(rest.begin());
            std::wstring cmdLine = QuoteCommandLineArg(executable) + L" /" + flag + L" \"" + rest + L" " + quotedFiles + L"\"";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(executable.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                    CREATE_NO_WINDOW, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                return true;
            }
        }
    }

    if (isBatch) {
        wchar_t comspec[MAX_PATH]{};
        const DWORD len = GetEnvironmentVariableW(L"ComSpec", comspec, ARRAYSIZE(comspec));
        const std::wstring cmdExe = (len > 0 && len < ARRAYSIZE(comspec)) ? std::wstring(comspec) : L"C:\\Windows\\System32\\cmd.exe";
        std::wstring cmdLine = QuoteCommandLineArg(cmdExe) + L" /c \"" + QuoteCommandLineArg(executable) +
            (baseArgs.empty() ? L"" : L" " + baseArgs) + L" " + quotedFiles + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(cmdExe.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }

    std::wstring parameters = baseArgs;
    if (!parameters.empty()) parameters.push_back(L' ');
    parameters += quotedFiles;

    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    request.lpVerb = L"open";
    request.lpFile = executable.c_str();
    request.lpParameters = parameters.c_str();
    request.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
    request.nShow = showCmd;
    if (ShellExecuteExW(&request) != FALSE) {
        if (request.hProcess) CloseHandle(request.hProcess);
        return true;
    }

    std::wstring cmdLine = QuoteCommandLineArg(executable) + L" " + parameters;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = static_cast<WORD>(showCmd);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(executable.c_str(), cmdLine.data(), nullptr, nullptr, FALSE,
            0, nullptr, workDir.empty() ? nullptr : workDir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }
    return false;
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
    const auto extension = file.extension().wstring();
    if (file.is_absolute() && (_wcsicmp(extension.c_str(), L".exe") == 0 ||
            _wcsicmp(extension.c_str(), L".lnk") == 0)) {
        const auto attributes = GetFileAttributesW(target.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY))
            workingDirectory = file.parent_path().wstring();
    }
    SHELLEXECUTEINFOW request{};
    request.cbSize = sizeof(request);
    request.fMask = SEE_MASK_NOASYNC;
    request.lpVerb = L"open";
    request.lpFile = target.c_str();
    request.lpDirectory = workingDirectory.empty() ? nullptr : workingDirectory.c_str();
    request.nShow = SW_SHOWNORMAL;
    const bool opened = execute(&request) != FALSE;
    if (request.hProcess) CloseHandle(request.hProcess);
    return opened;
}
}
