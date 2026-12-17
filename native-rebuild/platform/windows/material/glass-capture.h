#pragma once
#include "capture_access.h"
#include "capture_recovery.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <windows.h>
#include <memory>
#include <atomic>
#include <mutex>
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
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    WinDevice winDevice{nullptr};
    std::atomic<bool> captureSupported{false};
    lume::material::ContextMutex contextMutex;
    // Read/written only under contextMutex. All widgets on this device use
    // one immutable texture per visible static wallpaper.
    struct Wallpaper { ULONGLONG generation = 0; ShaderViewPtr view; };
    std::unordered_map<HWND, Wallpaper> wallpapers;

    ShaderViewPtr WallpaperView(const LumeMaterialWallpaper& image) {
      auto& cached = wallpapers[image.host];
      if (cached.generation == image.generation) return cached.view;
      cached.generation = image.generation;
      cached.view.Reset();
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = image.width;
      desc.Height = image.height;
      desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
      desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.Usage = D3D11_USAGE_IMMUTABLE;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      const D3D11_SUBRESOURCE_DATA data{image.pixels, image.width * 4, 0};
      ComPtr<ID3D11Texture2D> texture;
      HRESULT hr = device->CreateTexture2D(&desc, &data, texture.GetAddressOf());
      if (SUCCEEDED(hr)) hr = device->CreateShaderResourceView(texture.Get(), nullptr, cached.view.GetAddressOf());
      if (FAILED(hr)) LogNative("StaticWallpaperTexture", hr);
      return cached.view;
    }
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
    lume_glass::CaptureTarget target{};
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
    ULONGLONG startedAt = 0;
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
  std::unordered_map<HWND, std::shared_ptr<Capture>> captures_;
  std::unordered_map<HWND, std::shared_ptr<SurfaceFeed>> surfaces_;
  lume_glass::CaptureRecovery<HWND> recovery_;
  ULONGLONG nextPrune_ = 0, nextAdmission_ = 0, lastReset_ = 0;

  static lume_glass::CaptureTarget Target(HWND hwnd) {
    DWORD process = 0;
    const auto thread = GetWindowThreadProcessId(hwnd, &process);
    const auto style = GetWindowLongW(hwnd, GWL_EXSTYLE);
    return {process, thread, static_cast<unsigned>(GetClassLongPtrW(hwnd, GCW_ATOM)),
        static_cast<unsigned>(style & (WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_LAYERED))};
  }

  void Failed(const std::shared_ptr<Capture>& capture, const char* stage, HRESULT error) {
    const auto now = GetTickCount64();
    lume_glass::CaptureFailure failure;
    {
      std::lock_guard lock(mutex_);
      capture->failed = true;
      const auto current = captures_.find(capture->hwnd);
      if (current == captures_.end() || current->second != capture) return;
      captures_.erase(current);
      failure = recovery_.Failed(capture->hwnd, capture->target, static_cast<std::uint32_t>(error), now);
    }
    capture->notifications->Notify();
    char detail[320]{};
    std::snprintf(detail, sizeof(detail),
        "stage=%s class=%s noRedirection=%u scope=%s failures=%u retry=%s delayMs=%llu",
        stage, capture->targetClass, (capture->target.style & WS_EX_NOREDIRECTIONBITMAP) ? 1u : 0u,
        lume_glass::CaptureServiceError(failure.error) ? "service" : "window", failure.count,
        failure.Stopped() ? "off" : "backoff",
        static_cast<unsigned long long>(failure.Stopped() ? 0 : failure.retryAt - now));
    lume::platform::windows::material_diagnostics::Write("WindowCapture", error, detail);
    if (failure.Stopped() && lume_glass::CaptureServiceError(failure.error) &&
        !lume_glass::PersistentCaptureFailureDetails(error))
      lume::platform::windows::material_diagnostics::Write("CaptureUnavailable", error,
          "reason=capture-service-unavailable fallback=transparent retry=off");
  }

  void FramePublished(const std::shared_ptr<Capture>& capture) {
    if (capture->revision == 1) {
      std::lock_guard lock(mutex_);
      const auto found = captures_.find(capture->hwnd);
      if (found != captures_.end() && found->second == capture) recovery_.FrameReady(capture->hwnd);
    }
    capture->notifications->Notify();
  }

