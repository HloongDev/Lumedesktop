# Shared native widget material

`WidgetMaterialRuntime` is a per-window lease on `LumeGlass.dll`. It loads the DLL
from the executable directory on Attach, updates the material and overlay geometry,
transfers the render worker to a bounded cleanup queue on Detach, and releases
its DLL reference. The DLL is pinned for process lifetime so late callbacks
and blocked OS cleanup calls have valid code. Leases share a D3D11 device and
per-HWND Windows Graphics Capture (WGC) sessions. When the last worker leaves,
the registry releases its captures and device. Final OS cleanup is asynchronous.
There is no Electron, Node, helper process or cloud dependency.

`State()` and `Status()` distinguish initialization, actual successfully presented
frames, and transparent fallback. A loaded DLL or successful Attach does not prove
material readiness. `NativeCalendarWindow::MaterialStatus()` exposes these values
to the host. Missing/unsupported capture leaves the existing foreground usable.
`LumeMaterialStatusChangedMessage` notifies the owner when state changes; the host
can bind `SetMaterialChanged` to refresh settings without a polling timer.

Decorative capture requires the system's `IsBorderRequired` API (Windows build
20348 or later). The runtime checks the API before creating material windows,
devices or frame pools. Missing capability, rejected border configuration or a
border still required by the system aborts capture and retires the scene without
automatic retries. The foreground remains usable through transparent fallback;
this does not reproduce the real-time glass appearance on Windows 10. The saved
material preference is retained. A later explicit detach/attach can try again.
The fallback preserves the system's capture permission decision.

`capture_compatibility.h` records known persistent Windows capture failures.
When Windows reports `0x80070422` (the capture service is disabled), the worker
stops automatic retries and keeps the foreground transparent. Diagnostic exports
include `CaptureUnavailable` with the original error and
`reason=capture-service-disabled`. Windows service settings are managed outside
Lume.

## Failed or hidden capture sources

The process shares retry history across widgets. A registry slot is published
before calling Windows, so consumers of the same HWND share the startup attempt.
A failed session is removed immediately. A failure before an item exists frees
its reservation directly. Sessions holding WGC objects still close on the
cleanup worker.

| Failure | Automatic activation policy |
| --- | --- |
| Invalid parameter, denied source, invalid handle or window | Stop after two failures for that HWND, one second apart |
| Other source failures, including five seconds with no first frame | Stop after eight failures, with delays of 1, 2, 4, 8, 16, 30 and 60 seconds |
| Server execution failure, unavailable RPC server, disconnected RPC | Pause new WGC sessions process-wide for 30 seconds, then 60 seconds. Admit one recovery probe at a time. Stop after the third failed service attempt |
| Disabled capture service | Stop immediately |

The first usable frame clears a source's failure history. Only a successful
recovery probe clears a service outage. A destroyed or changed target releases
its own history. Display changes, resume and device replacement permit fresh
attempts. Moving an unchanged window, pruning idle captures and reopening a
widget do not restore the retry budget. A call already blocked inside Windows
can still take time to return.

The scene skips Lume widget foregrounds, companion surfaces and the taskbars.
It can use a lower glass surface directly. A desktop host with
`WS_EX_NOREDIRECTIONBITMAP` is never opened through WGC. If the composed
desktop is unavailable, the optional `LumeMaterialSetWallpaperProvider`
callback supplies Lume's current fitted static wallpaper. The shell retains the
pixels during the callback, and the device shares one immutable texture per
host and generation. This image does not include Explorer icons. Without any
usable pixels the material stays transparent, stops presenting and checks for
new sources at most once per second in steady state.

Hidden owners get a bounded initial warmup. Occlusion, session lock, display
power-off and suspend pause rendering. Visible, ordinary application windows
remain eligible even when they use a tool-window style.

## Windows regression check

Run the isolated capture policy, source and static wallpaper tests first. On
an interactive Windows 11 desktop, also run `lume-native-material-test`.
For the reported failure use a static Lume wallpaper, five overlapping frosted
widgets and a ten-minute idle interval. Run
`pwsh -NoProfile -File native-rebuild/tools/sample-lume-health.ps1 -DurationSeconds 600`
from the repository root. Check the following during the same interval.

- Compare idle `shellCpuPercent` against the report's target of less than 1%.
- Inspect `%LocalAppData%\Lume\Diagnostics\material.log` for repeated
  `WindowCapture` errors. Check `scope`, `failures`, `retry` and `delayMs`.
  A rejected activation without an item should have no matching close work.
