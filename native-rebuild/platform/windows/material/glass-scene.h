#pragma once

#include "desktop-window.h"
#include "../lume_window_ids.h"

// Window capture supplies pixels before glass composition, including the area
// beneath a stationary lens. Monitor capture of that area contains glass itself.
class GlassScene {
  using Capture = GlassCaptureRegistry::Capture;
  using Graphics = GlassCaptureRegistry::Graphics;
  struct Layer {
    std::shared_ptr<Capture> capture;
    std::shared_ptr<lume_glass::FrameNotifications::Subscription> subscription;
    ULONGLONG lastUsed = 0;
    ULONGLONG openedAt = 0;
    ULONGLONG revision = 0;
  };
  struct Source {
    HWND window;
    RECT bounds;
    bool needed;
    bool desktopHost;
    bool desktopIconView;
    bool nativeSurface;
    std::shared_ptr<GlassCaptureRegistry::SurfaceFeed> surface;
    // The redraw of `surface` this source was collected at. It has to be a
    // copy: the feed object is shared with the previous scene's sources, so
    // comparing through the pointer compares a number with itself, and a
    // glass kept what the one below it had drawn before (its shadow carries
    // the desktop behind it, e.g. icons that have since been hidden).
    ULONGLONG surfaceRevision = 0;
  };
  std::shared_ptr<Graphics> graphics;
  std::shared_ptr<lume_glass::WakeSignal> wake;
  ComPtr<ID3D11Texture2D> texture;
  ComPtr<ID3D11ShaderResourceView> view;
  ComPtr<ID3D11RenderTargetView> target;
  // Optional reduced-resolution copy of the composed scene, used as the
  // material's backdrop so a wide lens shows a softer field (see Render).
  ComPtr<ID3D11Texture2D> backdrop;
  ComPtr<ID3D11ShaderResourceView> backdropView;
  ComPtr<ID3D11RenderTargetView> backdropTarget;
  int backdropWidth = 0, backdropHeight = 0;
  int backdropScale = 1;
  ComPtr<ID3D11PixelShader> blit, clear;
  ComPtr<ID3D11BlendState> blend;
  std::unordered_map<HWND, std::unique_ptr<Layer>> layers;
  std::unordered_map<HWND, ULONGLONG> retryAfter;
  // Wakes this scene when a glass below it redraws.
  std::unordered_map<std::shared_ptr<GlassCaptureRegistry::SurfaceFeed>,
      std::shared_ptr<lume_glass::FrameNotifications::Subscription>> feedSubscriptions;
  int left = 0, top = 0, width = 1, height = 1;
  std::vector<Source> previousSources;
  RECT previousLens{};
  HWND directDesktop = nullptr;
  bool pendingScene = false;
  bool presentable = false;
  bool capturing = false;
  ULONGLONG missingSince = 0;
  struct WallpaperTile {
    RECT monitor;
    std::shared_ptr<lume_glass::WallpaperCache::Frame> frame;
    std::shared_ptr<lume_glass::WallpaperCache::Frame> outgoing;
    float progress = 1.f;
  };
  std::vector<WallpaperTile> wallpapers;
  ComPtr<ID3D11BlendState> wallpaperBlend;
  bool EnsureWallpaperBlend() {
    if (wallpaperBlend) return true;
    D3D11_BLEND_DESC desc{};
    auto& b = desc.RenderTarget[0];
    b.BlendEnable = TRUE;
    b.SrcBlend = D3D11_BLEND_BLEND_FACTOR;
    b.DestBlend = D3D11_BLEND_INV_BLEND_FACTOR;
    b.SrcBlendAlpha = D3D11_BLEND_ONE;
    b.DestBlendAlpha = D3D11_BLEND_ZERO;
    b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    return SUCCEEDED(graphics->device->CreateBlendState(&desc, wallpaperBlend.GetAddressOf()));
  }