public:
  void ResetRecovery() {
    std::lock_guard lock(mutex_);
    const auto now = GetTickCount64();
    // Each surface receives the same display/resume broadcast.
    if (lastReset_ && now - lastReset_ < 1000) return;
    lastReset_ = now;
    recovery_.Reset();
  }

  static bool PinLifetime() noexcept {return PinModule();}
  std::shared_ptr<Graphics> AcquireGraphics(IDXGIAdapter* adapter) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Retire a removed device even while other workers are unwinding their own
    // scenes. Those scenes hold shared_ptr leases; the next generation must not
    // inherit their failed HWND capture textures.
    if (graphics_ && FAILED(graphics_->device->GetDeviceRemovedReason())) {
      captures_.clear();
      surfaces_.clear();
      recovery_.Reset();
      graphics_.reset();
    }
    if (!graphics_) {
      auto graphics = std::make_shared<Graphics>();
      const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
      D3D_FEATURE_LEVEL selected = {};
      winrt::check_hresult(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
          D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
          graphics->device.GetAddressOf(), &selected, graphics->context.GetAddressOf()));
      ComPtr<IDXGIDevice> dxgi;
      winrt::check_hresult(graphics->device.As(&dxgi));
      winrt::com_ptr<IInspectable> inspectable;
      winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), inspectable.put()));
      graphics->winDevice = inspectable.as<WinDevice>();
      graphics_ = std::move(graphics);
    }
    ++users_;
    return graphics_;
  }

  void ReleaseGraphics() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (users_ > 0) --users_;
    if (users_ == 0) {
      for (const auto& entry : captures_) recovery_.Retired(entry.first);
      captures_.clear();
      surfaces_.clear();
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

  // Canvas handoff can publish outside the context lock. Snapshot the view
  // together with its bounds and revision before letting the publisher move on.
  std::shared_ptr<SurfaceFeed> Surface(HWND surface, HWND owner, RECT& bounds,
      ShaderViewPtr& view, ULONGLONG& revision) const {
    if (!surface) return nullptr;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = surfaces_.find(surface);
    if (found == surfaces_.end() || found->second->owner != owner || !found->second->view) return nullptr;
    bounds = found->second->bounds;
    view = found->second->view;
    revision = found->second->revision;
    return found->second;
  }

  std::shared_ptr<Capture> AcquireCapture(HWND hwnd, const std::shared_ptr<Graphics>& graphics) {
    // Cached sessions also need permission: Windows can revoke access while
    // their frames are retained for reuse by another material scene.
    lume_glass::RequireMaterialCaptureAccess();
    std::unique_lock<std::mutex> lock(mutex_);
    if (graphics != graphics_) return nullptr;
    const auto found = captures_.find(hwnd);
    if (found != captures_.end()) return found->second;
    const auto now = GetTickCount64();
    const auto target = Target(hwnd);
    if (!target.thread || now < nextAdmission_ || !recovery_.CanStart(hwnd, target, now)) return nullptr;
    auto& retirement=Retirement();
    const auto slot=retirement.Reserve(graphics.get());
    if(slot==lume_glass::CaptureRetirementQueue::Invalid){
      nextAdmission_ = GetTickCount64() + 1000;
      const auto stats=retirement.Inspect();char detail[192]{};
      std::snprintf(detail,sizeof(detail),"total=%u active=%u pending=%u cleaning=%u limit=%u",
          stats.total,stats.active,stats.pending,stats.cleaning,lume_glass::CaptureRetirementQueue::Capacity);
      lume::platform::windows::material_diagnostics::Write(stats.ready?"CaptureRetirementLimit":"CaptureCleanupUnavailable",
          HRESULT_FROM_WIN32(ERROR_BUSY),detail);
      return nullptr;
    }
    Capture* allocated=nullptr;
    try {allocated=new Capture;}catch(...){retirement.Abandon(slot);throw;}
    std::shared_ptr<Capture> capture(allocated,[slot](Capture* value){
      // A rejected CreateForWindow owns no WGC objects to Close or GPU buffers
      // to trim. Keep actual (including partially initialized) COM leases async.
      if (!value->item) {
        Retirement().Abandon(slot);
        delete value;
      } else Retirement().Retire(slot,value,&DestroyCapture);
    });
    std::unique_lock<std::mutex> operation(capture->operationMutex);
    capture->hwnd = hwnd;
    capture->target = target;
    capture->graphics=graphics;
    wchar_t targetClass[96]{};GetClassNameW(hwnd,targetClass,96);
    for(unsigned i=0;i<95&&targetClass[i];++i)capture->targetClass[i]=
        targetClass[i]>=32&&targetClass[i]<127?static_cast<char>(targetClass[i]):'?';
    captures_.emplace(hwnd,capture);
    recovery_.Starting(hwnd);
    // Publish the initializing lease before entering WGC, so unrelated HWNDs
    // and the UI statistics path never wait behind capture startup.
    lock.unlock();
    const char* stage = "IsSupported";
    try {
      // Capability queries can fail with the same RPC error as activation.
      // Check only for a real WGC source, inside its admission and retry budget.
      if (!graphics->captureSupported) {
        if (!Session::IsSupported())
          throw lume_glass::CaptureCompatibilityFailure{HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)};
        graphics->captureSupported = true;
      }
      stage = "CreateForWindow";
      auto interop = winrt::get_activation_factory<Item, IGraphicsCaptureItemInterop>();
      winrt::check_hresult(interop->CreateForWindow(hwnd, winrt::guid_of<Item>(), winrt::put_abi(capture->item)));
      stage = "ItemSize";
      capture->size = capture->item.Size();
      if (capture->size.Width <= 0 || capture->size.Height <= 0) {
        Failed(capture, stage, HRESULT_FROM_WIN32(ERROR_NOT_READY));
        return nullptr;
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
      capture->startedAt = GetTickCount64();
      return capture;
    } catch (const lume_glass::CaptureCompatibilityFailure& error) {
      const char* reason = capture->session ? "CaptureBorderConfiguration" : stage;
      Failed(capture, reason, error.error);
      LogNative(reason, error.error);
      throw;
    } catch (const winrt::hresult_error& error) {
      Failed(capture, stage, error.code());
      lume_glass::StopOnPersistentCaptureFailure(error.code());
      return nullptr;
    } catch (...) {
      Failed(capture, stage, E_FAIL);
      return nullptr;
    }
  }

  bool Update(const std::shared_ptr<Capture>& capture, const std::shared_ptr<Graphics>& graphics) {
    if (!capture || capture->failed) return false;
    std::unique_lock operation(capture->operationMutex,std::try_to_lock);
    if (!operation.owns_lock() || capture->failed || !capture->pool) return false;
    capture->lastUsed = GetTickCount64();
    try {
      auto frame = capture->pool.TryGetNextFrame();
      if (!frame) {
        if (!capture->revision && GetTickCount64() - capture->startedAt >= 5000)
          Failed(capture, "FirstFrame", HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return false;
      }
      for (int i = 0; i < 8; ++i) {
        auto next = capture->pool.TryGetNextFrame();
        if (!next) break;
        frame.Close();
        frame = std::move(next);
      }
      const auto size = frame.ContentSize();
      if (size.Width <= 0 || size.Height <= 0) {
        frame.Close();
        if (!capture->revision && GetTickCount64() - capture->startedAt >= 5000)
          Failed(capture, "FirstFrameSize", HRESULT_FROM_WIN32(ERROR_NOT_READY));
        return false;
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
        FramePublished(capture);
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
      FramePublished(capture);
      return true;
    } catch (const winrt::hresult_error& error) {
      Failed(capture, "Update", error.code());
      lume_glass::StopOnPersistentCaptureFailure(error.code());
      return false;
    } catch (...) {
      Failed(capture, "Update", E_FAIL);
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
    if (now >= nextPrune_) {
      recovery_.Prune([](HWND window) { return IsWindow(window); });
      nextPrune_ = now + 1000;
    }
    bool closed = false;
    std::vector<std::pair<ULONGLONG, HWND>> idle;
    for (auto it = captures_.begin(); it != captures_.end();) {
      const auto& capture = it->second;
      const bool unused = capture.use_count() == 1 && now - capture->lastUsed > 500;
      if (capture.use_count() == 1 &&
          (!IsWindow(it->first) || (unused && now - capture->lastUsed > kIdleKeepMs))) {
        recovery_.Retired(it->first);
        it = captures_.erase(it);
        closed = true;
        continue;
      }
      if (unused) idle.emplace_back(capture->lastUsed.load(), it->first);
      ++it;
    }
    if (idle.size() > kIdleKeepMax) {
      std::sort(idle.begin(), idle.end());
      for (size_t i = 0; i < idle.size() - kIdleKeepMax; ++i) {
        recovery_.Retired(idle[i].second);
        captures_.erase(idle[i].second);
      }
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
