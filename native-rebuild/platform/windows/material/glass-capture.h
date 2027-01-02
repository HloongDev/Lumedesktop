#pragma once
#include "capture_access.h"
#include "capture_retry_policy.h"
#include "desktop_projection.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <windows.h>
#include <memory>
#include <atomic>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <algorithm>
#include <utility>
#include <vector>

// Process-wide graphics and Windows Graphics Capture ownership.  Each glass
// scene keeps its own composition target and scene texture, while capture
// sessions and their shader-readable frames are shared by HWND.
bool InitializeCaptureCleanupApartment() noexcept;
class GlassCaptureRegistry {
public:
  using ShaderViewPtr = Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>;
  using Item = winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
  using Pool = winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
  using Session = winrt::Windows::Graphics::Capture::GraphicsCaptureSession;
  using Frame = winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
  using WinDevice = winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;

  struct Graphics {
    std::uint64_t identity = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    lume_glass::WallpaperCache wallpapers;
    WinDevice winDevice{nullptr};
    std::once_flag captureDevice;
    unsigned captureUsers = 0; // Protected by the registry mutex.
    // A still-image player can have a visible HWND but supply just one
    // frame. Allow one speculative restart per wallpaper until the new
    // stream proves it's delivering more than its initial buffers.
    std::atomic<HWND> stalledWallpaper{nullptr};
    lume::material::ContextMutex contextMutex;
    // Programs are identical for every glass on this device. One compiled copy
    // each: the display driver keeps several megabytes per shader object.
    enum Program { Liquid, Frosted, Studio, Content, SceneBlit, SceneClear, ProgramCount };
    template<size_t N> HRESULT VertexProgram(const BYTE (&code)[N], ID3D11VertexShader** out) {
      std::lock_guard<std::mutex> lock(programMutex_);
      if (!vertexProgram_) {
        const HRESULT result = device->CreateVertexShader(code, N, nullptr, vertexProgram_.GetAddressOf());
        if (FAILED(result)) return result;
      }
      return vertexProgram_.CopyTo(out);
    }
    template<size_t N> HRESULT PixelProgram(Program program, const BYTE (&code)[N], ID3D11PixelShader** out) {
      std::lock_guard<std::mutex> lock(programMutex_);
      auto& shader = pixelPrograms_[program];
      if (!shader) {
        const HRESULT result = device->CreatePixelShader(code, N, nullptr, shader.GetAddressOf());
        if (FAILED(result)) return result;
      }
      return shader.CopyTo(out);
    }
   private:
    std::mutex programMutex_;
    ComPtr<ID3D11VertexShader> vertexProgram_;
    ComPtr<ID3D11PixelShader> pixelPrograms_[ProgramCount];
  };

  struct Capture {
    HWND hwnd = nullptr;
    DWORD processId = 0;
    std::uint64_t graphicsDeviceIdentity = 0;
    bool explorerDesktopHost = false;
    // Set before publication. A successful direct CreateForWindow makes this
    // stream shareable with every mode; a projection stays liquid-only.
    std::atomic<bool> liquidOnly{false};
    std::atomic<bool> unsupportedDesktop{false};
    std::unique_ptr<DesktopProjection> projection;
    lume_glass::ProjectionFrameWatch projectionFrames; // operationMutex
    char targetClass[96]{};
    // The cleanup queue may outlive every glass using this graphics device.
    std::shared_ptr<Graphics> graphics;
    Item item{nullptr};
    Pool pool{nullptr};
    Session session{nullptr};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    Frame retainedFrame{nullptr};
    winrt::Windows::Graphics::SizeInt32 size{};
    std::atomic<ULONGLONG> lastUsed{0};
    std::atomic<ULONGLONG> retryAfter{0};
    std::atomic<bool> retryPending{false};
    uint64_t revision = 0;
    std::atomic<bool> failed{false};
    // WGC is serialized per HWND. Other consumers keep its last published
    // texture instead of waiting for an OS call on another glass worker.
    std::mutex operationMutex;
    std::shared_ptr<lume_glass::FrameNotifications> notifications = std::make_shared<lume_glass::FrameNotifications>();
    winrt::event_token frameArrived{};

