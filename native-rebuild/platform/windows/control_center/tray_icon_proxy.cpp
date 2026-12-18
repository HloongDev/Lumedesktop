#include "platform/windows/control_center/tray_icon_proxy.h"
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {
constexpr DWORD kTrayDataSignature = 0x34753423u;
constexpr int kIconRenderSize = 48;

#pragma pack(push, 4)
struct NotifyIconData32 {
    DWORD cbSize;
    std::uint32_t hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    std::uint32_t hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    std::uint32_t hBalloonIcon;
};
#pragma pack(pop)

static_assert(offsetof(NotifyIconData32, hWnd) == 0x04);
static_assert(offsetof(NotifyIconData32, uID) == 0x08);
static_assert(offsetof(NotifyIconData32, uFlags) == 0x0C);
static_assert(offsetof(NotifyIconData32, uCallbackMessage) == 0x10);
static_assert(offsetof(NotifyIconData32, hIcon) == 0x14);
static_assert(offsetof(NotifyIconData32, szTip) == 0x18);
static_assert(offsetof(NotifyIconData32, dwState) == 0x118);
static_assert(offsetof(NotifyIconData32, uVersion) == 0x320);
static_assert(offsetof(NotifyIconData32, guidItem) == 0x3A8);

HWND FindExplorerTrayWnd() {
    const DWORD self = GetCurrentProcessId();
    for (HWND w = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); w;
         w = FindWindowExW(nullptr, w, L"Shell_TrayWnd", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid != self) return w;
    }
    return nullptr;
}

HWND DecodeHwnd32(std::uint32_t raw) {
    return reinterpret_cast<HWND>(static_cast<std::intptr_t>(static_cast<std::int32_t>(raw)));
}

