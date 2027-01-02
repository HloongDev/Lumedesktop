#pragma once
#include "desktop-window.h"
#include <dwmapi.h>
#include <atomic>
#include <thread>

// On 22621 and 26100 CreateForWindow can reject Explorer's tool windows with E_INVALIDARG.
// Project only the shell's desktop into a private DWM surface. The shared WGC
// stream still owns permission checks, frame notification, rendering and cleanup.
class DesktopProjection {
  using Item = winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
  winrt::handle ready_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
  winrt::handle stop_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
  std::thread worker_;
  Item item_{nullptr};
  HRESULT result_ = E_FAIL;
  std::atomic<bool> valid_{false};
  std::atomic<HWND> wallpaperWindow_{nullptr};

  struct Layout {
    HWND host{}, background{};
    RECT bounds{};
    bool raisedAware = false;

    // A raised desktop can put Wallpaper Engine under a child WorkerW. This
    // child is a liveness hint, never a DWM thumbnail or WGC target itself.
    HWND RaisedPlayer() const noexcept {
      if (!raisedAware || !(GetWindowLongPtrW(host, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)) return nullptr;
      const auto icons = FindWindowExW(host, nullptr, L"SHELLDLL_DefView", nullptr);
      if (!icons) return nullptr;
      const auto player = [&](HWND window) {
        wchar_t name[96]{};
        RECT rect{}, overlap{};
        return GetClassNameW(window, name, ARRAYSIZE(name)) && !wcsncmp(name, L"WPEDesktop", 10) &&
            IsWindowVisible(window) && GetWindowRect(window, &rect) && IntersectRect(&overlap, &bounds, &rect);
      };
      for (auto w = GetWindow(icons, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (player(w)) return w;
        if (!lume::IsDesktopHost(w) || !IsWindowVisible(w)) continue;
        for (auto child = GetWindow(w, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
          if (player(child)) return child;
      }
      return nullptr;
    }

    // A plain Explorer wallpaper can legitimately stay idle. Check the
    // separate wallpaper host, including players started after the Dock.
    HWND WallpaperWindow() const noexcept {
      if (auto player = RaisedPlayer()) return player;
      if (!background) return nullptr;
      for (auto child = GetWindow(background, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        RECT rect{}, overlap{};
        if (IsWindowVisible(child) && GetWindowRect(child, &rect) &&
            IntersectRect(&overlap, &bounds, &rect)) return child;
      }
      return nullptr;
    }

    // The raised desktop has a single parent. On a split desktop, the first
    // full-size Explorer WorkerW behind the icon view holds the wallpaper,
    // regardless of which application paints it. Never sample the monitor.
    static Layout Resolve(HWND host, bool raisedAware) noexcept {
      Layout layout;
      layout.raisedAware = raisedAware;
      if (!lume::IsDesktopHost(host) || !IsWindowVisible(host) ||
          !GetWindowRect(host, &layout.bounds) || IsRectEmpty(&layout.bounds)) return {};
      layout.host = host;
      if (!FindWindowExW(host, nullptr, L"SHELLDLL_DefView", nullptr)) return layout;
      for (auto w = FindWindowExW(nullptr, host, L"WorkerW", nullptr); w;
           w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) {
        RECT area{};
        if (lume::IsDesktopHost(w) && IsWindowVisible(w) && GetWindowRect(w, &area) &&
            EqualRect(&area, &layout.bounds) && !FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr)) {
          layout.background = w;
          break;
        }
      }
      return layout;
    }
  };

  struct Surface {
    HWND window{};
    HTHUMBNAIL wallpaper{}, desktop{};
    ~Surface() {
      if (desktop) DwmUnregisterThumbnail(desktop);
      if (wallpaper) DwmUnregisterThumbnail(wallpaper);
      if (window) DestroyWindow(window);
    }

    HRESULT Initialize(const Layout& layout, Item& item) noexcept {
      const int width = layout.bounds.right - layout.bounds.left;
      const int height = layout.bounds.bottom - layout.bounds.top;
      const int x = GetSystemMetrics(SM_XVIRTUALSCREEN) - width - 1;
      const int y = GetSystemMetrics(SM_YVIRTUALSCREEN) - height - 1;
      constexpr DWORD style = WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
      window = CreateWindowExW(style, L"STATIC", L"", WS_POPUP, x, y, width, height,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
      RECT actual{};
      if (!window || !GetWindowRect(window, &actual) || actual.left != x || actual.top != y) return E_FAIL;
      const auto add = [&](HWND source, HTHUMBNAIL& layer) -> HRESULT {
        HRESULT result = DwmRegisterThumbnail(window, source, &layer);
        if (FAILED(result)) return result;
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE;
        props.rcDestination = {0, 0, width, height};
        // On 26100 the implicit source can be just one monitor or player.
        // Keep desktop-local pixel coordinates even if a wallpaper changes.
        if (layout.raisedAware) {
          props.dwFlags |= DWM_TNP_RECTSOURCE;
          props.rcSource = props.rcDestination;
        }
        props.fVisible = TRUE;
        return DwmUpdateThumbnailProperties(layer, &props);
      };
      if (layout.background) {
        const auto result = add(layout.background, wallpaper);
        if (FAILED(result)) return result;
      }
      auto result = add(layout.host, desktop);
      if (FAILED(result)) return result;
      if (!SetWindowPos(window, HWND_BOTTOM, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW)) return E_FAIL;
      // Only our own off-screen surface needs app-window eligibility while
      // creating the item. Never edit Explorer or any wallpaper application's HWND.
      try {
        auto api = winrt::get_activation_factory<Item, IGraphicsCaptureItemInterop>();
        SetWindowLongPtrW(window, GWL_EXSTYLE, style | WS_EX_APPWINDOW);
        result = api->CreateForWindow(window, winrt::guid_of<Item>(), winrt::put_abi(item));
        // On a cold start the new window may not be in DWM's scene yet.
        // Retry this private HWND once, only after a composition boundary.
        if (result == E_INVALIDARG && SUCCEEDED(DwmFlush()))
          result = api->CreateForWindow(window, winrt::guid_of<Item>(), winrt::put_abi(item));
        SetWindowLongPtrW(window, GWL_EXSTYLE, style);
        return result;
      } catch (...) { return winrt::to_hresult(); }
    }
  };

  // The creating thread must pump messages and destroy the HWND. It outlives
  // individual scenes; the registry's retirement worker joins it after WGC closes.
  void Run(HWND host, bool raisedAware) noexcept {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto layout = Layout::Resolve(host, raisedAware);
    if (!layout.host || WaitForSingleObject(stop_.get(), 0) == WAIT_OBJECT_0 || FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
      SetEvent(ready_.get());
      return;
    }
    {
      Surface surface;
      result_ = surface.Initialize(layout, item_);
      wallpaperWindow_ = layout.WallpaperWindow();
      valid_ = SUCCEEDED(result_);
      SetEvent(ready_.get());
      const HANDLE stop = stop_.get();
      auto checkAt = GetTickCount64() + 500;
      while (valid_) {
        const DWORD result = MsgWaitForMultipleObjectsEx(1, &stop, 500, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0 || result == WAIT_FAILED) break;
        MSG msg{};
        for (unsigned i = 0; i < 64 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
          if (msg.message == WM_QUIT) { valid_ = false; break; }
          DispatchMessageW(&msg);
        }
        if (GetTickCount64() < checkAt) continue;
        checkAt = GetTickCount64() + 500;
        const auto current = Layout::Resolve(host, raisedAware);
        if (!IsWindow(surface.window) || !current.host || layout.background != current.background ||
            !EqualRect(&layout.bounds, &current.bounds)) break;
        wallpaperWindow_ = current.WallpaperWindow();
      }
      valid_ = false;
    }
    RoUninitialize();
  }

public:
  HRESULT Open(HWND host, Item& item, bool raisedAware) noexcept {
    if (!ready_ || !stop_) return E_OUTOFMEMORY;
    try { worker_ = std::thread([this, host, raisedAware] { Run(host, raisedAware); }); }
    catch (...) { return E_FAIL; }
    if (WaitForSingleObject(ready_.get(), 200) != WAIT_OBJECT_0) {
      SetEvent(stop_.get());
      return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if (SUCCEEDED(result_)) item = std::move(item_);
    return result_;
  }
  bool Valid() const noexcept { return valid_.load(); }
  HWND WallpaperWindow() const noexcept { return wallpaperWindow_.load(); }
  ~DesktopProjection() {
    if (worker_.joinable()) {
      SetEvent(stop_.get());
      worker_.join();
    }
  }
};
