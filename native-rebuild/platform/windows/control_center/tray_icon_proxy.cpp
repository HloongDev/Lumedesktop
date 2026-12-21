#include "platform/windows/control_center/tray_icon_proxy.h"
#include "platform/windows/lume_resource.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/msix_app_resolve.h"
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {
constexpr int kIconRenderSize = 48;

// Renders any Win32 HICON (32-bit ARGB, 24-bit+mask, or 1-bit monochrome) into
// an exact premultiplied BGRA WidgetBitmap using black/white double-render so
// legacy icons never turn invisible or get black boxes.
std::shared_ptr<const WidgetBitmap> RenderIconToBitmap(HICON icon, int size = kIconRenderSize) {
    if (!icon || size <= 0) return nullptr;
    HDC screen = GetDC(nullptr);
    if (!screen) return nullptr;
    HDC dc = CreateCompatibleDC(screen);
    if (!dc) {
        ReleaseDC(nullptr, screen);
        return nullptr;
    }

    auto renderOnBackground = [&](std::uint32_t bgFill, std::vector<std::uint32_t>& out) -> bool {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = size;
        bmi.bmiHeader.biHeight = -size;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP dib = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib || !bits) {
            if (dib) DeleteObject(dib);
            return false;
        }
        auto* px = static_cast<std::uint32_t*>(bits);
        const std::size_t count = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);
        std::fill(px, px + count, bgFill);
        HGDIOBJ prev = SelectObject(dc, dib);
        const BOOL ok = DrawIconEx(dc, 0, 0, icon, size, size, 0, nullptr, DI_NORMAL);
        SelectObject(dc, prev);
        if (ok) {
            out.assign(px, px + count);
        }
        DeleteObject(dib);
        return ok != FALSE;
    };

    std::vector<std::uint32_t> onBlack;
    std::vector<std::uint32_t> onWhite;
    const bool ok = renderOnBackground(0x00000000u, onBlack) && renderOnBackground(0x00FFFFFFu, onWhite);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    if (!ok || onBlack.size() != onWhite.size()) return nullptr;

    auto bmp = std::make_shared<WidgetBitmap>();
    bmp->width = static_cast<std::uint32_t>(size);
    bmp->height = static_cast<std::uint32_t>(size);
    bmp->pixels.resize(onBlack.size());
    bool anyOpaque = false;
    for (std::size_t i = 0; i < onBlack.size(); ++i) {
        const std::uint32_t bk = onBlack[i];
        const std::uint32_t wh = onWhite[i];
        const int b0 = static_cast<int>(bk & 0xFFu);
        const int g0 = static_cast<int>((bk >> 8) & 0xFFu);
        const int r0 = static_cast<int>((bk >> 16) & 0xFFu);
        const int b1 = static_cast<int>(wh & 0xFFu);
        const int g1 = static_cast<int>((wh >> 8) & 0xFFu);
        const int r1 = static_cast<int>((wh >> 16) & 0xFFu);
        const int aR = std::clamp(255 - (r1 - r0), 0, 255);
        const int aG = std::clamp(255 - (g1 - g0), 0, 255);
        const int aB = std::clamp(255 - (b1 - b0), 0, 255);
        const int a = (aR + aG + aB + 1) / 3;
        if (a > 8) anyOpaque = true;
        const std::uint32_t pr = static_cast<std::uint32_t>(std::min(r0, a));
        const std::uint32_t pg = static_cast<std::uint32_t>(std::min(g0, a));
        const std::uint32_t pb = static_cast<std::uint32_t>(std::min(b0, a));
        const std::uint32_t pa = static_cast<std::uint32_t>(a);
        bmp->pixels[i] = (pa << 24) | (pr << 16) | (pg << 8) | pb;
    }
    return anyOpaque ? bmp : nullptr;
}

std::wstring ProcessExePath(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t buf[MAX_PATH * 4]{};
    DWORD len = static_cast<DWORD>(std::size(buf));
    std::wstring path;
    if (QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0) {
        path.assign(buf, len);
    }
    CloseHandle(proc);
    return path;
}