HICON DecodeHicon32(std::uint32_t raw) {
    return reinterpret_cast<HICON>(static_cast<std::intptr_t>(static_cast<std::int32_t>(raw)));
}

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

    void HandleNotifyIcon(DWORD message, const std::uint8_t* payload, std::size_t payloadBytes) {
        if (!payload || payloadBytes < 0x18) return;
        NotifyIconData32 data{};
        std::memcpy(&data, payload, std::min(payloadBytes, sizeof(data)));
        const HWND hwnd = DecodeHwnd32(data.hWnd);
        if (!hwnd) return;
        const UINT uID = data.uID;
        const UINT flags = data.uFlags;
        const std::size_t effectiveSize = std::min<std::size_t>(payloadBytes, data.cbSize ? data.cbSize : payloadBytes);
        const bool hasGuid = (flags & NIF_GUID) != 0 &&
            effectiveSize >= offsetof(NotifyIconData32, guidItem) + sizeof(GUID) &&
            !IsZeroGuid(data.guidItem);

        if (message == NIM_DELETE) {
            std::lock_guard<std::mutex> lock(mutex);
            const int idx = FindLocked(hwnd, uID, hasGuid, data.guidItem);
            if (idx >= 0) entries.erase(entries.begin() + idx);
            return;
        }

        if (message == NIM_SETVERSION) {
            if (effectiveSize >= offsetof(NotifyIconData32, uVersion) + sizeof(UINT)) {
                std::lock_guard<std::mutex> lock(mutex);
                const int idx = FindLocked(hwnd, uID, hasGuid, data.guidItem);
                if (idx >= 0) {
                    entries[static_cast<std::size_t>(idx)].version = data.uVersion;
                }
            }
            return;
        }

        if (message != NIM_ADD && message != NIM_MODIFY) return;

        // Render icon outside the lock before the sender can destroy its HICON.
        std::shared_ptr<const WidgetBitmap> renderedIcon;
        if ((flags & NIF_ICON) != 0 && data.hIcon != 0) {
            renderedIcon = RenderIconToBitmap(DecodeHicon32(data.hIcon));
        }

        std::wstring tip;
        bool hasTip = false;
        if ((flags & NIF_TIP) != 0 && effectiveSize > offsetof(NotifyIconData32, szTip)) {
            const std::size_t maxChars = std::min<std::size_t>(
                128, (effectiveSize - offsetof(NotifyIconData32, szTip)) / sizeof(WCHAR));
            const std::size_t len = wcsnlen(data.szTip, maxChars);
            tip.assign(data.szTip, len);
            hasTip = true;
        }

        bool hasHidden = false;
        bool isHidden = false;
        if ((flags & NIF_STATE) != 0 &&
            effectiveSize >= offsetof(NotifyIconData32, dwStateMask) + sizeof(DWORD) &&
            (data.dwStateMask & NIS_HIDDEN) != 0) {
            hasHidden = true;
            isHidden = (data.dwState & NIS_HIDDEN) != 0;
        }

        std::lock_guard<std::mutex> lock(mutex);
        int idx = FindLocked(hwnd, uID, hasGuid, data.guidItem);
        if (idx < 0) {
            StoredTrayIcon entry{};
            entry.hwnd = hwnd;
            entry.uID = uID;
            entries.push_back(std::move(entry));
            idx = static_cast<int>(entries.size() - 1);
        }
        auto& entry = entries[static_cast<std::size_t>(idx)];
        entry.hwnd = hwnd;
        entry.uID = uID;
        if ((flags & NIF_MESSAGE) != 0 && data.uCallbackMessage != 0) {
            entry.callbackMessage = data.uCallbackMessage;
        }
        if (hasGuid) {
            entry.hasGuid = true;
            entry.guid = data.guidItem;
        }
        if (hasTip) entry.name = std::move(tip);
        if (hasHidden) entry.hidden = isHidden;
        if (renderedIcon) entry.icon = std::move(renderedIcon);
        if (entry.version == 0 && effectiveSize >= offsetof(NotifyIconData32, uVersion) + sizeof(UINT) &&
            (data.uVersion == NOTIFYICON_VERSION || data.uVersion == NOTIFYICON_VERSION_4)) {
            entry.version = data.uVersion;
        }
    }

    static LRESULT CALLBACK ProxyProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp) {
        auto& state = Instance();
        if (message == WM_COPYDATA && lp) {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (cds->dwData == 1 && cds->lpData && cds->cbData >= 8 + 0x18) {
                const auto* bytes = static_cast<const std::uint8_t*>(cds->lpData);
                DWORD sig = 0;
                DWORD trayMsg = 0;
                std::memcpy(&sig, bytes, sizeof(DWORD));
                std::memcpy(&trayMsg, bytes + 4, sizeof(DWORD));
                if (sig == kTrayDataSignature) {
                    state.HandleNotifyIcon(trayMsg, bytes + 8, cds->cbData - 8);
                }
            } else if (cds->dwData == 3 && cds->lpData && cds->cbData >= 8) {
                // Shell_NotifyIconGetRect: return the clicked icon's screen rect
                // so Qt/WeChat/Electron tray context menus open at the cursor
                // instead of (0, 0) when Explorer's taskbar is hidden.
                const auto* bytes = static_cast<const std::uint8_t*>(cds->lpData);
                DWORD d0 = 0, d1 = 0;
                if (cds->cbData >= 4) std::memcpy(&d0, bytes + 0, 4);
                if (cds->cbData >= 8) std::memcpy(&d1, bytes + 4, 4);
                DWORD first = d0;
                DWORD rectMsg = 0;
                if (first == kTrayDataSignature) {
                    rectMsg = d1;
                } else if (first == 1 || first == 2) {
                    rectMsg = first;
                }
                if (rectMsg == 1 || rectMsg == 2) {
                    RECT rc{};
                    bool matched = false;
                    {
                        std::lock_guard<std::mutex> lock(state.mutex);
                        if (state.lastClickTick && GetTickCount64() - state.lastClickTick < 3000) {
                            rc = state.lastClickRect;
                            matched = true;
                        }
                    }
                    if (matched) {
                        if (rectMsg == 1) {
                            return MAKELRESULT(static_cast<WORD>(static_cast<SHORT>(rc.left)),
                                               static_cast<WORD>(static_cast<SHORT>(rc.top)));
                        }
                        return MAKELRESULT(static_cast<WORD>(static_cast<SHORT>(rc.right)),
                                           static_cast<WORD>(static_cast<SHORT>(rc.bottom)));
                    }
                }
            }
            // Always forward verbatim to Explorer's real Shell_TrayWnd so native
            // Windows tray, SHAppBarMessage, and Shell_NotifyIconGetRect stay intact.
            if (const HWND explorer = FindExplorerTrayWnd()) {
                DWORD_PTR result = 0;
                if (SendMessageTimeoutW(explorer, WM_COPYDATA, wp, lp, SMTO_ABORTIFHUNG, 500, &result)) {
                    return static_cast<LRESULT>(result);
                }
            }
            return TRUE;
        }
        if (state.taskbarCreatedMsg && message == state.taskbarCreatedMsg && !state.selfBroadcasting.load()) {
            // Explorer restarted and created a fresh Shell_TrayWnd; re-assert topmost
            // Z-order so FindWindowW(L"Shell_TrayWnd", NULL) hits our proxy first.
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wp, lp);
    }
};
}  // namespace

