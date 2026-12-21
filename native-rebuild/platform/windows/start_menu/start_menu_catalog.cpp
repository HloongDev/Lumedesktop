#include "platform/windows/start_menu/start_menu_catalog.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/msix_app_resolve.h"
#include "platform/windows/text_util.h"
#include "vendor/nlohmann/json.hpp"

#include <windows.h>
#include <objbase.h>
#include <propkey.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <unordered_set>

namespace lume::platform::windows::start_menu {
namespace {
using Json = nlohmann::json;
using Microsoft::WRL::ComPtr;
constexpr int kAppIconSize = 64;

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return s;
}

std::wstring KnownFolderPath(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    std::wstring result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
        result = raw;
    }
    CoTaskMemFree(raw);
    return result;
}

std::shared_ptr<const WidgetBitmap> ConvertHbitmapToWidgetBitmap(HBITMAP hbmp) {
    if (!hbmp) return nullptr;
    BITMAP bm{};
    if (!GetObjectW(hbmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return nullptr;

    const int w = bm.bmWidth;
    const int h = std::abs(bm.bmHeight);
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;  // Top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    std::vector<std::uint32_t> raw(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    HDC screen = GetDC(nullptr);
    if (!screen) return nullptr;
    const int lines = GetDIBits(screen, hbmp, 0, static_cast<UINT>(h), raw.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screen);
    if (lines <= 0) return nullptr;

    bool hasAlpha = false;
    bool hasColor = false;
    for (std::uint32_t px : raw) {
        if ((px & 0xFF000000u) != 0) hasAlpha = true;
        if ((px & 0x00FFFFFFu) != 0) hasColor = true;
    }
    if (!hasAlpha && !hasColor) return nullptr;

    auto bmp = std::make_shared<WidgetBitmap>();
    bmp->width = static_cast<std::uint32_t>(w);
    bmp->height = static_cast<std::uint32_t>(h);
    bmp->pixels.resize(raw.size());

    // IShellItemImageFactory typically returns straight-alpha BGRA; premultiply safely.
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const std::uint32_t p = raw[i];
        std::uint32_t a = hasAlpha ? ((p >> 24) & 0xFFu) : ((p & 0x00FFFFFFu) ? 255u : 0u);
        std::uint32_t r = (p >> 16) & 0xFFu;
        std::uint32_t g = (p >> 8) & 0xFFu;
        std::uint32_t b = p & 0xFFu;
        if (hasAlpha && (r > a || g > a || b > a)) {
            r = (r * a + 127u) / 255u;
            g = (g * a + 127u) / 255u;
            b = (b * a + 127u) / 255u;
        }
        bmp->pixels[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    return bmp;
}

std::shared_ptr<const WidgetBitmap> ExtractShellItemIcon(IShellItem* item, int size = kAppIconSize) {
    if (!item || size <= 0) return nullptr;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(item->QueryInterface(IID_PPV_ARGS(&factory))) || !factory) return nullptr;

    HBITMAP hbmp = nullptr;
    const SIZE sz{size, size};
    HRESULT hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
    if (FAILED(hr) || !hbmp) {
        hr = factory->GetImage(sz, SIIGBF_ICONONLY, &hbmp);
    }
    if (FAILED(hr) || !hbmp) return nullptr;

    auto bmp = ConvertHbitmapToWidgetBitmap(hbmp);
    DeleteObject(hbmp);
    return bmp;
}

std::shared_ptr<const WidgetBitmap> ExtractCleanPathIcon(const std::wstring& path, int size = kAppIconSize) {
    if (path.empty()) return nullptr;

    // Resolve .lnk target so we never get the Windows shortcut arrow overlay.
    std::wstring iconSource = path;
    if (ToLower(std::filesystem::path(path).extension().wstring()) == L".lnk") {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> persist;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
            SUCCEEDED(link.As(&persist)) &&
            SUCCEEDED(persist->Load(path.c_str(), STGM_READ))) {
            wchar_t targetPath[MAX_PATH]{};
            if (SUCCEEDED(link->GetPath(targetPath, MAX_PATH, nullptr, SLGP_RAWPATH)) && targetPath[0] != L'\0') {
                iconSource = targetPath;
            }
        }
    }

    ComPtr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemFromParsingName(iconSource.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
        if (auto bmp = ExtractShellItemIcon(item.Get(), size)) return bmp;
    }
    return nullptr;
}

int CuratedDefaultPriority(const std::wstring& lowerName) {
    struct PriorityRule {
        const wchar_t* token;
        int score;
    };
    static constexpr PriorityRule kRules[] = {
        {L"microsoft edge", 100},
        {L"google chrome", 99},
        {L"firefox", 98},
        {L"文件资源管理器", 97},
        {L"file explorer", 97},
        {L"设置", 96},
        {L"settings", 96},
        {L"visual studio code", 95},
        {L"antigravity", 94},
        {L"微信", 93},
        {L"wechat", 93},
        {L"qq", 92},
        {L"终端", 91},
        {L"terminal", 91},
        {L"计算器", 90},
        {L"calculator", 90},
        {L"截图工具", 89},
        {L"snipping tool", 89},
        {L"画图", 88},
        {L"paint", 88},
        {L"记事本", 87},
        {L"notepad", 87},
        {L"microsoft store", 86},
        {L"word", 85},
        {L"excel", 84},
        {L"powerpoint", 83},
        {L"photoshop", 82},
        {L"docker", 81},
        {L"steam", 80},
        {L"时钟", 79},
        {L"clock", 79},
        {L"照片", 78},
        {L"photos", 78},
        {L"任务管理器", 77},
        {L"task manager", 77},
        {L"网易云", 76},
        {L"spotify", 75},
        {L"wps", 74},
    };
    for (const auto& rule : kRules) {
        if (lowerName == rule.token || lowerName.find(rule.token) != std::wstring::npos) {
            return rule.score;
        }
    }
    return 0;
}

std::string GetPinnedAppsPath() {
    const std::string root = GetUserDataRootPath();
    if (root.empty()) return {};
    return (std::filesystem::path(root) / "start_menu_pins.json").string();
}

}  // namespace