std::shared_ptr<const WidgetBitmap> FallbackIconForWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return nullptr;
    DWORD_PTR res = 0;
    HICON icon = nullptr;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 60, &res) && res) {
        icon = reinterpret_cast<HICON>(res);
    } else if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 60, &res) && res) {
        icon = reinterpret_cast<HICON>(res);
    } else if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 60, &res) && res) {
        icon = reinterpret_cast<HICON>(res);
    }
    if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    if (icon) {
        if (auto bmp = RenderIconToBitmap(icon)) return bmp;
    }
    const auto exe = ProcessExePath(hwnd);
    if (!exe.empty()) {
        HICON extracted = nullptr;
        if (ExtractIconExW(exe.c_str(), 0, &extracted, nullptr, 1) > 0 && extracted) {
            auto bmp = RenderIconToBitmap(extracted);
            DestroyIcon(extracted);
            if (bmp) return bmp;
        }
    }
    return nullptr;
}

std::wstring FallbackNameForWindow(HWND hwnd) {
    wchar_t title[256]{};
    if (GetWindowTextW(hwnd, title, 256) > 0 && title[0]) return title;
    const auto exe = ProcessExePath(hwnd);
    if (!exe.empty()) return std::filesystem::path(exe).stem().wstring();
    return {};
}

bool IsExplorerSystemIcon(HWND hwnd) {
    const auto exe = ProcessExePath(hwnd);
    if (exe.empty()) return false;
    const auto name = std::filesystem::path(exe).filename().wstring();
    return _wcsicmp(name.c_str(), L"explorer.exe") == 0 ||
           _wcsicmp(name.c_str(), L"ShellExperienceHost.exe") == 0;
}

bool SameGuid(const GUID& a, const GUID& b) {
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

std::wstring ToLowerCopy(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    return value;
}

std::wstring ExpandKnownFolderPath(std::wstring_view raw) {
    if (raw.empty()) return {};
    std::wstring path(raw);
    if (path.front() == L'{') {
        const auto closeBrace = path.find(L'}');
        if (closeBrace != std::wstring::npos && closeBrace > 1) {
            const std::wstring guidText = path.substr(0, closeBrace + 1);
            KNOWNFOLDERID folderId{};
            if (SUCCEEDED(CLSIDFromString(guidText.c_str(), &folderId))) {
                PWSTR folderPath = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &folderPath)) && folderPath) {
                    std::wstring resolved(folderPath);
                    CoTaskMemFree(folderPath);
                    if (closeBrace + 1 < path.size()) {
                        resolved.append(path.substr(closeBrace + 1));
                    }
                    path = std::move(resolved);
                }
            }
        }
    }
    if (path.find(L'%') != std::wstring::npos) {
        wchar_t expanded[32768]{};
        const DWORD len = ExpandEnvironmentStringsW(path.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
        if (len > 0 && len < std::size(expanded)) {
            path.assign(expanded, len - 1);
        }
    }
    return path;
}

