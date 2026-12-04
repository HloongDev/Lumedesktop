# 2026-12-04 帧调度、玻璃材质与壁纸遮挡修复

本文记录一次针对以下反馈的排查与代码改动：「Dock / 启动台 / 灵动岛 卡顿」「玻璃材质不显示」「开 PS / Blender / 游戏特别卡」「GPU 占用高」「兼容性不确定」。

- 源码基线：1.1.5（`SOURCE-REVISION.txt`）
- 实测环境：Windows 11 25H2（build 26200.9974）、160 Hz 单屏 2560×1440、RTX 5070 Ti + AMD 核显、已安装版本 1.0.9 → 1.1.5
- 改动位置：`native-rebuild/` 下 4 个文件，`fix/perf-glass` 分支，逐条可单独 revert

---

## 0. 结论摘要

| 反馈 | 根因 | 本次处理 |
|---|---|---|
| 启动台卡顿 | 没有帧预算，每 vblank（本机 160 Hz）整窗重绘；悬停变化在 `WM_MOUSEMOVE` 里同步重绘 | 补丁 1、4 |
| 玻璃材质不显示 | ① 抑制→恢复时材质被销毁重建（实测 677 次/13 天，重建约 1.2 s）② 面板用 `1/255` alpha 当命中层，没材质时等于没组件 ③ 灵动岛从不创建材质面 | 补丁 2、5；灵动岛见第 3 节 |
| PS / Blender / 游戏卡 | 壁纸只在「独占全屏」时暂停，最大化窗口盖住整个工作区仍满帧解码呈现 | 补丁 3 |
| GPU 占用高 | 玻璃空闲时会降到 0 fps，真正的常驻开销是视频壁纸（实测 mpv 3.5%）与材质重建风暴 | 补丁 3 减少前者 |
| 兼容性 | 玻璃硬门槛 build ≥ 20348；无 build 白名单；HDR 零处理；最小化钩子注入游戏进程 | 文档化，未改代码 |

---

## 1. 根因与证据

### 1.1 玻璃材质的三道门（`platform/windows/material/material_engine.cpp:730-747`）

```cpp
lume_glass::RequireMaterialCaptureAccess(true);      // 门 A：权限必须 == Allowed(4)
lume_glass::RequireCaptureBorderControl([] {         // 门 B：IsBorderRequired 必须存在
    return ApiInformation::IsPropertyPresent(L"...GraphicsCaptureSession", L"IsBorderRequired"); });
```

- 门 B 在 Windows 10（build < 20348）上必然失败：没有 `IsBorderRequired`，WGC 无法关闭捕获边框，材质主动拒绝启动。
- 门 A 失败后不会自动重试（`retryAllowed = false`，worker 退出），且 `LumeMaterialStatus` 不区分失败原因——用户只看到一行「当前使用兼容材质」。
- 本机实测（1.1.5）：进程**有**包身份（`identityResult=122` = `ERROR_INSUFFICIENT_BUFFER`），启动时 `access=3`（UserPromptRequired）→ `CaptureBorderlessRequest` → 用户授权后 `access=4`，玻璃正常出帧。

### 1.2 抑制 ≠ 但销毁（`platform/windows/material/material_engine.cpp:1322-1324`）

```cpp
const bool activeOwner=IsWindowVisible(glass->owner) && !IsIconic(glass->owner) &&
    !GetPropW(glass->owner, lume::window_ids::LayerSuppressedProp);
if(!IsWindow(glass->owner) || (wasVisible && !activeOwner))break;   // 退役，释放设备与捕获
```

窗口策略一抑制，材质场景直接退役；恢复时重建 D3D 设备 + WGC 会话 + 交换链。本机日志实测：13 天内 `window-policy: ... suppressed/restored` 各 4060 行（约 677 次完整切换），`materialStatus=transparent-fallback` 出现 684 次，每次恢复到 `native-ready` 约 1.2 s。

### 1.3 没有材质时面板是不可见的（`platform/windows/widget_ui/native_widget_window.cpp:182`）