bool ShouldFilterStartMenuNoise(const std::wstring& name) {
    const std::wstring lower = ToLower(name);
    if (lower.empty()) return true;
    static constexpr const wchar_t* kSkipTokens[] = {
        L"uninstall", L"卸载", L"readme", L"read me", L"license", L"licence",
        L"help", L"帮助", L"manual", L"documentation", L"website", L"官网",
        L"activate ", L"deactivate", L"激活", L"app recovery", L"recovery",
        L"application verifier", L"administrative", L"管理工具",
        L"调试", L"debug", L"safe mode", L"安全模式", L"diagnostic", L"诊断",
        L"command prompt for vs", L"developer command prompt", L"developer powershell",
        L"native tools command prompt", L"cross tools command prompt",
        L"release notes", L"changelog", L"check for updates", L"检查更新",
        L"updater", L"repair", L"修复", L"report a problem", L"feedback hub",
        L"反馈中心", L"telemetry", L"crash", L"sample", L"tutorial", L"教程",
        L"odbc ", L"iscsi", L"component services", L"组件服务",
        L"event viewer", L"事件查看器", L"performance monitor", L"性能监视器",
        L"print management", L"windows memory diagnostic", L"步骤记录器",
        L"character map", L"字符映射表", L"live captions", L"narrator", L"讲述人",
        L"magnifier", L"放大镜", L"on-screen keyboard", L"屏幕键盘",
        L"voice access", L"语音访问", L"quick assist", L"快速助手",
        L"remote desktop", L"get started", L"入门", L"tips", L"提示",
    };
    for (const auto* tok : kSkipTokens) {
        if (lower.find(tok) != std::wstring::npos) return true;
    }
    // Skip duplicate parenthetical variants like "BleachBit (as administrator)" or "App (x86)".
    if (lower.find(L"(as admin") != std::wstring::npos ||
        lower.find(L"(safe") != std::wstring::npos ||
        lower.find(L"(debug") != std::wstring::npos ||
        lower.find(L"（调试") != std::wstring::npos ||
        lower.find(L"（安全") != std::wstring::npos) {
        return true;
    }
    return false;
}

bool ParsePinnedAppIdsJson(const std::string& jsonText, std::vector<std::wstring>& out) {
    const Json parsed = Json::parse(jsonText, nullptr, false);
    if (!parsed.is_object() || !parsed.contains("pinned") || !parsed["pinned"].is_array()) return false;
    std::vector<std::wstring> ids;
    for (const auto& entry : parsed["pinned"]) {
        if (entry.is_string()) {
            const std::wstring w = ToLower(text::Wide(entry.get<std::string>()));
            if (!w.empty()) ids.push_back(w);
        }
    }
    out = std::move(ids);
    return true;
}

std::string SerializePinnedAppIdsJson(const std::vector<std::wstring>& ids) {
    Json arr = Json::array();
    for (const auto& id : ids) arr.push_back(text::Utf8(ToLower(id)));
    Json root = Json::object();
    root["version"] = 1;
    root["pinned"] = std::move(arr);
    return root.dump(2);
}

std::vector<std::wstring> LoadPinnedAppIds() {
    std::vector<std::wstring> ids;
    const std::string path = GetPinnedAppsPath();
    if (path.empty()) return ids;
    LocalSettingsFileStore store;
    std::string content;
    if (store.ReadBounded(path, 64 * 1024, content)) {
        ParsePinnedAppIdsJson(content, ids);
    }
    return ids;
}