std::shared_ptr<WidgetBitmap> DecodePngToBitmap(const std::vector<BYTE>& bytes) {
    if (bytes.size() < 8) return nullptr;
    const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(initHr);
    struct CoGuard {
        bool active;
        ~CoGuard() { if (active) CoUninitialize(); }
    } guard{needUninit};

    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) || !factory) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) || !stream) return nullptr;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),
                                            static_cast<DWORD>(bytes.size())))) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                &decoder)) || !decoder) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH)) || srcW == 0 || srcH == 0 || srcW > 2048 || srcH > 2048) {
        return nullptr;
    }

    // WidgetCanvas::ImageBitmap rejects bitmaps larger than 256x256, and tray
    // icons render at 24 DIP. Scale oversized snapshots (e.g. 512x512 Electron
    // icons) down to 64px max so they always render crisply and use minimal RAM.
    constexpr UINT kMaxDecodedIconDim = 64;
    Microsoft::WRL::ComPtr<IWICBitmapSource> source = frame;
    if (srcW > kMaxDecodedIconDim || srcH > kMaxDecodedIconDim) {
        const UINT maxDim = std::max(srcW, srcH);
        const UINT dstW = std::max<UINT>(1, (srcW * kMaxDecodedIconDim + maxDim / 2) / maxDim);
        const UINT dstH = std::max<UINT>(1, (srcH * kMaxDecodedIconDim + maxDim / 2) / maxDim);
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler &&
            SUCCEEDED(scaler->Initialize(frame.Get(), dstW, dstH, WICBitmapInterpolationModeHighQualityCubic))) {
            source = scaler;
        } else {
            return nullptr;
        }
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) || !converter) return nullptr;
    if (FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    UINT w = 0, h = 0;
    if (FAILED(converter->GetSize(&w, &h)) || w == 0 || h == 0 || w > 256 || h > 256) return nullptr;
    auto bmp = std::make_shared<WidgetBitmap>();
    bmp->width = w;
    bmp->height = h;
    bmp->pixels.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    if (FAILED(converter->CopyPixels(nullptr, w * 4u, static_cast<UINT>(bmp->pixels.size() * sizeof(std::uint32_t)),
                                     reinterpret_cast<BYTE*>(bmp->pixels.data())))) {
        return nullptr;
    }
    bool anyOpaque = false;
    for (const std::uint32_t px : bmp->pixels) {
        if ((px >> 24) > 8) {
            anyOpaque = true;
            break;
        }
    }
    return anyOpaque ? bmp : nullptr;
}

struct RegistryTraySnapshot {
    std::wstring exePath;
    std::wstring exeLower;
    std::wstring tooltip;
    bool hasExplicitTooltip = false;
    DWORD pid = 0;
    UINT uID = 0;
    int qualityScore = 0;
    std::shared_ptr<const WidgetBitmap> icon;
};

struct RunningProcessSnapshot {
    std::unordered_map<std::wstring, DWORD> byFullPath;
    std::unordered_map<std::wstring, DWORD> byInaccessibleName;
};

RunningProcessSnapshot SnapshotRunningExePids() {
    RunningProcessSnapshot out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    const DWORD selfPid = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == 0 || pe.th32ProcessID == selfPid) continue;
        bool resolvedFull = false;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (proc) {
            wchar_t buf[32768]{};
            DWORD len = 32768;
            if (QueryFullProcessImageNameW(proc, 0, buf, &len) && len > 0) {
                std::wstring lower = ToLowerCopy(std::wstring(buf, len));
                out.byFullPath.try_emplace(std::move(lower), pe.th32ProcessID);
                resolvedFull = true;
            }
            CloseHandle(proc);
        }
        if (!resolvedFull && pe.szExeFile[0]) {
            out.byInaccessibleName.try_emplace(ToLowerCopy(pe.szExeFile), pe.th32ProcessID);
        }
    }
    CloseHandle(snap);
    return out;
}

bool IsIgnoredSystemExe(const std::wstring& exePath) {
    if (exePath.empty()) return true;
    const auto name = std::filesystem::path(exePath).filename().wstring();
    return _wcsicmp(name.c_str(), L"explorer.exe") == 0 ||
           _wcsicmp(name.c_str(), L"ShellExperienceHost.exe") == 0 ||
           _wcsicmp(name.c_str(), L"SecurityHealthSystray.exe") == 0 ||
           _wcsicmp(name.c_str(), L"LumeShell.exe") == 0;
}