    HRESULT Close() noexcept {
      // Drop our view of the retained frame before closing it and its pool;
      // a pool closed while a view still references one of its buffers
      // orphans that buffer in the capture service (one frame per stream).
      view.Reset();
      texture.Reset();
      HRESULT result=S_OK;
      try { if (pool && frameArrived.value) pool.FrameArrived(frameArrived); } catch (...) {result=winrt::to_hresult();}
      try { if (retainedFrame) retainedFrame.Close(); } catch (...) {result=winrt::to_hresult();}
      try { if (session) session.Close(); } catch (...) {result=winrt::to_hresult();}
      try { if (pool) pool.Close(); } catch (...) {result=winrt::to_hresult();}
      return result;
    }
  };

  // Publish native output directly to lower-to-upper scene composition. This
  // avoids capturing glass as its own input without hiding it in screenshots.
  struct SurfaceFeed {
    HWND surface = nullptr;
    HWND owner = nullptr;
    RECT bounds{};
    ShaderViewPtr view;
    // Counts the owner's redraws. The texture behind `view` is redrawn in
    // place, so this is the only sign that the picture changed; a glass above
    // remembers the value it composed and is woken through `notifications`.
    std::atomic<ULONGLONG> revision{0};
    std::shared_ptr<lume_glass::FrameNotifications> notifications = std::make_shared<lume_glass::FrameNotifications>();
  };

private:
  static bool PinModule() noexcept {
    HMODULE module=nullptr;
    // Deliberately pin the material DLL, never the host EXE. A blocked cleanup
    // can otherwise resume into unloaded code after the final glass detaches.
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&PinModule),&module))return false;
    const auto* image=reinterpret_cast<const unsigned char*>(module);
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(image+dos->e_lfanew);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||nt->Signature!=IMAGE_NT_SIGNATURE||
       !(nt->FileHeader.Characteristics&IMAGE_FILE_DLL))return false;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&PinModule),&module)!=FALSE;
  }
  static lume_glass::CaptureRetirementQueue& Retirement() {
    // Neither this queue nor the registry is destroyed from DLL_PROCESS_DETACH:
    // Windows may already have terminated a worker while it held a lock.
    static auto* queue=new lume_glass::CaptureRetirementQueue(&PinModule,&InitializeCaptureCleanupApartment);
    return *queue;
  }
  static void DestroyCapture(void* value) noexcept {
    auto* capture=static_cast<Capture*>(value);
    char detail[256]{};
    std::snprintf(detail,sizeof(detail),"target=%p class=%s",static_cast<void*>(capture->hwnd),capture->targetClass);
    lume::platform::windows::material_diagnostics::Write("CaptureCloseBegin",S_OK,detail);
    const auto started=GetTickCount64();
    auto graphics=capture->graphics;
    const auto result=capture->Close();
    delete capture; // Include COM member Release and the graphics lease in this interval.
    if(graphics){
      // Prune now returns before Close, so its former render-side Flush/Trim
      // cannot release these textures yet. Do it after their real COM release,
      // without holding this lock across any WGC lifecycle call.
      {
        std::lock_guard lock(graphics->contextMutex);
        graphics->context->Flush();
        ComPtr<IDXGIDevice3> trim;
        if(SUCCEEDED(graphics->device.As(&trim)))trim->Trim();
      }
      graphics.reset();
    }
    char finished[320]{};
    std::snprintf(finished,sizeof(finished),"%s elapsedMs=%llu",detail,
        static_cast<unsigned long long>(GetTickCount64()-started));
    lume::platform::windows::material_diagnostics::Write("CaptureCloseEnd",result,finished);
  }
  mutable std::mutex mutex_;
  std::shared_ptr<Graphics> graphics_;
  unsigned users_ = 0;
  std::uint64_t nextGraphicsIdentity_ = 1;
  std::unordered_map<HWND, std::shared_ptr<Capture>> captures_;
  std::unordered_map<HWND, std::shared_ptr<SurfaceFeed>> surfaces_;
  capture_retry::CaptureRetryPolicy retryPolicy_;

  static capture_retry::CaptureRetryIdentity RetryIdentity(HWND hwnd, DWORD processId,
      std::uint64_t graphicsDeviceIdentity) noexcept {
    return {reinterpret_cast<std::uintptr_t>(hwnd), processId, graphicsDeviceIdentity};
  }

  static bool IsExplorerDesktopHost(HWND hwnd, DWORD processId) noexcept {
    wchar_t className[96]{};
    if (!GetClassNameW(hwnd, className, ARRAYSIZE(className))) return false;
    if (wcscmp(className, L"Progman") != 0 && wcscmp(className, L"WorkerW") != 0) return false;
    const HWND shell = GetShellWindow();
    DWORD shellProcessId = 0;
    return shell && GetWindowThreadProcessId(shell, &shellProcessId) &&
        shellProcessId != 0 && processId == shellProcessId;
  }

  ULONGLONG MarkFailed(const std::shared_ptr<Capture>& capture, std::string_view stage,
      HRESULT error) noexcept {
    const auto now = GetTickCount64();
    // Let a lost projection reconnect inside the retained-scene grace
    // period. Startup/permission failures still use their normal backoff.
    auto retryAt = now + (stage == "DesktopLayoutChanged" || stage == "DesktopStreamStalled" ? 250 : 1000);
    capture->retryAfter.store(retryAt, std::memory_order_relaxed);
    capture->failed.store(true, std::memory_order_release);
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto found = captures_.find(capture->hwnd);
      DWORD processId = 0;
      GetWindowThreadProcessId(capture->hwnd, &processId);
      if (found != captures_.end() && found->second.get() != capture.get()) {
        // A stale scene must not reset retry state belonging to a replacement
        // capture for the same HWND.
      } else if (found != captures_.end() && processId == capture->processId && graphics_ &&
          graphics_->identity == capture->graphicsDeviceIdentity) {
        const auto identity = RetryIdentity(capture->hwnd, processId, capture->graphicsDeviceIdentity);
        retryPolicy_.ForgetOtherIdentities(identity);
        if (capture_retry::ShouldBackoffDesktopCapture(
                capture->explorerDesktopHost, stage, static_cast<std::int32_t>(error)))
          retryAt = retryPolicy_.RecordFailure(identity, now);
        else
          retryPolicy_.ForgetIdentity(identity);
      } else if (found == captures_.end() || processId != capture->processId ||
          !graphics_ || graphics_->identity != capture->graphicsDeviceIdentity) {
        // A destroyed/reused HWND or replaced D3D device must not inherit a
        // failure from a capture that no longer belongs to the live source.
        retryPolicy_.ForgetIdentity(RetryIdentity(
            capture->hwnd, capture->processId, capture->graphicsDeviceIdentity));
      }
    } catch (...) {
      // Keep capture startup resilient if bookkeeping allocation fails.
      retryAt = now + 1000;
    }
    capture->retryAfter.store(retryAt, std::memory_order_release);
    return retryAt;
  }

  void MarkRecovered(const std::shared_ptr<Capture>& capture) noexcept {
    if (!capture || !capture->retryPending.exchange(false, std::memory_order_acq_rel)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = captures_.find(capture->hwnd);
    DWORD processId = 0;
    GetWindowThreadProcessId(capture->hwnd, &processId);
    if (found != captures_.end() && found->second.get() == capture.get() &&
        processId == capture->processId && graphics_ &&
        graphics_->identity == capture->graphicsDeviceIdentity) {
      retryPolicy_.RecordSuccess(RetryIdentity(capture->hwnd, processId, capture->graphicsDeviceIdentity));
    }
  }

public:
  static bool PinLifetime() noexcept {return PinModule();}
  std::shared_ptr<Graphics> AcquireGraphics(IDXGIAdapter* adapter) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Retire a removed device even while other workers are unwinding their own
    // scenes. Those scenes hold shared_ptr leases; the next generation must not
    // inherit their failed HWND capture textures.
    if (graphics_ && FAILED(graphics_->device->GetDeviceRemovedReason())) {
      captures_.clear();
      surfaces_.clear();
      retryPolicy_.RemoveIf([](const auto&) { return true; });
      graphics_.reset();
    }
    if (!graphics_) {
      auto graphics = std::make_shared<Graphics>();
      const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
      D3D_FEATURE_LEVEL selected = {};
      winrt::check_hresult(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
          D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
          graphics->device.GetAddressOf(), &selected, graphics->context.GetAddressOf()));
      graphics->identity = nextGraphicsIdentity_++;
      graphics_ = std::move(graphics);
    }
    ++users_;
    return graphics_;
  }

  void BeginCapture(const std::shared_ptr<Graphics>& graphics) {
    // Static wallpaper files don't need a WinRT bridge.
    std::call_once(graphics->captureDevice, [&] {
      ComPtr<IDXGIDevice> dxgi;
      winrt::check_hresult(graphics->device.As(&dxgi));
      winrt::com_ptr<IInspectable> inspectable;
      winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
      graphics->winDevice = inspectable.as<WinDevice>();
    });
    std::lock_guard<std::mutex> lock(mutex_);
    ++graphics->captureUsers;
  }

  void EndCapture(const std::shared_ptr<Graphics>& graphics, HWND snapshot = nullptr) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (--graphics->captureUsers == 0 && graphics == graphics_) {
      captures_.clear();
      retryPolicy_.RemoveIf([](const auto&) { return true; });
    } else if (snapshot && graphics == graphics_) {
      // Don't leave a snapshot-only stream running while an unrelated liquid
      // lens is open. Active liquid consumers have their own strong leases.
      const auto it = captures_.find(snapshot);
      if (it != captures_.end() && it->second.use_count() == 1) captures_.erase(it);
    }
  }

  void ReleaseGraphics() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (users_ > 0) --users_;
    if (users_ == 0) {
      captures_.clear();
      surfaces_.clear();
      retryPolicy_.RemoveIf([](const auto&) { return true; });
      graphics_.reset();
    }
  }

  void RegisterSurface(HWND surface, HWND owner) {
    if (!surface) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto& feed = surfaces_[surface];
    if (!feed) feed = std::make_shared<SurfaceFeed>();
    feed->surface = surface;
    feed->owner = owner;
  }

  void PublishSurface(HWND surface, const RECT& bounds, ID3D11ShaderResourceView* view) {
    if (!surface || !view) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto& feed = surfaces_[surface];
    if (!feed) feed = std::make_shared<SurfaceFeed>();
    feed->surface = surface;
    feed->bounds = bounds;
    feed->view = view;
    ++feed->revision;
    feed->notifications->Notify();
  }

  void UnregisterSurface(HWND surface) {
    if (!surface) return;
    std::lock_guard<std::mutex> lock(mutex_);
    surfaces_.erase(surface);
  }

  std::shared_ptr<SurfaceFeed> Surface(HWND surface) const {
    if (!surface) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = surfaces_.find(surface);
    return found == surfaces_.end() ? nullptr : found->second;
  }

  std::shared_ptr<Capture> AcquireCapture(HWND hwnd, const std::shared_ptr<Graphics>& graphics,
      ULONGLONG* retryAt, bool allowProjection) {
    // Cached sessions also need permission: Windows can revoke access while
    // their frames are retained for reuse by another material scene.
    lume_glass::RequireMaterialCaptureAccess();
    DWORD processId = 0;
    if (!hwnd || !IsWindow(hwnd) || !GetWindowThreadProcessId(hwnd, &processId) ||
        processId == 0 || !graphics) {
      if (hwnd) {
        std::lock_guard<std::mutex> lock(mutex_);
        retryPolicy_.ForgetWindow(reinterpret_cast<std::uintptr_t>(hwnd));
      }
      return nullptr;
    }
    const auto identity = RetryIdentity(hwnd, processId, graphics->identity);
    std::unique_lock<std::mutex> lock(mutex_);
    if (!graphics_ || graphics_.get() != graphics.get()) return nullptr;
    retryPolicy_.ForgetOtherIdentities(identity);
    const auto now = GetTickCount64();
    // A legacy request may have just learned this HWND is unsupported. It has
    // not tried the compatible route, so don't inherit its cooldown.
    if (allowProjection) {
      const auto previous = captures_.find(hwnd);
      if (previous != captures_.end() && previous->second->failed &&
          previous->second->unsupportedDesktop && !previous->second->liquidOnly) {
        retryPolicy_.ForgetIdentity(identity);
        captures_.erase(previous);
      }
    }
    ULONGLONG policyRetryAt = 0;
    if (retryPolicy_.IsCoolingDown(identity, now, &policyRetryAt)) {
      if (retryAt) *retryAt = policyRetryAt;
      return nullptr;
    }
    auto found = captures_.find(hwnd);
    if (found != captures_.end()) {
      const auto& existing = found->second;
      if (existing->processId != processId || existing->graphicsDeviceIdentity != graphics->identity) {
        captures_.erase(found);
      } else if (!existing->failed) {
        // Do not lend a compatibility stream to a legacy material.
        if (existing->liquidOnly && !allowProjection) return nullptr;
        return existing;
      } else if (existing->retryAfter > now) {
        if (retryAt) *retryAt = existing->retryAfter.load(std::memory_order_acquire);
        return nullptr;
      } else if (existing.use_count() > 1 && !(allowProjection && existing->liquidOnly)) {
        // Other scenes may still be releasing this failed lease. Let them
        // retire it before opening another WGC session for the same identity.
        if (retryAt) *retryAt = now + 100;
        return nullptr;
      } else {
        // A covered widget can hold a failed projection indefinitely without
        // polling it. Replace the registry entry after cooldown; its last
        // consumer will release the old lease through the retirement queue.
        captures_.erase(found);
      }
    }
    auto& retirement=Retirement();
    const auto slot=retirement.Reserve(graphics.get());
    if(slot==lume_glass::CaptureRetirementQueue::Invalid){
      const auto stats=retirement.Inspect();char detail[192]{};
      std::snprintf(detail,sizeof(detail),"total=%u active=%u pending=%u cleaning=%u limit=%u",
          stats.total,stats.active,stats.pending,stats.cleaning,lume_glass::CaptureRetirementQueue::Capacity);
      lume::platform::windows::material_diagnostics::Write(stats.ready?"CaptureRetirementLimit":"CaptureCleanupUnavailable",
          HRESULT_FROM_WIN32(ERROR_BUSY),detail);
      return nullptr;
    }
    Capture* allocated=nullptr;
    try {allocated=new Capture;}catch(...){retirement.Abandon(slot);throw;}
    std::shared_ptr<Capture> capture(allocated,[slot](Capture* value){Retirement().Retire(slot,value,&DestroyCapture);});
    std::unique_lock<std::mutex> operation(capture->operationMutex);
    capture->hwnd = hwnd;
    capture->processId = processId;
    capture->graphicsDeviceIdentity = graphics->identity;
    capture->explorerDesktopHost = IsExplorerDesktopHost(hwnd, processId);
    capture->liquidOnly = allowProjection && capture->explorerDesktopHost;
    capture->retryPending.store(retryPolicy_.FailureCount(identity) != 0, std::memory_order_relaxed);
    capture->graphics=graphics;
    wchar_t targetClass[96]{};GetClassNameW(hwnd,targetClass,96);
    for(unsigned i=0;i<95&&targetClass[i];++i)capture->targetClass[i]=
        targetClass[i]>=32&&targetClass[i]<127?static_cast<char>(targetClass[i]):'?';
    captures_.emplace(hwnd,capture);
    // Publish the initializing lease before entering WGC, so unrelated HWNDs
    // and the UI statistics path never wait behind capture startup.
    lock.unlock();
    const char* stage = "CreateForWindow";
    try {
      auto interop = winrt::get_activation_factory<Item, IGraphicsCaptureItemInterop>();
      auto result = interop->CreateForWindow(hwnd, winrt::guid_of<Item>(), winrt::put_abi(capture->item));
      if (SUCCEEDED(result)) capture->liquidOnly = false;
      if (capture->explorerDesktopHost && result == E_INVALIDARG) capture->unsupportedDesktop = true;
      if (lume_glass::CanProjectDesktop(allowProjection, capture->explorerDesktopHost, result)) {
        capture->projection = std::make_unique<DesktopProjection>();
        result = capture->projection->Open(hwnd, capture->item, MaterialWindowsBuild() == 26100);
        LogNative("DesktopProjection", result);
      }
      winrt::check_hresult(result);
      stage = "ItemSize";
      capture->size = capture->item.Size();
      if (capture->size.Width <= 0 || capture->size.Height <= 0) {
        MarkFailed(capture, "ItemSize", E_FAIL);return capture;
      }
      stage = "FramePool";
      capture->pool = Pool::CreateFreeThreaded(graphics->winDevice,
          winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
          2, capture->size);
      stage = "CaptureSession";
      capture->session = capture->pool.CreateCaptureSession(capture->item);
      stage = "FrameHandler";
      capture->frameArrived = capture->pool.FrameArrived([notifications = capture->notifications](const Pool&, const auto&) {
        notifications->Notify();
      });
      stage = "CaptureStart";
      capture->session.IsCursorCaptureEnabled(false);
      lume_glass::StartMaterialCapture(capture->session,
          [] { return lume_glass::MaterialCaptureAccessStatus(true); },
          [] { return static_cast<HRESULT>(winrt::to_hresult()); });
      return capture;
    } catch (const lume_glass::CaptureCompatibilityFailure& error) {
      MarkFailed(capture, stage, error.error);
      LogNative("CaptureBorderConfiguration", error.error);
      throw;
    } catch (const winrt::hresult_error& error) {
      MarkFailed(capture, stage, error.code());
      char detail[192]{};
      std::snprintf(detail, sizeof(detail), "stage=%s class=%s noRedirection=%u",
          stage, capture->targetClass,
          (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) ? 1u : 0u);
      lume::platform::windows::material_diagnostics::Write("WindowCapture", error.code(), detail);
      lume_glass::StopOnPersistentCaptureFailure(error.code());
      return capture;
    } catch (...) {
      MarkFailed(capture, stage, E_FAIL);
      return capture;
    }
  }

  bool Update(const std::shared_ptr<Capture>& capture, const std::shared_ptr<Graphics>& graphics) {
    if (!capture || capture->failed) return false;
    std::unique_lock operation(capture->operationMutex,std::try_to_lock);
    if (!operation.owns_lock() || capture->failed || !capture->pool) return false;
    capture->lastUsed = GetTickCount64();
    if (capture->projection && !capture->projection->Valid()) {
      MarkFailed(capture, "DesktopLayoutChanged", HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE));
      return false;
    }
    try {
      auto frame = capture->pool.TryGetNextFrame();
      if (!frame) {
        const HWND wallpaper = capture->projection ? capture->projection->WallpaperWindow() : nullptr;
        if (capture->projection && capture->projectionFrames.Empty(GetTickCount64(),
                lume_glass::ProjectionFrameWatch::ExpectFrames(capture->revision, wallpaper,
                    graphics->stalledWallpaper.load()))) {
          if (wallpaper) graphics->stalledWallpaper = wallpaper;
          const HRESULT timeout = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
          MarkFailed(capture, "DesktopStreamStalled", timeout);
          LogNative("DesktopStreamStalled", timeout);
          capture->notifications->Notify();
        }
        return false;
      }
      for (int i = 0; i < 8; ++i) {
        auto next = capture->pool.TryGetNextFrame();
        if (!next) break;
        frame.Close();
        frame = std::move(next);
      }
      const auto size = frame.ContentSize();
      if (size.Width <= 0 || size.Height <= 0) { frame.Close(); return false; }
      if (capture->projection) {
        capture->projectionFrames.Reset();
        if (capture->revision + 1 == lume_glass::ProjectionFrameWatch::RecoveryFrames)
          graphics->stalledWallpaper = nullptr;
      }
      auto access = frame.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
      ComPtr<ID3D11Texture2D> captured;
      winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(captured.GetAddressOf())));
      D3D11_TEXTURE2D_DESC desc{}, previous{};
      captured->GetDesc(&desc);
      ComPtr<ID3D11ShaderResourceView> capturedView;
      const bool resized = size.Width != capture->size.Width || size.Height != capture->size.Height;
      if (!resized && (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) &&
          SUCCEEDED(graphics->device->CreateShaderResourceView(captured.Get(), nullptr, capturedView.GetAddressOf()))) {
        Frame previousFrame{nullptr};
        {
          std::lock_guard contextLock(graphics->contextMutex);
          capture->view = std::move(capturedView);
          capture->texture.Reset();
          previousFrame=std::move(capture->retainedFrame);
          ++capture->revision;
        }
        capture->retainedFrame = std::move(frame);
        if(previousFrame)previousFrame.Close();
        // The frame's arrival woke every consumer at once, and one that looked
        // before the revision above was published went back to sleep on the
        // old picture: after a change that happens once (the desktop icons
        // being hidden) it would keep showing them. Tell them again now.
        capture->notifications->Notify();
        MarkRecovered(capture);
        return true;
      }
      Frame previousFrame{nullptr};
      {
      std::lock_guard contextLock(graphics->contextMutex);
      if (capture->retainedFrame) {
        capture->view.Reset();
        previousFrame=std::move(capture->retainedFrame);
      }
      if (capture->texture) capture->texture->GetDesc(&previous);
      if (!capture->texture || desc.Width != previous.Width || desc.Height != previous.Height) {
        capture->view.Reset();
        capture->texture.Reset();
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        desc.MiscFlags = 0;
        winrt::check_hresult(graphics->device->CreateTexture2D(&desc, nullptr, capture->texture.GetAddressOf()));
        winrt::check_hresult(graphics->device->CreateShaderResourceView(capture->texture.Get(), nullptr, capture->view.GetAddressOf()));
      }
      graphics->context->CopyResource(capture->texture.Get(), captured.Get());
      ++capture->revision;
      }
      if(previousFrame)previousFrame.Close();
      frame.Close();
      if (resized) {
        capture->size = size;
        capture->pool.Recreate(graphics->winDevice,
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2, size);
      }
      capture->notifications->Notify();  // As above: the revision is published now.
      MarkRecovered(capture);
      return true;
    } catch (const winrt::hresult_error& error) {
      MarkFailed(capture, "WindowCaptureUpdate", error.code());
      lume_glass::StopOnPersistentCaptureFailure(error.code());
      LogNative("WindowCaptureUpdate", error.code());
      return false;
    } catch (...) {
      MarkFailed(capture, "WindowCaptureUpdate", E_FAIL);
      return false;
    }
  }

  // Returns whether registry references were retired. Final OS Close and the
  // corresponding device Flush/Trim happen later on the cleanup worker.
  //
  // Windows Graphics Capture keeps about one frame of GPU memory for every
  // session that is ever started, even after it is closed (measured on
  // Windows 11 26300: ~5.6 MB per session for a 1600x900 window, unbounded).
  // Reopening a stream for the same window after every popup or drag would
  // therefore leak on each use, so idle streams are kept for reuse: up to
  // kIdleKeepMs and kIdleKeepMax streams, oldest closed first. An idle stream
  // costs its two pool buffers until closed; that cost is bounded.
  bool Prune() {
    constexpr ULONGLONG kIdleKeepMs = 60000;
    constexpr size_t kIdleKeepMax = 4;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = GetTickCount64();
    retryPolicy_.RemoveIf([&](const capture_retry::CaptureRetryIdentity& identity) {
      const auto hwnd = reinterpret_cast<HWND>(identity.hwnd);
      if (!IsWindow(hwnd) || !graphics_ || identity.graphicsDevice != graphics_->identity) return true;
      DWORD processId = 0;
      return !GetWindowThreadProcessId(hwnd, &processId) || processId != identity.processId;
    });
    bool closed = false;
    std::vector<std::pair<ULONGLONG, HWND>> idle;
    for (auto it = captures_.begin(); it != captures_.end();) {
      const auto& capture = it->second;
      if(capture->failed&&capture->retryAfter>now&&IsWindow(it->first)){++it;continue;}
      const bool unused = capture.use_count() == 1 && now - capture->lastUsed > 500;
      if (capture.use_count() == 1 &&
          (!IsWindow(it->first) || (unused && (capture->failed || now - capture->lastUsed > kIdleKeepMs)))) {
        it = captures_.erase(it);
        closed = true;
        continue;
      }
      if (unused) idle.emplace_back(capture->lastUsed.load(), it->first);
      ++it;
    }
    if (idle.size() > kIdleKeepMax) {
      std::sort(idle.begin(), idle.end());
      for (size_t i = 0; i < idle.size() - kIdleKeepMax; ++i) captures_.erase(idle[i].second);
      closed = true;
    }
    return closed;
  }

  unsigned CaptureCount() const {
    return Retirement().Inspect().total;
  }

  unsigned DeviceCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return Retirement().DeviceCount(graphics_.get());
  }

  std::mutex& Mutex() { return mutex_; }
};

inline GlassCaptureRegistry& g_glassCaptureRegistry=*new GlassCaptureRegistry;