bool SavePinnedAppIds(const std::vector<std::wstring>& ids) {
    const std::string path = GetPinnedAppsPath();
    if (path.empty()) return false;
    LocalSettingsFileStore store;
    return store.Write(path, SerializePinnedAppIdsJson(ids));
}

std::vector<StartMenuAppItem> ScanStartMenuCatalog(bool english) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comInit = SUCCEEDED(coHr);

    std::vector<StartMenuAppItem> result;
    std::unordered_set<std::wstring> seenNames;
    const auto savedPins = LoadPinnedAppIds();
    const bool hasSavedPins = !savedPins.empty();
    std::unordered_set<std::wstring> pinSet(savedPins.begin(), savedPins.end());

    // 1. Primary source: Windows AppsFolder (both Win32 & UWP/Store apps, zero shortcut arrows).
    ComPtr<IShellItem> appsFolder;
    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&appsFolder))) &&
        appsFolder) {
        ComPtr<IEnumShellItems> enumerator;
        if (SUCCEEDED(appsFolder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumerator))) &&
            enumerator) {
            ComPtr<IShellItem> child;
            ULONG fetched = 0;
            while (enumerator->Next(1, &child, &fetched) == S_OK && fetched == 1) {
                PWSTR displayName = nullptr;
                PWSTR parsingName = nullptr;
                const HRESULT hrName = child->GetDisplayName(SIGDN_NORMALDISPLAY, &displayName);
                const HRESULT hrParse = child->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsingName);
                if (SUCCEEDED(hrName) && displayName && SUCCEEDED(hrParse) && parsingName) {
                    const std::wstring name(displayName);
                    const std::wstring aumid(parsingName);
                    const std::wstring lowerName = ToLower(name);
                    if (!name.empty() && !aumid.empty() && !ShouldFilterStartMenuNoise(name) &&
                        seenNames.insert(lowerName).second) {
                        StartMenuAppItem item{};
                        item.name = name;
                        item.target = aumid;
                        item.id = L"app:" + ToLower(aumid);
                        item.isAppsFolder = true;
                        item.pinned = pinSet.count(item.id) > 0;
                        item.icon = ExtractShellItemIcon(child.Get(), kAppIconSize);
                        if (item.icon) {
                            result.push_back(std::move(item));
                        }
                    }
                }
                CoTaskMemFree(displayName);
                CoTaskMemFree(parsingName);
                child.Reset();
                if (result.size() >= 360) break;
            }
        }
    }

    // 2. Fallback: scan Start Menu Programs folders only if AppsFolder returned nothing.
    if (result.empty()) {
        auto scanRoot = [&](const std::wstring& rootDir) {
            if (rootDir.empty()) return;
            std::error_code ec;
            if (!std::filesystem::exists(rootDir, ec)) return;
            for (auto it = std::filesystem::recursive_directory_iterator(
                     rootDir, std::filesystem::directory_options::skip_permission_denied, ec);
                 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                const auto p = it->path();
                if (ToLower(p.extension().wstring()) != L".lnk") continue;
                const std::wstring stem = p.stem().wstring();
                const std::wstring lowerName = ToLower(stem);
                if (stem.empty() || ShouldFilterStartMenuNoise(stem)) continue;
                if (!seenNames.insert(lowerName).second) continue;

                StartMenuAppItem item{};
                item.name = stem;
                item.target = p.wstring();
                item.id = ToLower(item.target);
                item.pinned = pinSet.count(item.id) > 0;
                item.icon = ExtractCleanPathIcon(item.target, kAppIconSize);
                result.push_back(std::move(item));
                if (result.size() >= 240) break;
            }
        };
        scanRoot(KnownFolderPath(FOLDERID_Programs));
        scanRoot(KnownFolderPath(FOLDERID_CommonPrograms));
    }

    // 3. Ensure essential Windows tools are always searchable.
    struct BuiltinEntry {
        const wchar_t* id;
        const wchar_t* zh;
        const wchar_t* en;
        const wchar_t* target;
        const wchar_t* iconTarget;
    };
    static constexpr BuiltinEntry kBuiltins[] = {
        {L"builtin:explorer", L"文件资源管理器", L"File Explorer", L"explorer.exe", L"C:\\Windows\\explorer.exe"},
        {L"builtin:taskmgr", L"任务管理器", L"Task Manager", L"taskmgr.exe", L"C:\\Windows\\System32\\Taskmgr.exe"},
        {L"builtin:notepad", L"记事本", L"Notepad", L"notepad.exe", L"C:\\Windows\\System32\\notepad.exe"},
    };
    for (const auto& b : kBuiltins) {
        const std::wstring name = english ? b.en : b.zh;
        if (!seenNames.insert(ToLower(name)).second) continue;
        StartMenuAppItem item{};
        item.id = b.id;
        item.name = name;
        item.target = b.target;
        item.systemBuiltin = true;
        item.pinned = pinSet.count(item.id) > 0;
        item.icon = ExtractCleanPathIcon(b.iconTarget, kAppIconSize);
        result.push_back(std::move(item));
    }

    // Sort: pinned first, then curated everyday apps, then alphabetical.
    std::stable_sort(result.begin(), result.end(), [&](const StartMenuAppItem& a, const StartMenuAppItem& b) {
        if (a.pinned != b.pinned) return a.pinned > b.pinned;
        const int pa = CuratedDefaultPriority(ToLower(a.name));
        const int pb = CuratedDefaultPriority(ToLower(b.name));
        if (!hasSavedPins && pa != pb) return pa > pb;
        return ToLower(a.name) < ToLower(b.name);
    });

    // If user has never customized pins, curate the top 18 everyday apps (1 full 6x3 page).
    if (!hasSavedPins) {
        const std::size_t initialPins = std::min<std::size_t>(result.size(), 18);
        for (std::size_t i = 0; i < initialPins; ++i) result[i].pinned = true;
    }

    if (comInit) CoUninitialize();
    return result;
}