std::vector<RegistryTraySnapshot> ReadNotifyIconSettingsSnapshots(
    const RunningProcessSnapshot& running) {
    std::unordered_map<std::wstring, RegistryTraySnapshot> bestByExe;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root) != ERROR_SUCCESS) {
        return {};
    }
    DWORD index = 0;
    wchar_t subName[256]{};
    for (;;) {
        DWORD subLen = 256;
        if (RegEnumKeyExW(root, index++, subName, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }
        HKEY sub = nullptr;
        if (RegOpenKeyExW(root, subName, 0, KEY_READ, &sub) != ERROR_SUCCESS) continue;
        wchar_t exeBuf[2048]{};
        DWORD exeBytes = sizeof(exeBuf);
        DWORD type = 0;
        if (RegQueryValueExW(sub, L"ExecutablePath", nullptr, &type,
                             reinterpret_cast<LPBYTE>(exeBuf), &exeBytes) == ERROR_SUCCESS &&
            (type == REG_SZ || type == REG_EXPAND_SZ) && exeBuf[0]) {
            std::wstring exe = ExpandKnownFolderPath(exeBuf);
            std::wstring lower = ToLowerCopy(exe);
            DWORD matchedPid = 0;
            bool exactPathMatch = false;
            std::wstring dedupKey;
            if (!IsIgnoredSystemExe(exe)) {
                if (const auto it = running.byFullPath.find(lower); it != running.byFullPath.end()) {
                    matchedPid = it->second;
                    exactPathMatch = true;
                    dedupKey = lower;
                } else {
                    const std::wstring fileLower = ToLowerCopy(std::filesystem::path(exe).filename().wstring());
                    if (const auto itName = running.byInaccessibleName.find(fileLower);
                        itName != running.byInaccessibleName.end()) {
                        std::error_code ec;
                        if (std::filesystem::exists(exe, ec)) {
                            matchedPid = itName->second;
                            dedupKey = L"name:" + fileLower;
                        }
                    }
                }
            }
            if (matchedPid != 0) {
                RegistryTraySnapshot snap{};
                snap.exePath = std::move(exe);
                snap.exeLower = std::move(lower);
                snap.pid = matchedPid;

                wchar_t tipBuf[512]{};
                DWORD tipBytes = sizeof(tipBuf);
                if (RegQueryValueExW(sub, L"InitialTooltip", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(tipBuf), &tipBytes) == ERROR_SUCCESS &&
                    type == REG_SZ) {
                    snap.tooltip = tipBuf;
                }
                DWORD uid = 0;
                DWORD uidBytes = sizeof(uid);
                if (RegQueryValueExW(sub, L"UID", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(&uid), &uidBytes) == ERROR_SUCCESS &&
                    type == REG_DWORD) {
                    snap.uID = uid;
                }
                DWORD pngBytes = 0;
                if (RegQueryValueExW(sub, L"IconSnapshot", nullptr, &type, nullptr, &pngBytes) == ERROR_SUCCESS &&
                    type == REG_BINARY && pngBytes > 8 && pngBytes <= 512 * 1024) {
                    std::vector<BYTE> png(pngBytes);
                    if (RegQueryValueExW(sub, L"IconSnapshot", nullptr, &type, png.data(), &pngBytes) == ERROR_SUCCESS) {
                        snap.icon = DecodePngToBitmap(png);
                    }
                }
                if (!snap.icon) {
                    HICON extracted = nullptr;
                    if (ExtractIconExW(snap.exePath.c_str(), 0, &extracted, nullptr, 1) > 0 && extracted) {
                        snap.icon = RenderIconToBitmap(extracted);
                        DestroyIcon(extracted);
                    }
                }
                const bool hasTooltip = !snap.tooltip.empty();
                snap.hasExplicitTooltip = hasTooltip;
                if (!hasTooltip) {
                    snap.tooltip = std::filesystem::path(snap.exePath).stem().wstring();
                }
                snap.qualityScore = (hasTooltip ? 100 : 0) + (snap.icon ? 50 : 0) +
                                    (exactPathMatch ? 20 : 0) +
                                    static_cast<int>(std::min<DWORD>(pngBytes / 64u, 40u));
                if (snap.icon || !snap.tooltip.empty()) {
                    auto it = bestByExe.find(dedupKey);
                    if (it == bestByExe.end() || snap.qualityScore > it->second.qualityScore) {
                        bestByExe.insert_or_assign(std::move(dedupKey), std::move(snap));
                    }
                }
            }
        }
        RegCloseKey(sub);
    }
    RegCloseKey(root);
    // Deduplicate multi-process tray companions that share the exact same
    // explicit tooltip (e.g. nvcontainer.exe + NVDisplay.Container.exe both
    // registering "NVIDIA 设置"), keeping the highest-scoring entry.
    std::unordered_map<std::wstring, RegistryTraySnapshot> bestByTooltip;
    std::vector<RegistryTraySnapshot> out;
    out.reserve(bestByExe.size());
    for (auto& [_, snap] : bestByExe) {
        if (snap.hasExplicitTooltip && !snap.tooltip.empty()) {
            const std::wstring tipKey = ToLowerCopy(snap.tooltip);
            auto it = bestByTooltip.find(tipKey);
            if (it == bestByTooltip.end() || snap.qualityScore > it->second.qualityScore) {
                bestByTooltip.insert_or_assign(tipKey, std::move(snap));
            }
        } else {
            out.push_back(std::move(snap));
        }
    }
    for (auto& [_, snap] : bestByTooltip) {
        out.push_back(std::move(snap));
    }
    std::sort(out.begin(), out.end(), [](const RegistryTraySnapshot& a, const RegistryTraySnapshot& b) {
        return _wcsicmp(a.tooltip.c_str(), b.tooltip.c_str()) < 0;
    });
    return out;
}