  static bool Bounds(HWND hwnd, RECT* bounds) {
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, bounds, sizeof(*bounds))))
      return GetWindowRect(hwnd, bounds) != FALSE;
    return true;
  }

  static std::vector<RECT> Subtract(RECT source, const RECT& cut) {
    RECT overlap{};
    if (!IntersectRect(&overlap, &source, &cut)) return {source};
    std::vector<RECT> result;
    if (source.top < overlap.top) result.push_back({source.left, source.top, source.right, overlap.top});
    if (overlap.bottom < source.bottom) result.push_back({source.left, overlap.bottom, source.right, source.bottom});
    if (source.left < overlap.left) result.push_back({source.left, overlap.top, overlap.left, overlap.bottom});
    if (overlap.right < source.right) result.push_back({overlap.right, overlap.top, source.right, overlap.bottom});
    return result;
  }

  std::vector<Source> SourcesBelow(HWND owner, HWND surface, const RECT& lens, bool allowProjection) {
    std::vector<Source> sources;
    std::vector<HWND> lowerGlassOwners;
    const HWND desktopHost = FindDesktopHost();
    const HWND desktopIconView = FindDesktopIconView(desktopHost);
    // A projection already includes the wallpaper. Once direct WGC works,
    // keep the original Z walk, including any separate wallpaper windows.
    if (directDesktop != desktopHost) directDesktop = nullptr;
    const bool probeDesktop = allowProjection && desktopIconView && desktopHost != directDesktop;
    // Opening a nearby stream allocates full-window WGC buffers, even if none
    // of its pixels are sampled. Only capture the lens and its optical margin.
    std::vector<RECT> uncovered = {lens};
    for (HWND hwnd = GetWindow(owner, GW_HWNDNEXT); hwnd; hwnd = GetWindow(hwnd, GW_HWNDNEXT)) {
      const bool isDesktopHost = hwnd == desktopHost;
      // Add Explorer's desktop layers explicitly below. Their child view is
      // not part of the top-level Z-order walk, and treating the parent as a
      // normal opaque window can hide the icon layer from the lens.
      // On split desktops the wallpaper WorkerW or Progman behind the icon
      // host is not an opaque application. Both belong to the desktop layer.
      if (isDesktopHost || (probeDesktop && lume::IsDesktopHost(hwnd))) continue;
      if (hwnd == surface || !IsWindow(hwnd) || IsIconic(hwnd) ||
          (!IsWindowVisible(hwnd) && !isDesktopHost)) continue;
      const bool glassOwner = GetPropW(hwnd, lume::window_ids::GlassOwnerProp) != nullptr;
      const HWND surfaceOwner = reinterpret_cast<HWND>(GetPropW(hwnd, lume::window_ids::GlassSurfaceOwnerProp));
      // A surface is eligible only after its owner was seen below this lens.
      // This excludes our own surface and stale surfaces during Z-order changes.
      if (surfaceOwner && std::find(lowerGlassOwners.begin(), lowerGlassOwners.end(), surfaceOwner) == lowerGlassOwners.end()) continue;
      if (glassOwner) lowerGlassOwners.push_back(hwnd);
      const LONG extended = GetWindowLongW(hwnd, GWL_EXSTYLE);
      if (!isDesktopHost && !surfaceOwner && !glassOwner &&
          (extended & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) == (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) continue;
      if (extended & WS_EX_LAYERED) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) continue;
      }
      DWORD cloaked = 0;
      if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
      wchar_t name[128]{};
      GetClassNameW(hwnd, name, ARRAYSIZE(name));
      if (wcscmp(name, L"LumeNativeGlassSurfaceV3") == 0 && !surfaceOwner) continue;
      const bool nativeSurface = surfaceOwner != nullptr;
      const auto surface = nativeSurface ? g_glassCaptureRegistry.Surface(hwnd) : nullptr;
      // Native surfaces are composited from their shared output, not captured
      // through WGC. Until published, use the transparent owner temporarily.
      if (nativeSurface && (!surface || !surface->view)) continue;
      RECT bounds{}, overlap{};
      if (nativeSurface) bounds = surface->bounds;
      else if (!Bounds(hwnd, &bounds) || IsRectEmpty(&bounds)) continue;
      if (IsRectEmpty(&bounds)) continue;
      RECT coverage = bounds;
      if (surfaceOwner) {
        if (!Bounds(surfaceOwner, &coverage)) continue;
        InflateRect(&coverage, 34, 34);
      }
      bool visible = false;
      for (const auto& region : uncovered) {
        if (IntersectRect(&overlap, &region, &coverage)) { visible = true; break; }
      }
      if (!visible) continue;
      sources.push_back({hwnd, bounds, IntersectRect(&overlap, &coverage, &lens) != FALSE,
          false, false, nativeSurface, surface, surface ? surface->revision.load() : 0});
      // Preserve a border for rounded corners and shadows over lower windows.
      if (!glassOwner && !surfaceOwner && !(extended & WS_EX_LAYERED)) {
        RECT interior = bounds;
        InflateRect(&interior, -16, -16);
        if (!IsRectEmpty(&interior)) {
          std::vector<RECT> remaining;
          for (const auto& region : uncovered) {
            auto pieces = Subtract(region, interior);
            remaining.insert(remaining.end(), pieces.begin(), pieces.end());
          }
          uncovered = std::move(remaining);
        }
      }
      if (uncovered.empty()) break;
    }
    // Graphics Capture accepts the top-level Explorer host reliably. A direct
    // capture of SHELLDLL_DefView is not guaranteed to produce frames because
    // it is a child window, so use it as an icon-presence anchor while the
    // parent supplies the already-composed wallpaper + icon pixels.
    auto appendDesktopLayer = [&](HWND window, bool isHost, bool containsIcons) {
      if (!window || std::any_of(sources.begin(), sources.end(), [window](const Source& source) {
            return source.window == window;
          })) return;
      RECT bounds{};
      if (!Bounds(window, &bounds) || IsRectEmpty(&bounds)) {
        const HMONITOR monitor = MonitorFromRect(&lens, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {sizeof(MONITORINFO)};
        if (!monitor || !GetMonitorInfoW(monitor, &info)) bounds = lens;
        else bounds = info.rcMonitor;
      }
      RECT overlap{};
      if (IntersectRect(&overlap, &bounds, &lens))
        sources.push_back({window, bounds, true, isHost, containsIcons, false, nullptr, 0});
    };
    // A fully opaque app already covering the optical margin makes Explorer
    // irrelevant. Capturing it anyway keeps a static lens awake when wallpaper
    // animates (and needlessly allocates another full-desktop capture stream).
    if (!uncovered.empty()) appendDesktopLayer(desktopHost, true, desktopIconView != nullptr);
    return sources;
  }

  Layer* OpenLayer(HWND hwnd, bool allowProjection) {
    auto found = layers.find(hwnd);
    if (found != layers.end()) {
      if (allowProjection || !found->second->capture->liquidOnly) return found->second.get();
      layers.erase(found);
    }
    const auto now = GetTickCount64();
    if (retryAfter[hwnd] > now || !graphics) return nullptr;
    ULONGLONG nextRetry = 0;
    auto capture = g_glassCaptureRegistry.AcquireCapture(hwnd, graphics, &nextRetry, allowProjection);
    if (!capture || capture->failed) {
      if (capture) nextRetry = (std::max)(nextRetry, capture->retryAfter.load(std::memory_order_acquire));
      if (nextRetry <= now) nextRetry = now + 1000;
      retryAfter[hwnd] = nextRetry;
      return nullptr;
    }
    auto layer = std::make_unique<Layer>();
    layer->openedAt = GetTickCount64();
    layer->capture = std::move(capture);
    layer->subscription = layer->capture->notifications->Subscribe(wake);
    auto* result = layer.get();
    layers.emplace(hwnd, std::move(layer));
    retryAfter.erase(hwnd);
    return result;
  }

  bool UpdateLayer(Layer* layer) {
    if (!layer || !layer->capture || !graphics) return false;
    // Another scene may have dequeued the new frame. Each consumer must still
    // invalidate its own scene texture when it observes that revision.
    if (layer->revision != layer->capture->revision) ++captureFrames;
    layer->revision = layer->capture->revision;
    return !layer->capture->failed;
  }

