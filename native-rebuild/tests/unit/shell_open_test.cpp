#include "platform/windows/organizer/shell_open.h"

#include <iostream>

namespace {
namespace fs = std::filesystem;
using lume::platform::windows::OpenShellTarget;

std::wstring executable, parameters, workingDirectory;

BOOL WINAPI CaptureExecute(SHELLEXECUTEINFOW* request) {
    executable = request->lpFile;
    parameters = request->lpParameters ? request->lpParameters : L"";
    workingDirectory = request->lpDirectory ? request->lpDirectory : L"";
    return TRUE;
}

bool OpensInExplorer(const fs::path& folder) {
    if (!OpenShellTarget(folder.c_str(), CaptureExecute) || !workingDirectory.empty()) return false;
    wchar_t windowsDirectory[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windowsDirectory, ARRAYSIZE(windowsDirectory)) ||
            executable != (fs::path(windowsDirectory) / L"explorer.exe").wstring()) return false;
    int count = 0;
    const auto arguments = CommandLineToArgvW((L"explorer.exe " + parameters).c_str(), &count);
    const bool matches = arguments && count == 2 && folder.native() == arguments[1];
    LocalFree(arguments);
    return matches;
}
}

int main() {
    const auto folder = fs::temp_directory_path() /
        (L"Lume \u5E94\u7528, folder " + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(folder)) {
        std::cerr << "Could not create the directory fixture\n";
        return 1;
    }
    const bool openedFolder = OpensInExplorer(folder);
    fs::remove(folder);
    if (!openedFolder || !OpensInExplorer(folder.root_path())) {
        std::cerr << "Explorer should receive the exact directory as one argument\n";
        return 1;
    }

    wchar_t program[32768]{};
    if (!GetModuleFileNameW(nullptr, program, ARRAYSIZE(program)) || !OpenShellTarget(program, CaptureExecute) ||
            executable != program || !parameters.empty() || workingDirectory != fs::path(program).parent_path().native()) {
        std::cerr << "Executable targets should keep their original launch contract\n";
        return 1;
    }
    if (!OpenShellTarget(L"ms-settings:", CaptureExecute) || executable != L"ms-settings:" ||
            !parameters.empty() || !workingDirectory.empty()) {
        std::cerr << "Shell URIs should still be passed directly to the Shell\n";
        return 1;
    }
}
