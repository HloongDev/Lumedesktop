#include "platform/windows/compat_rules.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/text_util.h"
#include "vendor/nlohmann/json.hpp"

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace lume::platform::windows {
namespace {

using Json = nlohmann::json;

struct CompatState {
    std::mutex mutex;
    bool initialized = false;
    ULONGLONG lastCheckTick = 0;
    std::filesystem::file_time_type lastWriteTime{};
    bool hasFileTime = false;
    std::vector<CompatRuleEntry> rules;
};

CompatState& State() {
    static CompatState s;
    return s;
}

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

std::wstring ExtractFileNameLower(const std::wstring& exeNameOrPath) {
    if (exeNameOrPath.empty()) return {};
    return ToLower(std::filesystem::path(exeNameOrPath).filename().wstring());
}

bool WildcardMatchI(const std::wstring& pattern, const std::wstring& text) {
    const std::wstring p = ToLower(pattern);
    const std::wstring t = ToLower(text);
    if (p.empty()) return false;
    const bool leadWild = p.front() == L'*';
    const bool trailWild = p.size() > 1 && p.back() == L'*';
    if (leadWild && trailWild) {
        const std::wstring mid = p.substr(1, p.size() - 2);
        return !mid.empty() && t.find(mid) != std::wstring::npos;
    }
    if (leadWild) {
        const std::wstring suf = p.substr(1);
        return t.size() >= suf.size() && t.compare(t.size() - suf.size(), suf.size(), suf) == 0;
    }
    if (trailWild) {
        const std::wstring pre = p.substr(0, p.size() - 1);
        return t.size() >= pre.size() && t.compare(0, pre.size(), pre) == 0;
    }
    return t == p;
}

std::vector<CompatRuleEntry> BuiltinBaselineRules() {
    return {
        {L"wechat", {L"wechat.exe", L"weixin.exe"}, {L"WeChatMainWndForPC", L"Qt51514QWindowIcon"}, {L"wechat"}, false, true, false},
        {L"qq", {L"qq.exe", L"tim.exe"}, {L"TXGuiFoundation"}, {L"qq"}, true, true, false},
        {L"wps", {L"wps.exe", L"et.exe", L"wpp.exe", L"wpsoffice.exe"}, {L"KSO*", L"*WPS*"}, {L"wps"}, true, true, false},
        {L"dingtalk", {L"dingtalk.exe"}, {L"StandardFrame_DingTalk"}, {L"dingtalk"}, false, true, false},
        {L"feishu", {L"feishu.exe", L"lark.exe"}, {}, {L"feishu"}, false, true, false},
        {L"snipaste", {L"snipaste.exe"}, {L"Qt*QWindowToolSaveBits"}, {L"snipaste"}, true, false, true},
    };
}

std::string SerializeRulesJson(const std::vector<CompatRuleEntry>& rules) {
    Json arr = Json::array();
    for (const auto& r : rules) {
        Json item = Json::object();
        item["id"] = text::Utf8(r.id);
        Json exes = Json::array();
        for (const auto& e : r.exeNames) exes.push_back(text::Utf8(e));
        item["exeNames"] = std::move(exes);
        Json classes = Json::array();
        for (const auto& c : r.windowClasses) classes.push_back(text::Utf8(c));
        item["windowClasses"] = std::move(classes);
        Json keys = Json::array();
        for (const auto& k : r.appKeys) keys.push_back(text::Utf8(k));
        item["appKeys"] = std::move(keys);
        item["bypassMinimizeAnimation"] = r.bypassMinimizeAnimation;
        item["preferScRestore"] = r.preferScRestore;
        item["ignoreFloatingWindow"] = r.ignoreFloatingWindow;
        arr.push_back(std::move(item));
    }
    Json root = Json::object();
    root["version"] = 1;
    root["rules"] = std::move(arr);
    return root.dump(2);
}

bool ParseRulesJson(const std::string& utf8Json, std::vector<CompatRuleEntry>& out) {
    const Json parsed = Json::parse(utf8Json, nullptr, false);
    if (!parsed.is_object() || !parsed.contains("rules") || !parsed["rules"].is_array()) return false;
    std::vector<CompatRuleEntry> rules;
    for (const auto& item : parsed["rules"]) {
        if (!item.is_object()) continue;
        CompatRuleEntry entry{};
        entry.id = text::Wide(item.value("id", std::string{}));
        if (item.contains("exeNames") && item["exeNames"].is_array()) {
            for (const auto& v : item["exeNames"]) {
                if (v.is_string()) entry.exeNames.push_back(ToLower(text::Wide(v.get<std::string>())));
            }
        }
        if (item.contains("windowClasses") && item["windowClasses"].is_array()) {
            for (const auto& v : item["windowClasses"]) {
                if (v.is_string()) entry.windowClasses.push_back(text::Wide(v.get<std::string>()));
            }
        }
        if (item.contains("appKeys") && item["appKeys"].is_array()) {
            for (const auto& v : item["appKeys"]) {
                if (v.is_string()) entry.appKeys.push_back(ToLower(text::Wide(v.get<std::string>())));
            }
        }
        entry.bypassMinimizeAnimation = item.value("bypassMinimizeAnimation", false);
        entry.preferScRestore = item.value("preferScRestore", false);
        entry.ignoreFloatingWindow = item.value("ignoreFloatingWindow", false);
        if (!entry.exeNames.empty() || !entry.windowClasses.empty() || !entry.appKeys.empty()) {
            rules.push_back(std::move(entry));
        }
    }
    out = std::move(rules);
    return true;
}

void ReloadFromDiskLocked(CompatState& s, bool forceReload) {
    const ULONGLONG now = GetTickCount64();
    if (!forceReload && s.initialized && now - s.lastCheckTick < 3000) return;
    s.lastCheckTick = now;

    if (!s.initialized) {
        s.rules = BuiltinBaselineRules();
        s.initialized = true;
    }

    const std::wstring pathStr = CompatRules::RulesFilePath();
    if (pathStr.empty()) return;
    const std::filesystem::path path(pathStr);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (out) {
            const std::string json = SerializeRulesJson(s.rules);
            out.write(json.data(), static_cast<std::streamsize>(json.size()));
            out.close();
            s.lastWriteTime = std::filesystem::last_write_time(path, ec);
            s.hasFileTime = !ec;
        }
        return;
    }

    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (ec) return;
    if (!forceReload && s.hasFileTime && mtime == s.lastWriteTime) return;

    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<CompatRuleEntry> parsed;
    if (ParseRulesJson(bytes, parsed)) {
        s.rules = std::move(parsed);
        s.lastWriteTime = mtime;
        s.hasFileTime = true;
    }
}

}  // namespace