```cpp
else if(!ports.bottom&&!display)canvas->Rounded(pane,radius,0xffffff, ... : 1.f/255);
```

`1/255` 的唯一作用是让分层窗口接管鼠标命中。玻璃没起来时，整块面板既看不见又照旧吃点击——「没有材质」和「没有组件」在视觉上无法区分。时钟和日历各有自己的可见降级，只有桌面组件没有。

### 1.4 灵动岛从不创建材质面

实测（1.1.5，灵动岛已启用、`material=frosted-glass`）：

- 全系统只有 2 个 `LumeSharedMaterialSurfaceV1`（时钟、桌面组件），**没有属于灵动岛的**；
- `material.log` 里灵动岛只有 `CaptureCloseBegin/End`（作为别的场景的捕获源），没有 `InitializeAndRun` / `MaterialState`；
- 灵动岛窗口属性 `LumeLayerSuppressed=false`、`role=5`，窗口 `visible=true`，即它没有被策略抑制。

入口在 `platform/windows/dynamic_island/island_window.cpp:780`：

```cpp
if (!Glass() || !visible || suppressed) { DetachGlass(); return; }
```

`Glass()`、`visible` 在悬停弹出时都成立，`suppressed` 的窗口属性也是 false，因此需要在构建版里加日志才能定位到具体哪一项——见第 3 节。

### 1.5 壁纸只在独占全屏时暂停（`apps/shell/wallpaper_session.cpp:925`）

```cpp
const bool shouldPause=inactive||((balancedMode||preferences.pauseFullscreen)&&Covered(*display));
```

`Covered()` → `WallpaperDisplayCoveredNative()` 只接受「盖住整个显示器」的窗口，而 `ForegroundCoversMonitor`（`platform/windows/widget_ui/window_layer_policy.h:46-57`）**有意**把「最大化 + 普通边框」排除在全屏判定之外。于是最大化的 Photoshop / Blender 盖住整个工作区、壁纸仍在满帧解码与呈现。

### 1.6 帧预算（`platform/windows/dock/`）

- Dock 有 `MinFrameInterval = 1/90`（`dock_window.cpp:37,1493`），启动台没有：每 vblank 走一次「软件光栅 → 回读 → 整窗 `UpdateLayeredWindow`」，150% DPI 下约 4.4–4.9 MB/帧，160 Hz 约 700 MB/s 级内存流量。
- 悬停变化在 `WM_MOUSEMOVE` 里同步 `Paint()`（`launchpad_window.cpp:2390-2398`），2–6 ms 落在指针路径上。
- 三个窗口共用一条 UI 线程（`apps/shell/desktop_application.cpp:1393`），没有统一预算。

---

## 2. 改动清单

| # | 文件 | 改动 | 风险 |
|---|---|---|---|
| 1 | `dock/launchpad_window.cpp` | 加 `MinFrameInterval = 1/90` 帧预算，在 `FrameMessage` 里丢弃多余 vblank | 低（与 Dock 同构，弹簧按时间步进） |
| 2 | `widget_ui/native_widget_window.cpp` | 材质未就绪时用 `panelColor` @72% 画实心面板，不再用 `1/255` | 低（命中区不变） |
| 3 | `apps/shell/wallpaper_session.cpp` | 覆盖判定改为 `display ∩ rcWork`，最大化窗口也算盖住 | 中（行为变化：均衡模式下最大化会暂停壁纸） |
| 4 | `dock/launchpad_window.cpp` | 悬停/离开改为 `dirty = true` + 交给帧时钟，不再同步 `Paint()` | 低（高亮延迟一个 vblank） |
| 5 | `widget_ui/native_widget_window.cpp` | 材质标识变化且当前是降级态时 `Detach()` 一次，使改设置能重新附着 | 低（标识不变不重试） |
| 6 | `material/material_engine.cpp` | 权限失败与「缺 API」分成两个诊断 stage | 无（只改日志） |
| 7 | `apps/shell/dynamic_island_session.cpp` | `-display.json` 缺失时回退读旧 preferences（迁移 `material` 等显示选项） | 低（只读旧文件，不写回） |
| 8 | `platform/windows/minimize_animation/build-minimize-hosts.ps1` | 通过生成的 `.cmd` 调 vcvarsall，避免 vcvars 路径含空格时 cmd/PowerShell 的引号被二次包装 | 无（只影响构建） |