public:
  unsigned sourceCount = 0, readyCount = 0, captureFrames = 0, deferredScenes = 0;
  unsigned desktopIconSources = 0, desktopIconReady = 0;
  ~GlassScene() {
    EndCapture();
    if (graphics) {
      g_glassCaptureRegistry.ReleaseGraphics();
      graphics.reset();
    }
  }

  void BeginCapture() {
    if (capturing) return;
    g_glassCaptureRegistry.BeginCapture(graphics);
    capturing = true;
    pendingScene = true;
  }

  void EndCapture() {
    if (!capturing) return;
    capturing = false;
    directDesktop = nullptr;
    layers.clear();
    feedSubscriptions.clear();
    previousSources.clear();
    retryAfter.clear();
    sourceCount = readyCount = desktopIconSources = desktopIconReady = 0;
    missingSince = 0;
    pendingScene = true;
    g_glassCaptureRegistry.EndCapture(graphics);
  }

  // Copy only this monitor before filtering. A raised desktop can include
  // Explorer icons in its composition; keep a coarse colour field there,
  // never a full-resolution copy of the icon list in the wallpaper cache.
  ComPtr<ID3D11ShaderResourceView> CopyStill(ID3D11Texture2D* source, const D3D11_BOX& crop, bool icons) {
    auto* device = graphics->device.Get();
    auto* context = graphics->context.Get();
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = crop.right - crop.left;
    desc.Height = crop.bottom - crop.top;
    desc.SampleDesc.Count = desc.ArraySize = desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const UINT limit = icons ? 256 : 1280;
    while ((std::max)(desc.Width, desc.Height) >> (desc.MipLevels - 1) > limit) ++desc.MipLevels;
    if (desc.MipLevels > 1) {
      desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
      desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    }
    ComPtr<ID3D11Texture2D> tile;
    ComPtr<ID3D11ShaderResourceView> view;
    winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, &tile));
    context->CopySubresourceRegion(tile.Get(), 0, 0, 0, 0, source, 0, &crop);
    winrt::check_hresult(device->CreateShaderResourceView(tile.Get(), nullptr, &view));
    if (desc.MipLevels == 1) return view;
    context->GenerateMips(view.Get());
    const UINT level = desc.MipLevels - 1;
    desc.Width = (std::max)(1u, desc.Width >> level);
    desc.Height = (std::max)(1u, desc.Height >> level);
    desc.MipLevels = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> still;
    winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, &still));
    context->CopySubresourceRegion(still.Get(), 0, 0, 0, 0, tile.Get(), level, nullptr);
    winrt::check_hresult(device->CreateShaderResourceView(still.Get(), nullptr, view.ReleaseAndGetAddressOf()));
    return view;
  }

  // A child player has no wallpaper file for IDesktopWallpaper to return.
  // Borrow the Explorer stream only until one monitor-local copy is made.
  // No monitor capture, app-window walk, permission prompt or frame listener
  // lives on the frosted pane. A failed acquisition uses the file path below.
  ComPtr<ID3D11ShaderResourceView> PlayerStill(const RECT& monitor, lume_glass::WallpaperLayer& layer,
                                              bool& pending) noexcept {
    layer = lume_glass::FindWallpaperLayer(FindDesktopHost(), monitor);
    if (!layer) return {};
    const auto icons = FindWindowExW(layer.host, nullptr, L"SHELLDLL_DefView", nullptr);
    const bool iconList = icons && IsWindowVisible(FindWindowExW(icons, nullptr, L"SysListView32", nullptr));
    try {
      CheckCaptureSupport();
      lume_glass::RequireMaterialCaptureAccess(true);
      auto& registry = g_glassCaptureRegistry;
      registry.BeginCapture(graphics);
      struct Release {
        const std::shared_ptr<Graphics>& graphics;
        HWND host;
        ~Release() { g_glassCaptureRegistry.EndCapture(graphics, host); }
      } release{graphics, layer.host};
      const auto capture = registry.AcquireCapture(layer.host, graphics, nullptr,
          lume_glass::WallpaperStillProjection(MaterialWindowsBuild()));
      if (!capture || capture->failed || !capture->explorerDesktopHost) return {};
      const auto notification = capture->notifications->Subscribe(wake);
      const auto deadline = GetTickCount64() + 350;
      do {
        registry.Update(capture, graphics);
        if (capture->failed) return {};
        {
          std::lock_guard lock(graphics->contextMutex);
          if (capture->view) {
            ComPtr<ID3D11Resource> resource;
            capture->view->GetResource(&resource);
            ComPtr<ID3D11Texture2D> source;
            if (FAILED(resource.As(&source))) return {};
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            if (desc.Width != UINT(layer.bounds.right - layer.bounds.left) ||
                desc.Height != UINT(layer.bounds.bottom - layer.bounds.top)) {
              pending = true;
              return {};
            }
            desc.Width = monitor.right - monitor.left;
            desc.Height = monitor.bottom - monitor.top;
            const UINT x = monitor.left - layer.bounds.left, y = monitor.top - layer.bounds.top;
            const D3D11_BOX crop{x, y, 0, x + desc.Width, y + desc.Height, 1};
            if (SampleTexturePixel(graphics->device.Get(), graphics->context.Get(), source.Get(),
                                   x + desc.Width / 2, y + desc.Height / 2) >> 24) {
              return CopyStill(source.Get(), crop, iconList);
            }
          }
        }
        lume::material::DispatchQueued(lume::window_ids::GlassRestackMessage);
        WaitForSingleObject(wake->Handle(), 16);
      } while (GetTickCount64() < deadline);
      pending = true;
    } catch (const lume_glass::CaptureCompatibilityFailure& error) {
      LogNative("WallpaperPlayerUnavailable", error.error);
    } catch (...) { LogNative("WallpaperPlayerUnavailable", winrt::to_hresult()); }
    return {};
  }

  // Decode and upload outside the shared immediate-context lock. Only the
  // region visible through the lens is copied into its normal mipmapped scene.
  void PrepareWallpaper(const std::vector<RECT>& monitors, RECT desktop, bool fadeLaunchpad, bool liquid,
                        bool external = false) {
    auto& cache = graphics->wallpapers;
    if (monitors.size() == wallpapers.size() &&
        std::equal(monitors.begin(), monitors.end(), wallpapers.begin(),
            [&](const RECT& monitor, const WallpaperTile& tile) {
              return cache.Current(tile.frame, monitor, desktop, external, FindDesktopHost);
            }))
      return;
    // Keep the previous leases until the new set is complete. The cache holds
    // weak references, so crossing a seam need not reload the common side.
    std::vector<WallpaperTile> next;
    for (const auto& monitor : monitors) {
      auto frame = cache.Acquire(graphics->device.Get(), monitor, desktop, external,
          [&](auto& layer, bool& pending) {
            auto still = PlayerStill(monitor, layer, pending);
            if (still) {
              const auto current = lume_glass::FindWallpaperLayer(FindDesktopHost(), monitor);
              if (layer.host != current.host || layer.player != current.player ||
                  !EqualRect(&layer.bounds, &current.bounds)) {
                pending = true;
                still.Reset();
              } else LogNative("WallpaperPlayerStill");
            }
            return still;
          });
      if (!frame) winrt::throw_hresult(E_FAIL);
      WallpaperTile tile{monitor, std::move(frame)};
      if (fadeLaunchpad && tile.frame->FadeProgress() < 1.f) {
        const auto previous = std::find_if(wallpapers.begin(), wallpapers.end(),
            [&](const auto& old) { return EqualRect(&old.monitor, &monitor); });
        if (previous != wallpapers.end() && EnsureWallpaperBlend())
          tile.outgoing = previous->frame == tile.frame ? previous->outgoing : previous->frame;
      }
      next.push_back(std::move(tile));
    }
    wallpapers.swap(next);
    pendingScene = true;
    LogNative(liquid ? "WallpaperLiquid" : "WallpaperFrost");
  }

  bool RenderWallpaper(const RECT& lens, ID3D11Device* device, ID3D11DeviceContext* context, bool animate) {
    // Use the existing presentation clock. The last tick also repaints at
    // exactly 100% and drops the previous lease before returning to idle.
    for (auto& tile : wallpapers) if (tile.outgoing) {
      tile.progress = animate ? tile.frame->FadeProgress() : 1.f;
      if (tile.progress >= 1.f) tile.outgoing.reset();
      pendingScene = true;
    }
    if (!pendingScene && texture && EqualRect(&lens, &previousLens)) return false;
    pendingScene = false;
    return Compose(lens, device, context);
  }

  bool Initialize(const std::shared_ptr<Graphics>& sharedGraphics, const std::shared_ptr<lume_glass::WakeSignal>& wakeSignal,
      int x, int y, int w, int h) {
    left = x; top = y; width = w; height = h;
    graphics = sharedGraphics;
    wake = wakeSignal;
    auto* device = graphics ? graphics->device.Get() : nullptr;
    auto* context = graphics ? graphics->context.Get() : nullptr;
    try {
      if (!device || !context) return false;
      namespace shaders = lume_material_bytecode;
      winrt::check_hresult(graphics->PixelProgram(Graphics::SceneBlit, shaders::sceneBlit, blit.GetAddressOf()));
      winrt::check_hresult(graphics->PixelProgram(Graphics::SceneClear, shaders::sceneClear, clear.GetAddressOf()));
      D3D11_BLEND_DESC blendDesc{};
      auto& b = blendDesc.RenderTarget[0];
      b.BlendEnable = TRUE; b.SrcBlend = b.SrcBlendAlpha = D3D11_BLEND_ONE;
      b.DestBlend = b.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
      b.BlendOp = b.BlendOpAlpha = D3D11_BLEND_OP_ADD;
      b.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
      winrt::check_hresult(device->CreateBlendState(&blendDesc, blend.GetAddressOf()));
      return true;
    } catch (const winrt::hresult_error& error) { LogNative("SceneInit", error.code()); return false; }
  }

  // A preview needs a new screen-space crop but is not proof of live pixels.
  enum class RenderResult { Unchanged, Preview, Live };

  template<class BindPipeline>
  RenderResult Render(HWND owner, HWND surface, const RECT& lens, ID3D11Device* device, ID3D11DeviceContext* context,
      std::unique_lock<lume::material::ContextMutex>& contextLock, BindPipeline&& bindPipeline,
      lume_glass::LiquidCapturePolicy policy) {
    const auto visible = SourcesBelow(owner, surface, lens, policy.allowDesktopProjection);
    const unsigned beforeFrames = captureFrames;
    bool changed = pendingScene || !texture || !EqualRect(&lens, &previousLens) || visible.size() != previousSources.size();
    if (!changed) {
      for (size_t i = 0; i < visible.size(); ++i) {
        if (visible[i].window != previousSources[i].window ||
            !EqualRect(&visible[i].bounds, &previousSources[i].bounds) ||
            visible[i].surface != previousSources[i].surface ||
            visible[i].surfaceRevision != previousSources[i].surfaceRevision) { changed = true; break; }
      }
    }
    for (auto it = feedSubscriptions.begin(); it != feedSubscriptions.end();) {
      if (std::none_of(visible.begin(), visible.end(), [&](const Source& source) { return source.surface == it->first; }))
        it = feedSubscriptions.erase(it);
      else ++it;
    }
    for (const auto& source : visible) {
      if (!source.surface || !wake) continue;
      auto& subscription = feedSubscriptions[source.surface];
      if (!subscription) subscription = source.surface->notifications->Subscribe(wake);
    }
    // WGC dequeue/Close/Recreate and first-session startup can enter the OS.
    // Keep these out of the shared immediate-context lock so a slow capture
    // does not stall every other material worker.
    context->ClearState();contextLock.unlock();
    try {
      for(const auto& source:visible) {
        if(source.nativeSurface)continue;
        if(auto* layer=OpenLayer(source.window, policy.allowDesktopProjection && source.desktopHost)) {
          layer->lastUsed=GetTickCount64();
          g_glassCaptureRegistry.Update(layer->capture,graphics);
        }
      }
    }catch(...){contextLock.lock();bindPipeline();throw;}
    contextLock.lock();bindPipeline();
    const unsigned beforeReady = readyCount;
    bool waitingForFirstFrame = false;
    bool needsDesktop = false, desktopReady = false;
    sourceCount = readyCount = desktopIconSources = desktopIconReady = 0;
    for (const auto& source : visible) {
      if (source.needed) ++sourceCount;
      if (source.needed && source.desktopHost) needsDesktop = true;
      if (source.desktopIconView) ++desktopIconSources;
      if (source.nativeSurface) {
        if (source.needed && source.surface && source.surface->view) {
          ++readyCount;
        }
        continue;
      }
      const auto found=layers.find(source.window);
      auto* layer=found==layers.end()?nullptr:found->second.get();
      if (!layer) continue;
      layer->lastUsed = GetTickCount64();
      if (!UpdateLayer(layer)) { layers.erase(source.window); continue; }
      if (source.needed && layer->capture && layer->capture->view) {
        ++readyCount;
        if (source.desktopHost) {
          desktopReady = true;
          if (policy.allowDesktopProjection) directDesktop = layer->capture->liquidOnly ? nullptr : source.window;
        }
        if (source.desktopIconView) ++desktopIconReady;
      }
      else if (source.needed && GetTickCount64() - layer->openedAt < 250) waitingForFirstFrame = true;
    }
    for (auto it = layers.begin(); it != layers.end();) {
      if (!IsWindow(it->first) || GetTickCount64() - it->second->lastUsed > 500) it = layers.erase(it);
      else ++it;
    }
    for (auto it = retryAfter.begin(); it != retryAfter.end();) {
      if (!IsWindow(it->first)) it = retryAfter.erase(it);
      else ++it;
    }
    // Retirement only enqueues the unused captures. The cleanup worker closes
    // them and flushes/trims after their COM resources have actually released.
    g_glassCaptureRegistry.Prune();
    // A successful StartCapture is not proof of pixels. Give slow sources
    // time to start, but don't leave an empty lens or a missing desktop layer
    // behind transparent foreground windows. Static retained frames are valid.
    if (!readyCount || (needsDesktop && !desktopReady)) {
      const auto now = GetTickCount64();
      if (!missingSince) missingSince = now;
      if (now - missingSince >= lume_glass::MissingFrameTimeout(policy.fastStartupPreview, presentable))
        throw lume_glass::CaptureCompatibilityFailure{HRESULT_FROM_WIN32(ERROR_TIMEOUT)};
      waitingForFirstFrame = true;
    } else missingSince = 0;
    // A new WGC session has no pixels until its first asynchronous frame.
    // Keep the committed scene intact during that handoff; clearing it or
    // hiding the surface makes the entire material flash at contact. A broken
    // source must not indefinitely freeze otherwise healthy background feeds.
    if (waitingForFirstFrame) {
      pendingScene = true;
      ++deferredScenes;
      // At rest the retained image is valid. Once the lens moves, translating
      // it with PresentationBounds would drag the old patch of desktop along.
      // Use only layers at the new location over the current wallpaper crop.
      if (policy.fastStartupPreview && presentable && !EqualRect(&lens, &previousLens)) {
        previousSources = visible;
        return RenderResult::Preview;
      }
      return RenderResult::Unchanged;
    }
    pendingScene = false;
    if (!changed && captureFrames == beforeFrames && readyCount == beforeReady) return RenderResult::Unchanged;
    previousSources = visible;
    wallpapers.clear();
    Compose(lens, device, context);
    return RenderResult::Live;
  }