- Test Win+Shift+S repeatedly and check the System log for new DistributedCOM
  event 10010 entries naming `Windows.Graphics.Capture.Server.CapturableItem`.
- Lock and unlock, suspend and resume, change display configuration and switch
  static wallpapers. Verify that captures settle again. Drag a normal window
  under the glass and check that live content returns.

## Build and stage

The main application uses MinGW; the capture DLL uses installed MSVC x64 Build
Tools and Windows SDK C++/WinRT. The boundary is the versioned POD C ABI in
`material_api.h`, and the DLL statically links the MSVC CRT with `/MT`.

Run `build-material.ps1 -OutputDirectory <absolute-output-directory>` with
PowerShell. Build-time tools are discovered with vswhere; the build does not
download dependencies. Add `widget_material_runtime.cpp` to the application
library that owns native widgets. Stage **LumeGlass.dll and LumeGlass.NOTICE**
beside LumeShell.exe; do not stage the `.obj`, `.exp`, or MSVC import `.lib`.

`compile-material-shaders.cpp` compiles the liquid/frosted and scene blit/clear
shaders during the build with the original `D3DCOMPILE_OPTIMIZATION_LEVEL3` flags.
Its generated `material-shader-bytecode.h` stays in the build directory and is
embedded in the DLL. Neither this helper executable nor the generated header is
shipped. Opening a widget or popup only creates shader objects from those bytes;
the runtime DLL no longer imports D3DCompiler. The shader regression compares
embedded material bytes with source compilation and renders the embedded liquid
shader through WARP. This removes repeated compilation without keeping a hidden
window, GPU device or capture session alive after the last lease.

`tests/unit/native_material_test.cpp` dynamically loads an explicit DLL path and
uses isolated temporary windows. It checks invalid handles, actual liquid and
frosted captured/presented frames, shared-device ownership, final resource release
and DLL reload. It requires an interactive Windows desktop with WGC support and is
an opt-in integration check, not a headless unit test.

## Capture and visual scope

The retained native implementation captures only windows below the owner. Its own
surface is excluded by HWND and owner identity; lower material surfaces enter via
shared shader views. There is no desktop/monitor feedback capture and no hiding the
material from screenshots. Rendering uses window-sized composition buffers and a
clipped scene region with the original optical sample margin. The calendar uses
original optical profile 1, original liquid/frosted shader parameters and its
month-picker frosted panel geometry.

## Optical profiles

| profile | user | backdrop |
| --- | --- | --- |
| 0 | liquid widgets / music bar | full-resolution scene |
| 1 | frosted widgets, calendar, editors, **launchpad (frosted)** | full-resolution scene |
| 2 | original frosted panel overlay | full-resolution scene |
| 3 | Dock, **launchpad (liquid)** | full-resolution scene, 3x wider kernel |
| 4 | (reserved) | scene downsampled 4x, then the same kernel |
| 6 | liquid desktop widgets | profile 1 appearance with a small blend of size-scaled bevel refraction |

液态玻璃 (`LumeMaterialParameters::frosted = 0` or `3`, `materials/liquid-glass-studio.h`) is a
separate pixel shader, not an optical profile: a port of the final render path of
iyinchao/liquid-glass-studio (`fragment-main.glsl`, `fragment-bg.glsl`). The earlier liquid
shader is reachable only through the hidden value `frosted = 4`. The outline and its
constants come from `studio-shape.h` (rounded rectangle, island, annulus); the constant
buffer is 2368 bytes for this shader.

Its controls are `LumeStudioSettings` (`material_api.h`; defaults are the reference
defaults). Every component has its own set: `LumeMaterialParameters::studioScope` names the
set a surface uses (`glass_scope.h`), and `LumeMaterialSetStudioSettings(scope, settings)`
replaces one set while surfaces are live (null restores the defaults). The shell keeps the
sets in `apps/shell/glass_settings_session.cpp` and passes them through
`WidgetMaterialRuntime::SetStudioSettings`, which also replays them when the DLL attaches.

The shadow is subtracted from the captured desktop outside the lens, as in the reference.
The engine widens the window region, swap chain, scissor and capture margin to the
shadow's reach (`SurfaceExtent` in `material_engine.cpp`, at most 160 DIP; 24 px for the
other materials) and makes the surface window layered, so the wide margin does not take
mouse clicks. Overlay discs and panels on such a widget keep the frosted shader.
`lume-material-studio-shader-test` renders the shader on WARP; `--dump <directory>
[background.bmp]` writes composited bitmaps.