std::vector<StartMenuAppItem> FilterStartMenuApps(const std::vector<StartMenuAppItem>& all,
                                                  const std::wstring& query,
                                                  bool pinnedOnly) {
    const std::wstring q = ToLower(query);
    if (q.empty()) {
        if (!pinnedOnly) return all;
        std::vector<StartMenuAppItem> pinned;
        for (const auto& item : all) {
            if (item.pinned) pinned.push_back(item);
        }
        if (!pinned.empty()) return pinned;
        return all;
    }

    struct Scored {
        int score;
        std::size_t index;
    };
    std::vector<Scored> matches;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const std::wstring lowerName = ToLower(all[i].name);
        const auto pos = lowerName.find(q);
        if (pos != std::wstring::npos) {
            const int score = (pos == 0 ? 100 : 60) + (all[i].pinned ? 15 : 0);
            matches.push_back({score, i});
            continue;
        }
        // Subsequence match for fast abbreviation search (e.g. "vsc" -> "Visual Studio Code").
        std::size_t qi = 0;
        for (wchar_t ch : lowerName) {
            if (qi < q.size() && ch == q[qi]) ++qi;
        }
        if (qi == q.size()) {
            matches.push_back({30 + (all[i].pinned ? 10 : 0), i});
        }
    }

    std::stable_sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) {
        return a.score > b.score;
    });

    std::vector<StartMenuAppItem> out;
    out.reserve(matches.size());
    for (const auto& m : matches) out.push_back(all[m.index]);
    return out;
}

bool LaunchStartMenuApp(const StartMenuAppItem& item, bool runAsAdmin) {
    if (item.target.empty()) return false;
    if (item.isAppsFolder) {
        if (runAsAdmin) {
            // explorer.exe refuses elevation; resolve underlying Win32 target if available.
            const std::wstring appsPath = L"shell:AppsFolder\\" + item.target;
            ComPtr<IShellItem2> shellItem;
            if (SUCCEEDED(SHCreateItemFromParsingName(appsPath.c_str(), nullptr, IID_PPV_ARGS(&shellItem))) &&
                shellItem) {
                PWSTR targetPath = nullptr;
                if (SUCCEEDED(shellItem->GetString(PKEY_Link_TargetParsingPath, &targetPath)) && targetPath) {
                    const std::wstring exe(targetPath);
                    CoTaskMemFree(targetPath);
                    if (!exe.empty()) {
                        const auto res = reinterpret_cast<INT_PTR>(
                            ShellExecuteW(nullptr, L"runas", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                        if (res > 32) return true;
                    }
                }
            }
        }
        if (LaunchMsixAppByAumid(item.target)) return true;
        const std::wstring arg = L"shell:AppsFolder\\" + item.target;
        const auto res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL));
        return res > 32;
    }
    const wchar_t* verb = runAsAdmin ? L"runas" : L"open";
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, verb, item.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

bool RevealStartMenuAppLocation(const StartMenuAppItem& item) {
    if (item.target.empty() || item.systemBuiltin || item.isAppsFolder) return false;
    std::error_code ec;
    if (!std::filesystem::exists(item.target, ec)) return false;
    const std::wstring param = L"/select,\"" + item.target + L"\"";
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL));
    return res > 32;
}

}  // namespace lume::platform::windows::start_menu