实测环境：`cmake --preset windows-release` + Ninja + MSVC 14.44 + Windows SDK 10.0.26100，全部目标（含 `LumeShell.exe`、`LumeGlass.dll`）构建通过（`/W4 /WX`）。

---

## 3. 灵动岛玻璃

**根因**：1.1.5 把灵动岛的显示选项（含 `material`）移到 `dynamic-island-preferences-display.json`，但**没有从旧文件迁移**。1.0.9 把 `"material":"frosted-glass"` 存在 `dynamic-island-preferences.json` 里；升级后 `LoadDisplay()` 找不到 `-display.json` 就直接返回，`display.material` 保持默认 `None`，于是 `island_window.cpp:780` 的

```cpp
if (!Glass() || !visible || suppressed) { DetachGlass(); return; }
```

每次都命中 `!Glass()`，灵动岛永远不创建材质面——桌面上看起来就是一个平面的黑色胶囊。

**证据**（本机实测，1.1.5 官方安装）：

- 全系统只有 2 个 `LumeSharedMaterialSurfaceV1`（时钟、桌面组件），没有灵动岛的；
- 加临时日志后打印 `skip glass=0 visible=1 suppressed=0 material=0`——`material=0` 即 `IslandMaterial::None`；
- 手工写入 `dynamic-island-preferences-display.json`（`material: frosted-glass`）后立刻变成 3 个玻璃面，日志 `submit material=2 state=2`。

**修复**（`apps/shell/dynamic_island_session.cpp` `LoadDisplay()`）：`-display.json` 不存在时回退读取旧 preferences 文件。旧文件里的 `enabled / locked / placed / x / y / width / height` 会被解析器忽略，只取显示选项，因此无需重写文件、也不会覆盖用户的其它设置。

**验证**：删掉手工写的 `-display.json`，只保留旧的 `dynamic-island-preferences.json`（`material: frosted-glass`）→ 启动后 3 个玻璃面，`submit material=2 state=2`。

---

## 4. 构建与验证

```bat
chcp 65001
cd native-rebuild
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
```

界面测试（`native-rebuild/ui/`）：

```bat
node --test tests/
```

观测点：

| 想知道 | 看哪里 |
|---|---|
| 玻璃成没成 | `%LOCALAPPDATA%\Lume\Diagnostics\material.log` 的 `MaterialState ... frameReady=1` |
| 为什么没成 | 同文件的 `CapturePermissionUnavailable`（权限）/ `CaptureBorderControlUnavailable`（缺 API） |
| 抑制风暴 | `lume.log` 的 `window-policy: ... suppressed` 行数与频率 |
| 壁纸在不在偷跑 | `lume.log` 的 `wallpaper: heartbeat` 与 mpv 内存 |
| 谁在吃 GPU | `tools/sample-lume-health.ps1` 或任务管理器「详细信息 → GPU」 |

---

## 5. 兼容性

| 功能 | Win10 22H2 | Win11 22H2–25H2 |
|---|---|---|
| 玻璃材质 | ❌ 无 `IsBorderRequired`，按设计不可用 | ✅ 首次启动需授权「无边框捕获」 |
| 权限被拒后 | ❌ 不重试 | ❌ 不重试（状态 2 不是 3） |
| Dock / 启动台 / 灵动岛 | ✅ | ✅ |
| 任务栏美化 | ✅ Classic 路径 | ⚠️ 换 build 靠补丁，失败受控并提示 |
| HDR / 10bit | ⚠️ 未处理 | ⚠️ 未处理 |
| 双显卡 | ⚠️ 材质只在独立显卡渲染 | ⚠️ 同左 |

---

## 6. 回退

每个改动是独立提交，`git revert <sha>` 即可；行为层面需要恢复的只有一处：壁纸在最大化窗口下恢复继续播放 → revert 补丁 3。