private:
  bool Compose(const RECT& lens, ID3D11Device* device, ID3D11DeviceContext* context) {
    previousLens = lens;
    left = lens.left; top = lens.top;
    const int nextWidth = ((lens.right - lens.left + 63) / 64) * 64;
    const int nextHeight = ((lens.bottom - lens.top + 63) / 64) * 64;
    if (!texture || nextWidth != width || nextHeight != height) {
      view.Reset(); target.Reset(); texture.Reset();
      backdrop.Reset(); backdropView.Reset(); backdropTarget.Reset();
      backdropWidth = backdropHeight = 0;
      width = nextWidth; height = nextHeight;
      D3D11_TEXTURE2D_DESC desc{};
      // Mipmapped: a wide frost (the Dock's) reads a downsampled level, so fine
      // wallpaper detail averages out instead of aliasing into grain. All other
      // consumers sample level 0 explicitly.
      desc.Width = width; desc.Height = height; desc.ArraySize = 1; desc.MipLevels = 0;
      desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
      winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()));
      winrt::check_hresult(device->CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf()));
      winrt::check_hresult(device->CreateRenderTargetView(texture.Get(), nullptr, target.GetAddressOf()));
    }
    // The scene needs only the sampled region, not a virtual-desktop-sized
    // allocation for every widget. Source viewports retain screen coordinates.
    context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    RECT scissor = {(std::max)(0L, lens.left - left), (std::max)(0L, lens.top - top),
        (std::min)(static_cast<LONG>(width), lens.right - left), (std::min)(static_cast<LONG>(height), lens.bottom - top)};
    context->RSSetScissorRects(1, &scissor);
    D3D11_VIEWPORT full = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    context->RSSetViewports(1, &full);
    context->PSSetShader(clear.Get(), nullptr, 0);
    context->Draw(3, 0);
    context->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
    context->PSSetShader(blit.Get(), nullptr, 0);
    const auto drawSource = [&](const RECT& rect, ID3D11ShaderResourceView* source) {
      D3D11_VIEWPORT viewport = {static_cast<float>(rect.left - left), static_cast<float>(rect.top - top),
          static_cast<float>(rect.right - rect.left), static_cast<float>(rect.bottom - rect.top), 0, 1};
      context->RSSetViewports(1, &viewport);
      context->PSSetShaderResources(0, 1, &source);
      context->Draw(3, 0);
      ID3D11ShaderResourceView* empty = nullptr;
      context->PSSetShaderResources(0, 1, &empty);
    };
    for (const auto& tile : wallpapers) {
      if (tile.outgoing) {
        // Blend only the two wallpaper textures, before the blur and before
        // rendering the launchpad controls. Never fade the icon layer.
        drawSource(tile.monitor, tile.outgoing->view.Get());
        const float factor[4] = {tile.progress, tile.progress, tile.progress, tile.progress};
        context->OMSetBlendState(wallpaperBlend.Get(), factor, 0xffffffff);
      }
      drawSource(tile.monitor, tile.frame->view.Get());
      if (tile.outgoing) context->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
    }
    for (auto it = previousSources.rbegin(); it != previousSources.rend(); ++it) {
      auto found = layers.find(it->window);
      if (!it->needed) continue;
      if (it->nativeSurface) {
        if (!it->surface || !it->surface->view) continue;
        drawSource(it->bounds, it->surface->view.Get());
        continue;
      }
      if (found == layers.end() || !found->second->capture || !found->second->capture->view) continue;
      drawSource(it->bounds, found->second->capture->view.Get());
    }
    // A launchpad-sized lens covers several desktop icons at once. The material
    // kernel is only 9 taps wide, so sampling the full-resolution scene leaves a
    // faint icon/window grid in the frost. Downsampling the backdrop first
    // widens the effective blur by the same factor (and costs less memory).
    if (backdropScale > 1 && view && (backdropWidth != width / backdropScale ||
        backdropHeight != height / backdropScale || !backdropView)) {
      backdrop.Reset(); backdropView.Reset(); backdropTarget.Reset();
      backdropWidth = (std::max)(1, width / backdropScale);
      backdropHeight = (std::max)(1, height / backdropScale);
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = backdropWidth; desc.Height = backdropHeight;
      desc.ArraySize = desc.MipLevels = 1;
      desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
      if (FAILED(device->CreateTexture2D(&desc, nullptr, backdrop.GetAddressOf())) ||
          FAILED(device->CreateShaderResourceView(backdrop.Get(), nullptr, backdropView.GetAddressOf())) ||
          FAILED(device->CreateRenderTargetView(backdrop.Get(), nullptr, backdropTarget.GetAddressOf()))) {
        backdrop.Reset(); backdropView.Reset(); backdropTarget.Reset();
        backdropWidth = backdropHeight = 0;
      }
    }
    if (backdropView) {
      context->OMSetRenderTargets(1, backdropTarget.GetAddressOf(), nullptr);
      context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
      RECT all = {0, 0, backdropWidth, backdropHeight};
      context->RSSetScissorRects(1, &all);
      D3D11_VIEWPORT down = {0, 0, static_cast<float>(backdropWidth),
          static_cast<float>(backdropHeight), 0, 1};
      context->RSSetViewports(1, &down);
      context->PSSetShader(blit.Get(), nullptr, 0);
      context->PSSetShaderResources(0, 1, view.GetAddressOf());
      context->Draw(3, 0);
      ID3D11ShaderResourceView* empty = nullptr;
      context->PSSetShaderResources(0, 1, &empty);
    }
    context->OMSetRenderTargets(0, nullptr, nullptr);
    if (view) context->GenerateMips(view.Get());
    context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    presentable = !wallpapers.empty() || readyCount > 0;
    return true;
  }