std::wstring CompatRules::RulesFilePath() {
    const std::string root = GetUserDataRootPath();
    if (root.empty()) return {};
    return (std::filesystem::u8path(root) / L"compat_rules.json").wstring();
}

void CompatRules::EnsureLoaded(bool forceReload) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ReloadFromDiskLocked(s, forceReload);
}

bool CompatRules::ApplyJson(const std::string& utf8Json, bool persistToDisk) {
    std::vector<CompatRuleEntry> parsed;
    if (!ParseRulesJson(utf8Json, parsed)) return false;
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.rules = std::move(parsed);
    s.initialized = true;
    s.lastCheckTick = GetTickCount64();
    if (persistToDisk) {
        const std::wstring pathStr = RulesFilePath();
        if (!pathStr.empty()) {
            std::error_code ec;
            const std::filesystem::path path(pathStr);
            const std::filesystem::path tmp = pathStr + L".tmp";
            std::filesystem::create_directories(path.parent_path(), ec);
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (out) {
                out.write(utf8Json.data(), static_cast<std::streamsize>(utf8Json.size()));
                out.close();
                std::filesystem::rename(tmp, path, ec);
                s.lastWriteTime = std::filesystem::last_write_time(path, ec);
                s.hasFileTime = !ec;
            }
        }
    }
    return true;
}

CompatDecision CompatRules::Evaluate(const std::wstring& exeNameOrPath,
                                     const std::wstring& windowClass,
                                     const std::wstring& appKey) {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    ReloadFromDiskLocked(s, false);

    const std::wstring exeLower = ExtractFileNameLower(exeNameOrPath);
    const std::wstring keyLower = ToLower(appKey);

    CompatDecision decision{};
    for (const auto& rule : s.rules) {
        bool hit = false;
        if (!exeLower.empty()) {
            for (const auto& candidate : rule.exeNames) {
                if (exeLower == candidate) { hit = true; break; }
            }
        }
        if (!hit && !windowClass.empty()) {
            for (const auto& pattern : rule.windowClasses) {
                if (WildcardMatchI(pattern, windowClass)) { hit = true; break; }
            }
        }
        if (!hit && !keyLower.empty()) {
            for (const auto& candidate : rule.appKeys) {
                if (keyLower == candidate) { hit = true; break; }
            }
        }
        if (hit) {
            decision.matched = true;
            decision.bypassMinimizeAnimation = decision.bypassMinimizeAnimation || rule.bypassMinimizeAnimation;
            decision.preferScRestore = decision.preferScRestore || rule.preferScRestore;
            decision.ignoreFloatingWindow = decision.ignoreFloatingWindow || rule.ignoreFloatingWindow;
        }
    }
    return decision;
}

CompatDecision CompatRules::EvaluateHwnd(HWND hwnd, const std::wstring& appKey) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, 128);
    std::wstring exePath;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid) {
        if (HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            wchar_t buf[32768]{};
            DWORD len = 32768;
            if (QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0) {
                exePath.assign(buf, len);
            }
            CloseHandle(proc);
        }
    }
    return Evaluate(exePath, cls, appKey);
}

void CompatRules::ResetForTesting() {
    auto& s = State();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.rules = BuiltinBaselineRules();
    s.initialized = true;
    s.lastCheckTick = GetTickCount64();
    s.hasFileTime = false;
}

}  // namespace lume::platform::windows
