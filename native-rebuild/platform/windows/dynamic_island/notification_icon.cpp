#include "platform/windows/dynamic_island/notification_icon.h"
#include <windows.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace lume::platform::windows {
namespace {
using Microsoft::WRL::ComPtr;
constexpr std::array<std::string_view, NotificationIconCache::Capacity> Keys{
    "qq", "wechat", "water", "stand", "sleep", "severe", "rain", "temperature", "preview", "off-work", "off-work-squidward", "lume"};
constexpr std::size_t MaxFileBytes = 512 * 1024;
constexpr UINT MaxDimension = 256;

std::shared_ptr<const WidgetBitmap> Decode(std::string_view key) {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    if (!length || length >= std::size(executable)) return {};
    const auto path = std::filesystem::path(executable).parent_path() / L"ui" / L"assets" / L"notifications" /
        (std::wstring(key.begin(), key.end()) + L".png");
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return {};
    const auto lengthBytes = file.tellg();
    if (lengthBytes <= 0 || lengthBytes > static_cast<std::streamoff>(MaxFileBytes)) return {};
    std::vector<BYTE> bytes(static_cast<std::size_t>(lengthBytes));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return {};
    // Reject other formats before allowing WIC to select a decoder.
    constexpr std::array<BYTE, 8> signature{0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    if (bytes.size() < signature.size() || !std::equal(signature.begin(), signature.end(), bytes.begin())) return {};
    ComPtr<IWICImagingFactory> factory; ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder; ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT width = 0, height = 0, frames = 0; GUID format{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetContainerFormat(&format)) || !IsEqualGUID(format, GUID_ContainerFormatPng) ||
        FAILED(decoder->GetFrameCount(&frames)) || frames != 1 ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        !width || !height || width > MaxDimension || height > MaxDimension ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
            nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = width; bitmap->height = height;
    bitmap->pixels.resize(static_cast<std::size_t>(width) * height);
    if (FAILED(converter->CopyPixels(nullptr, width * 4, width * height * 4,
        reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    return bitmap;
}
} // namespace

std::shared_ptr<const WidgetBitmap> NotificationIconCache::Load(std::string_view key) {
    const auto found = std::find(Keys.begin(), Keys.end(), key);
    if (found == Keys.end()) return {};
    const auto index = static_cast<std::size_t>(found - Keys.begin());
    if (!attempted_[index]) {
        attempted_[index] = true;
        bitmaps_[index] = Decode(*found);
    }
    return bitmaps_[index];
}
void NotificationIconCache::Clear() {
    bitmaps_ = {}; attempted_ = {};
}

namespace {
std::mutex g_appIconMutex;
std::unordered_map<std::wstring, std::shared_ptr<const WidgetBitmap>> g_appIconCache;

std::wstring NormalizeIconKey(std::wstring_view path) {
    std::wstring key(path);
    for (auto& c : key) {
        if (c == L'/') c = L'\\';
        else c = static_cast<wchar_t>(std::towlower(c));
    }
    return key;
}

std::shared_ptr<const WidgetBitmap> IconToBitmap(HICON icon, UINT size = 48) {
    if (!icon) return {};
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(size);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(size);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::shared_ptr<const WidgetBitmap> result;
    if (memDc && dib && bits) {
        HGDIOBJ prev = SelectObject(memDc, dib);
        std::memset(bits, 0, static_cast<std::size_t>(size) * size * 4);
        if (DrawIconEx(memDc, 0, 0, icon, static_cast<int>(size), static_cast<int>(size), 0, nullptr, DI_NORMAL)) {
            auto bitmap = std::make_shared<WidgetBitmap>();
            bitmap->width = size;
            bitmap->height = size;
            bitmap->pixels.resize(static_cast<std::size_t>(size) * size);
            std::memcpy(bitmap->pixels.data(), bits, bitmap->pixels.size() * 4);
            bool hasAlpha = false;
            bool hasRgb = false;
            for (const std::uint32_t px : bitmap->pixels) {
                if ((px >> 24) != 0) { hasAlpha = true; break; }
                if ((px & 0x00FFFFFFu) != 0) hasRgb = true;
            }
            if (!hasAlpha && hasRgb) {
                for (auto& px : bitmap->pixels) {
                    if ((px & 0x00FFFFFFu) != 0) px |= 0xFF000000u;
                }
                hasAlpha = true;
            } else if (hasAlpha) {
                // DrawIconEx writes straight alpha on some icons; premultiply safely only if any channel exceeds alpha.
                bool needsPremul = false;
                for (const std::uint32_t px : bitmap->pixels) {
                    const unsigned a = (px >> 24) & 0xFFu;
                    const unsigned r = (px >> 16) & 0xFFu;
                    const unsigned g = (px >> 8) & 0xFFu;
                    const unsigned b = px & 0xFFu;
                    if (r > a || g > a || b > a) { needsPremul = true; break; }
                }
                if (needsPremul) {
                    for (auto& px : bitmap->pixels) {
                        const unsigned a = (px >> 24) & 0xFFu;
                        const unsigned r = (((px >> 16) & 0xFFu) * a + 127u) / 255u;
                        const unsigned g = (((px >> 8) & 0xFFu) * a + 127u) / 255u;
                        const unsigned b = ((px & 0xFFu) * a + 127u) / 255u;
                        px = (a << 24) | (r << 16) | (g << 8) | b;
                    }
                }
            }
            if (hasAlpha) result = std::move(bitmap);
        }
        SelectObject(memDc, prev);
    }
    if (dib) DeleteObject(dib);
    if (memDc) DeleteDC(memDc);
    if (screenDc) ReleaseDC(nullptr, screenDc);
    return result;
}
}  // namespace

std::shared_ptr<const WidgetBitmap> ExtractAppNotificationIcon(std::wstring_view executablePath, HWND window) {
    const std::wstring key = NormalizeIconKey(executablePath);
    if (!key.empty()) {
        std::lock_guard lock(g_appIconMutex);
        const auto it = g_appIconCache.find(key);
        if (it != g_appIconCache.end()) return it->second;
    }

    std::shared_ptr<const WidgetBitmap> bitmap;
    const bool isWindowsApps = key.find(L"\\windowsapps\\") != std::wstring::npos;

    auto tryWindowIcon = [&]() {
        if (!window || !IsWindow(window)) return;
        HICON hIcon = nullptr;
        DWORD_PTR msgResult = 0;
        if (SendMessageTimeoutW(window, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 60, &msgResult) && msgResult) {
            hIcon = reinterpret_cast<HICON>(msgResult);
        }
        if (!hIcon) hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(window, GCLP_HICON));
        if (!hIcon && SendMessageTimeoutW(window, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 60, &msgResult) && msgResult) {
            hIcon = reinterpret_cast<HICON>(msgResult);
        }
        if (hIcon) bitmap = IconToBitmap(hIcon, 48);
    };

    auto tryShellIcon = [&]() {
        if (executablePath.empty()) return;
        const std::wstring pathStr(executablePath);
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(pathStr.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            bitmap = IconToBitmap(sfi.hIcon, 48);
            DestroyIcon(sfi.hIcon);
        }
    };

    if (isWindowsApps) {
        tryWindowIcon();
        if (!bitmap) tryShellIcon();
    } else {
        tryShellIcon();
        if (!bitmap) tryWindowIcon();
    }

    if (!key.empty()) {
        std::lock_guard lock(g_appIconMutex);
        if (g_appIconCache.size() >= 64) g_appIconCache.clear();
        g_appIconCache[key] = bitmap;
    }
    return bitmap;
}

void ClearAppNotificationIconCache() {
    std::lock_guard lock(g_appIconMutex);
    g_appIconCache.clear();
}
} // namespace lume::platform::windows
