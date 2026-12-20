#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace lume::platform::windows {

struct CompatRuleEntry {
    std::wstring id;
    std::vector<std::wstring> exeNames;       // lowercase exe filename, e.g. "qq.exe"
    std::vector<std::wstring> windowClasses;  // exact class or '*' prefix/suffix wildcard, e.g. "KSO*", "*WPS*"
    std::vector<std::wstring> appKeys;        // logical app key, e.g. "wechat", "wps"
    bool bypassMinimizeAnimation = false;
    bool preferScRestore = false;
    bool ignoreFloatingWindow = false;
};

struct CompatDecision {
    bool matched = false;
    bool bypassMinimizeAnimation = false;
    bool preferScRestore = false;
    bool ignoreFloatingWindow = false;
};

class CompatRules {
public:
    // Path to user-editable compat_rules.json under Lume's user data directory.
    static std::wstring RulesFilePath();

    // Ensures default compat_rules.json exists on disk and hot-reloads on mtime change.
    static void EnsureLoaded(bool forceReload = false);

    // Validates and atomically applies a JSON rules payload in memory (and optionally disk).
    static bool ApplyJson(const std::string& utf8Json, bool persistToDisk = false);

    // Pure in-memory O(N) evaluation with 3000ms throttled mtime hot-reload check.
    static CompatDecision Evaluate(const std::wstring& exeNameOrPath,
                                   const std::wstring& windowClass,
                                   const std::wstring& appKey = L"");

    static CompatDecision EvaluateHwnd(HWND hwnd, const std::wstring& appKey = L"");

    // Resets cached rules to built-in baseline (for unit tests).
    static void ResetForTesting();
};

}  // namespace lume::platform::windows