public:
  static bool HasDesktopView(HWND hwnd) {
    return hwnd && FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
  }

  static HWND FindDesktopIconView(HWND host) {
    if (!host) return nullptr;
    HWND view = FindWindowExW(host, nullptr, L"SHELLDLL_DefView", nullptr);
    if (view) return view;
    HWND result = nullptr;
    EnumChildWindows(host, [](HWND hwnd, LPARAM data) -> BOOL {
      wchar_t name[64]{};
      GetClassNameW(hwnd, name, ARRAYSIZE(name));
      if (wcscmp(name, L"SHELLDLL_DefView") == 0) {
        *reinterpret_cast<HWND*>(data) = hwnd;
        return FALSE;
      }
      return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    return result;
  }

  // Explorer can host the desktop icon list in Progman or in a WorkerW
  // sibling. The host is sometimes hidden from the normal visible-window
  // walk, so keep an explicit lookup instead of relying on its Z-order.
  static HWND FindDesktopHost() {
    // GetShellWindow is more reliable than FindWindowW while Explorer is
    // rebuilding the desktop (and also works with alternate shell layouts).
    const HWND shell = GetShellWindow();
    const HWND progman = shell && lume::IsDesktopHost(shell) ? shell : FindWindowW(L"Progman", nullptr);
    if (progman && lume::IsDesktopHost(progman) && HasDesktopView(progman)) return progman;
    HWND result = nullptr;
    EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
      auto* found = reinterpret_cast<HWND*>(data);
      if (lume::IsDesktopHost(hwnd) && HasDesktopView(hwnd)) {
        *found = hwnd;
        return FALSE;
      }
      return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    if (result) return result;
    return progman && lume::IsDesktopHost(progman) ? progman : nullptr;
  }

  RECT Bounds() const { return {left, top, left + width, top + height}; }
  RECT PresentationBounds(const RECT& lens) const {
    if (!pendingScene || !texture || IsRectEmpty(&previousLens)) return Bounds();
    // The retained scene follows the lens until capture catches up. Its old
    // screen-space clip would otherwise cut holes during a fast move/resize.
    const double scaleX = static_cast<double>(lens.right - lens.left) / (previousLens.right - previousLens.left);
    const double scaleY = static_cast<double>(lens.bottom - lens.top) / (previousLens.bottom - previousLens.top);
    return {lens.left, lens.top, lens.left + static_cast<LONG>(std::ceil(width * scaleX)),
        lens.top + static_cast<LONG>(std::ceil(height * scaleY))};
  }
  bool Presentable() const { return presentable; }
  unsigned Pixels() const { return texture ? width * height : 0; }
  ID3D11ShaderResourceView* View() const { return backdropView ? backdropView.Get() : view.Get(); }
  // 1 keeps the full-resolution scene; larger values blur the backdrop by the
  // same factor without growing the material kernel.
  void SetBackdropScale(int scale) {
    const int next = std::clamp(scale, 1, 8);
    if (next == backdropScale) return;
    backdropScale = next;
    pendingScene = true;
    if (next <= 1) {
      backdrop.Reset(); backdropView.Reset(); backdropTarget.Reset();
      backdropWidth = backdropHeight = 0;
    }
  }
  uint32_t Sample(ID3D11Device* device, ID3D11DeviceContext* context, int x, int y) {
    x -= left; y -= top;
    if (x < 0 || y < 0 || x >= width || y >= height) return 0;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = desc.ArraySize = desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> sample;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, sample.GetAddressOf()))) return 0;
    D3D11_BOX region = {static_cast<UINT>(x), static_cast<UINT>(y), 0,
        static_cast<UINT>(x + 1), static_cast<UINT>(y + 1), 1};
    context->CopySubresourceRegion(sample.Get(), 0, 0, 0, 0, texture.Get(), 0, &region);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(sample.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return 0;
    uint32_t color = *static_cast<uint32_t*>(mapped.pData);
    context->Unmap(sample.Get(), 0);
    return color;
  }
};
