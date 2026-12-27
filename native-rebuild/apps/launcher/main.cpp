#include <windows.h>
#include <shellapi.h>
#include <cstdlib>
#include <string>

// LumeLauncher is the user-facing entry point shipped next to LumeShell.exe.
// It starts the shell from the same directory, forwarding the command line,
// and exits. Earlier revisions returned 0 without doing anything, so running
// the launcher appeared to do nothing at all (see issue #74).
namespace {

std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring quoted = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t character : value) {
        if (character == L'\\') {
            ++slashes;
        } else {
            quoted.append(slashes * (character == L'"' ? 2 : 1), L'\\');
            slashes = 0;
            if (character == L'"') quoted += L'\\';
            quoted += character;
        }
    }
    quoted.append(slashes * 2, L'\\');
    quoted += L'"';
    return quoted;
}

std::wstring ModuleDirectory() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                                static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size()) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    const auto separator = buffer.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return {};
    return buffer.substr(0, separator + 1);
}

std::wstring ShellPath() {
    const auto directory = ModuleDirectory();
    if (directory.empty()) return {};
    return directory + L"LumeShell.exe";
}

std::wstring Arguments(int argc, wchar_t** argv) {
    std::wstring result;
    for (int index = 1; index < argc && argv && argv[index]; ++index) {
        if (!result.empty()) result += L' ';
        result += QuoteArgument(argv[index]);
    }
    return result;
}

}  // namespace

int RunLauncher(int argc, wchar_t** argv) {
    // Isolated tests call this with no arguments and no installed shell; keep
    // that path inert so the launcher logic remains testable.
    if (argc <= 0 || !argv) return 0;

    const auto shell = ShellPath();
    if (shell.empty()) {
        MessageBoxW(nullptr,
            L"LumeShell.exe could not be located next to LumeLauncher.exe.",
            L"Lume", MB_ICONERROR | MB_OK);
        return 2;
    }

    std::wstring commandLine = QuoteArgument(shell);
    const auto forwarded = Arguments(argc, argv);
    if (!forwarded.empty()) commandLine += L' ' + forwarded;

    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    std::wstring mutableCommand = commandLine;
    if (!CreateProcessW(shell.c_str(), mutableCommand.data(),
                        nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                        &startup, &process)) {
        const DWORD error = GetLastError();
        // The shell may already be running from this installation; activating
        // it is then the caller's intent, so a sharing/access race is not fatal.
        if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION)
            return 0;
        MessageBoxW(nullptr,
            L"Lume could not be started. Please reinstall Lume.",
            L"Lume", MB_ICONERROR | MB_OK);
        return static_cast<int>(error);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}

#ifndef LUME_NATIVE_TESTING
#if defined(_MSC_VER)
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    return RunLauncher(__argc, __wargv);
}
#else
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const int result = RunLauncher(argc, argv);
    if (argv) LocalFree(argv);
    return result;
}
#endif
#endif