HWND FindMainWindowForExePath(const std::wstring& exePath) {
    if (exePath.empty()) return nullptr;
    struct Search {
        std::wstring targetLower;
        std::wstring targetMsixKey;
        HWND found = nullptr;
    } search{ToLowerCopy(exePath), CanonicalMsixKey(exePath).value_or(L""), nullptr};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* s = reinterpret_cast<Search*>(lp);
        if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TOOLWINDOW) != 0) return TRUE;
        const std::wstring wExe = ProcessExePath(hwnd);
        if (wExe.empty()) return TRUE;
        if (ToLowerCopy(wExe) == s->targetLower ||
            (!s->targetMsixKey.empty() && CanonicalMsixKey(wExe).value_or(L"") == s->targetMsixKey)) {
            s->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

HWND FindMainWindowForPid(DWORD pid) {
    struct Search { DWORD pid; HWND found = nullptr; } search{pid, nullptr};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* s = reinterpret_cast<Search*>(lp);
        DWORD wpid = 0;
        GetWindowThreadProcessId(hwnd, &wpid);
        if (wpid != s->pid || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        if (IsWindowVisible(hwnd)) {
            s->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

bool IsZeroGuid(const GUID& g) {
    static constexpr GUID kZero{};
    return SameGuid(g, kZero);
}

struct StoredTrayIcon {
    HWND hwnd = nullptr;
    UINT uID = 0;
    UINT callbackMessage = 0;
    UINT version = 0;
    bool hasGuid = false;
    GUID guid{};
    bool hidden = false;
    std::wstring name;
    std::shared_ptr<const WidgetBitmap> icon;
};

struct ProxyState {
    std::mutex mutex;
    std::vector<StoredTrayIcon> entries;
    HWND lastClickHwnd = nullptr;
    UINT lastClickUid = 0;
    RECT lastClickRect{};
    ULONGLONG lastClickTick = 0;
    std::atomic<bool> started{false};
    std::atomic<bool> selfBroadcasting{false};
    std::atomic<HWND> proxyWindow{nullptr};
    UINT taskbarCreatedMsg = 0;

    static ProxyState& Instance() {
        static ProxyState state;
        return state;
    }

    int FindLocked(HWND hwnd, UINT uID, bool hasGuid, const GUID& guid) const {
        if (hasGuid && !IsZeroGuid(guid)) {
            for (std::size_t i = 0; i < entries.size(); ++i) {
                if (entries[i].hasGuid && SameGuid(entries[i].guid, guid)) return static_cast<int>(i);
            }
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].hwnd == hwnd && entries[i].uID == uID) return static_cast<int>(i);
        }
        return -1;
    }
};
}  // namespace

void EnsureTrayProxyStarted() {
    // Do NOT register a fake topmost Shell_TrayWnd window here: shadowing
    // Explorer's Shell_TrayWnd hijacks FindWindowW(L"Shell_TrayWnd", nullptr)
    // system-wide, breaking Shell_NotifyIconW(NIM_ADD) (including Lume's own
    // ApplicationTray), SHAppBarMessage, and Win11 XAML taskbar detection.
    // SnapshotTrayProxyItems() reads live tray apps safely from
    // HKCU\Control Panel\NotifyIconSettings intersected with running processes.
    auto& state = ProxyState::Instance();
    state.started.store(true);
}

std::vector<TrayOverflowItem> SnapshotTrayProxyItems() {
    EnsureTrayProxyStarted();
    auto& state = ProxyState::Instance();

    // Copy candidates under lock, then resolve any missing fallback icons/names outside lock.
    std::vector<StoredTrayIcon> snapshot;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.entries.erase(
            std::remove_if(state.entries.begin(), state.entries.end(),
                           [](const StoredTrayIcon& e) { return !e.hwnd || !IsWindow(e.hwnd); }),
            state.entries.end());
        snapshot = state.entries;
    }

    std::vector<TrayOverflowItem> out;
    out.reserve(snapshot.size());
    std::unordered_set<std::wstring> capturedExes;
    const auto runningPids = SnapshotRunningExePids();
    const auto regSnapshots = ReadNotifyIconSettingsSnapshots(runningPids);

    for (auto& entry : snapshot) {
        if (entry.hidden || !entry.hwnd || !IsWindow(entry.hwnd)) continue;
        if (IsExplorerSystemIcon(entry.hwnd)) continue;
        const std::wstring exe = ProcessExePath(entry.hwnd);
        const std::wstring exeLower = ToLowerCopy(exe);
        if (!exeLower.empty()) capturedExes.insert(exeLower);

        if (!entry.icon) {
            for (const auto& reg : regSnapshots) {
                if (!exeLower.empty() && reg.exeLower == exeLower && reg.icon) {
                    entry.icon = reg.icon;
                    break;
                }
            }
            if (!entry.icon) entry.icon = FallbackIconForWindow(entry.hwnd);
            if (entry.icon) {
                std::lock_guard<std::mutex> lock(state.mutex);
                const int idx = state.FindLocked(entry.hwnd, entry.uID, entry.hasGuid, entry.guid);
                if (idx >= 0 && !state.entries[static_cast<std::size_t>(idx)].icon) {
                    state.entries[static_cast<std::size_t>(idx)].icon = entry.icon;
                }
            }
        }
        if (entry.name.empty()) {
            for (const auto& reg : regSnapshots) {
                if (!exeLower.empty() && reg.exeLower == exeLower && !reg.tooltip.empty()) {
                    entry.name = reg.tooltip;
                    break;
                }
            }
            if (entry.name.empty()) entry.name = FallbackNameForWindow(entry.hwnd);
        }
        if (!entry.icon && entry.name.empty()) continue;

        TrayOverflowItem item{};
        item.name = entry.name;
        item.exePath = exe;
        item.hwnd = entry.hwnd;
        item.uID = entry.uID;
        item.callbackMessage = entry.callbackMessage;
        item.version = entry.version;
        item.icon = entry.icon;
        out.push_back(std::move(item));
    }

    // Fuse live tray apps registered in Win11 NotifyIconSettings that did not
    // re-register after TaskbarCreated.
    for (const auto& reg : regSnapshots) {
        if (capturedExes.count(reg.exeLower)) continue;
        capturedExes.insert(reg.exeLower);
        TrayOverflowItem item{};
        item.name = reg.tooltip;
        item.exePath = reg.exePath;
        item.uID = reg.uID;
        item.icon = reg.icon;
        if (reg.pid != 0) {
            item.hwnd = FindMainWindowForPid(reg.pid);
        }
        if (!item.hwnd && !reg.exePath.empty()) {
            item.hwnd = FindMainWindowForExePath(reg.exePath);
        }
        out.push_back(std::move(item));
    }

    // Include Lume's own live ApplicationTray icon with its real callback HWND
    // so both left-click (open) and right-click (Lume tray menu) work directly.
    if (HWND lumeTray = FindWindowW(lume::window_ids::TrayClass, nullptr); lumeTray && IsWindow(lumeTray)) {
        TrayOverflowItem lumeItem{};
        lumeItem.name = L"Lume";
        lumeItem.exePath = ProcessExePath(lumeTray);
        lumeItem.hwnd = lumeTray;
        lumeItem.uID = 1;
        lumeItem.callbackMessage = WM_APP + 41;
        lumeItem.version = 0;
        if (HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_LUME_APP))) {
            lumeItem.icon = RenderIconToBitmap(icon);
        }
        if (!lumeItem.icon && !lumeItem.exePath.empty()) {
            HICON extracted = nullptr;
            if (ExtractIconExW(lumeItem.exePath.c_str(), 0, &extracted, nullptr, 1) > 0 && extracted) {
                lumeItem.icon = RenderIconToBitmap(extracted);
                DestroyIcon(extracted);
            }
        }
        if (lumeItem.icon) {
            out.insert(out.begin(), std::move(lumeItem));
        }
    }
    return out;
}