The shared Direct3D immediate context is guarded by `context_mutex.h`: a glass thread
still answers z-order requests (`GlassRestackMessage`) while it waits for the lock. A
canvas cut off by a desktop edge is kept during short moves as long as it is no larger
than the unclipped one.
The frosted pane tint lives in one branch (`materials/frosted-glass.h`):

| surface | colour |
| --- | --- |
| profiles 0-2 (widgets, calendar, launchpad) | `soft * 0.58` |
| inner panels (same profiles) | `lerp(colour, white, 0.08)` |
| profile 3 (Dock) | `soft * 0.486 + 0.045`, 28% rim + top sheen |

Scale the backdrop, never add to it: an additive lift compresses the channel
differences and turns a blue wallpaper into neutral grey.

The launchpad deliberately shares profile 1 with the widgets instead of keeping a
Dock-style profile of its own. Earlier attempts (profile 3, then a reserved
profile 4 with a downsampled backdrop, then a temporary profile 5) each made the
launchpad drift away from the widgets, and the `>= 4` gate on
`SetBackdropScale` once fed the *liquid* shader a 1/4-size backdrop, which
flattened the glass body. The rule is now: frosted launchpad = profile 1, liquid
launchpad = profile 3, and only profile 4 (reserved, unused) triggers the
downsample.

The original low-power scheduler, interaction springs and DPI geometry remain.
Ordinary device initialization and presentation failures retry after two seconds.
Removed shared devices retire before a new generation is acquired. Detach interrupts
retry waits. Full-size source-window WGC buffers still
cost GPU memory, and each active widget has its own render worker. Device removal,
capture-denied windows, mixed GPU monitors and all desktop wallpaper hosts have not
been exhaustively validated. The calendar's separate task editor and date/reminder
dropdowns now lease this runtime and use the original frosted-panel path. They wait
for an actually presented first frame before showing, with an editable opaque
fallback on failure or after three seconds. The month picker inherits its parent's
material state. The scheduled reminder notification window remains opaque. These
integrations do not establish full visual parity across every background, DPI and
monitor.

2026-09-27 圆角修复：液态和磨砂材质仅在轮廓附近按物理像素进行
8×8 几何覆盖采样，内部和远离轮廓的像素直接取完整或零覆盖。
阴影按剩余覆盖合成，不新增整窗超采样纹理，也不扩大常驻捕获范围。
`material_shader_test.cpp` 使用独立 64×64 面积参考验证四档 DPI 的边缘，
同时保留中心亮度、预乘透明度和折射检查。完整范围见
[试装反馈报告](../../../../docs/verification/2026-09-27-trial-feedback.md)；
这些检查不替代不同显卡和显示器的实机验收。

Detach releases the UI thread while the cleanup queue waits for the render
worker. This allows the UI to keep servicing synchronous window messages.
The liquid body retains its edge highlights and refraction. See the
[material audit](../../../../docs/reference/original-ui/material-audit-2026-09-26.md)
and [implementation status](../../../../docs/verification/2026-09-26-implementation-status.md)
for historical checks, first-frame latency and outstanding acceptance.

The earlier `D3D11GlassBackend`/`GlassService` scaffold is not used by this runtime:
it has no real texture output and must not be treated as material readiness.

## Source and license

Adapted from the read-only original Lume 1.0.1 native renderer at
`src/lume-electron-shell/native/liquid-glass-window.cc`. N-API entrypoints were
removed and replaced by Attach/Update/Detach/Inspect/Statistics C functions. The
surface window class uses the DLL module identity. Failed-device retirement
and retry handling were added. The swap-chain latency handle now has
exception-safe lifetime. `glass-capture.h`, `glass-scene.h`, `glass-wake.h`,
`glass-interaction.h`, `desktop-window.h`, and `materials/*.h` retain the original
native implementation. Original file hashes are in `SOURCE-SHA256.txt`.

The original complete material notices are preserved in `LumeGlass.NOTICE`,
including ybouane/liquidglass, iyinchao/liquid-glass-studio (MIT), and
Kyant0/AndroidLiquidGlass (Apache-2.0) attributions and license text. The notice must
accompany distributed binaries.