void EnsureTrayProxyStarted() {
    auto& state = ProxyState::Instance();
    bool expected = false;
    if (!state.started.compare_exchange_strong(expected, true)) return;

    try {
        std::thread([&state] {
            state.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
            const HINSTANCE instance = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{sizeof(wc)};
            wc.hInstance = instance;
            wc.lpfnWndProc = ProxyState::ProxyProc;
            wc.lpszClassName = L"Shell_TrayWnd";
            RegisterClassExW(&wc);

            const HWND hwnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                L"Shell_TrayWnd", L"",
                WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
            if (!hwnd) {
                state.started = false;
                return;
            }
            state.proxyWindow = hwnd;
            SetPropW(hwnd, L"LumeTrayProxyWindow", reinterpret_cast<HANDLE>(1));
            ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
            if (state.taskbarCreatedMsg) {
                ChangeWindowMessageFilterEx(hwnd, state.taskbarCreatedMsg, MSGFLT_ALLOW, nullptr);
            }
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);

            // Ask all running tray apps to re-register their icons so they pass
            // through our proxy (and forward to Explorer) with real HICONs.
            if (state.taskbarCreatedMsg) {
                state.selfBroadcasting = true;
                SendNotifyMessageW(HWND_BROADCAST, state.taskbarCreatedMsg, 0, 0);
                // Clear flag after queued self-delivery has had a chance to dispatch.
                MSG flush{};
                while (PeekMessageW(&flush, hwnd, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&flush);
                    DispatchMessageW(&flush);
                }
                state.selfBroadcasting = false;
            }

            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            state.proxyWindow = nullptr;
            DestroyWindow(hwnd);
        }).detach();
    } catch (...) {
        state.started = false;
    }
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
    for (auto& entry : snapshot) {
        if (entry.hidden || !entry.hwnd || !IsWindow(entry.hwnd)) continue;
        if (IsExplorerSystemIcon(entry.hwnd)) continue;
        if (!entry.icon) {
            entry.icon = FallbackIconForWindow(entry.hwnd);
            if (entry.icon) {
                std::lock_guard<std::mutex> lock(state.mutex);
                const int idx = state.FindLocked(entry.hwnd, entry.uID, entry.hasGuid, entry.guid);
                if (idx >= 0 && !state.entries[static_cast<std::size_t>(idx)].icon) {
                    state.entries[static_cast<std::size_t>(idx)].icon = entry.icon;
                }
            }
        }
        if (entry.name.empty()) {
            entry.name = FallbackNameForWindow(entry.hwnd);
        }
        if (!entry.icon && entry.name.empty()) continue;

        TrayOverflowItem item{};
        item.name = entry.name;
        item.hwnd = entry.hwnd;
        item.uID = entry.uID;
        item.callbackMessage = entry.callbackMessage;
        item.version = entry.version;
        item.icon = entry.icon;
        out.push_back(std::move(item));
    }
    return out;
}

bool DispatchTrayItemClick(const TrayOverflowItem& item, bool rightClick, POINT screenPos) {
    if (!item.hwnd || !IsWindow(item.hwnd) || !item.callbackMessage) return false;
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
        } else {
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONDOWN);
            SendNotifyMessageW(item.hwnd, item.callbackMessage, item.uID, WM_LBUTTONUP);
        }
    }
    return true;
}
}  // namespace lume::platform::windows::control_center