void DismissActiveNativeTrayPopup() {
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        if (!IsWindowVisible(hwnd)) return TRUE;
        wchar_t cls[96]{};
        if (!GetClassNameW(hwnd, cls, 96)) return TRUE;
        if (wcscmp(cls, L"#32768") == 0 ||
            wcsstr(cls, L"QWindowPopupSaveBits") != nullptr ||
            wcscmp(cls, L"NotifyIconOverflowWindow") == 0) {
            PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        return TRUE;
    }, 0);
}

bool DispatchTrayItemClick(const TrayOverflowItem& item, bool rightClick, POINT screenPos,
                           bool doubleClick) {
    DismissActiveNativeTrayPopup();
    if (!item.callbackMessage) {
        HWND targetHwnd = (item.hwnd && IsWindow(item.hwnd)) ? item.hwnd : nullptr;
        if (!targetHwnd && !item.exePath.empty()) {
            targetHwnd = FindMainWindowForExePath(item.exePath);
        }
        if (targetHwnd && IsWindow(targetHwnd)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(targetHwnd, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            if (IsIconic(targetHwnd)) ShowWindowAsync(targetHwnd, SW_RESTORE);
            SetForegroundWindow(targetHwnd);
            return true;
        }
        if (!item.exePath.empty()) {
            if (IsWindowsAppsPath(item.exePath)) {
                if (const auto resolved = ResolveMsixApp(item.exePath); resolved && !resolved->aumid.empty()) {
                    if (LaunchMsixAppByAumid(resolved->aumid)) return true;
                }
            }
            const auto res = reinterpret_cast<INT_PTR>(
                ShellExecuteW(nullptr, L"open", item.exePath.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
            return res > 32;
        }
        return false;
    }
    if (!item.hwnd || !IsWindow(item.hwnd)) return false;
    {
        auto& state = ProxyState::Instance();
        std::lock_guard<std::mutex> lock(state.mutex);
        state.lastClickHwnd = item.hwnd;
        state.lastClickUid = item.uID;
        state.lastClickRect = {screenPos.x - 16, screenPos.y - 16, screenPos.x + 16, screenPos.y + 16};
        state.lastClickTick = GetTickCount64();
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(item.hwnd, &pid);
    if (pid) AllowSetForegroundWindow(pid);

    if (item.version >= NOTIFYICON_VERSION_4) {
        const WPARAM wp = MAKEWPARAM(static_cast<SHORT>(screenPos.x), static_cast<SHORT>(screenPos.y));
        SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_MOUSEMOVE, item.uID));
        if (rightClick) {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_RBUTTONDOWN, item.uID));
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_RBUTTONUP, item.uID));
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_CONTEXTMENU, item.uID));
        } else if (doubleClick) {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_LBUTTONDBLCLK, item.uID));
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_LBUTTONUP, item.uID));
        } else {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_LBUTTONDOWN, item.uID));
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(WM_LBUTTONUP, item.uID));
            SendNotifyMessageW(item.hwnd, item.callbackMessage, wp, MAKELPARAM(NIN_SELECT, item.uID));
        }
    } else {
        SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_MOUSEMOVE);
        if (rightClick) {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_RBUTTONDOWN);
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_RBUTTONUP);
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_CONTEXTMENU);
        } else if (doubleClick) {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONDBLCLK);
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONUP);
        } else {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONDOWN);
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONUP);
        }
    }
    return true;
}
}  // namespace lume::platform::windows::control_center
