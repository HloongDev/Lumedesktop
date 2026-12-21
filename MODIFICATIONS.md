# 修改说明与 AGPL-3.0 合规声明（Modifications Notice）

根据 **GNU Affero General Public License v3.0（AGPL-3.0）第 5(a)、5(b) 与第 7 条**，本文件记录 `AbyssalQuill/Lumedesktop` 相对于上游仓库 [`HloongDev/Lumedesktop`](https://github.com/HloongDev/Lumedesktop)（v1.1.7 快照，基线提交 `a0435a7`）的全部源码修改。

## 1. 许可与权利声明

- **原作品版权：** Copyright (C) 2026 Lume 作者（完整保留原有版权与 [`THIRD-PARTY.md`](THIRD-PARTY.md) 第三方组件许可）。
- **修改者：** AbyssalQuill
- **修改日期：** 2026-12-20 至 2026-12-21
- **适用协议：** 本修改版本作为一个整体以及全部新增/改动源码均以 **GNU Affero General Public License v3.0（AGPL-3.0）** 发布，协议原文见仓库根目录 [`LICENSE`](LICENSE)。本软件按“现状”提供，不提供任何担保（AGPL-3.0 第 15、16 条）。
- **商标声明（AGPL-3.0 第 7 条）：** 本授权不包含使用 “Lume” 商标、名称、标志和图标的权利。若基于本仓库对外分发编译产物或安装包，须替换为独立名称与图标，并按 AGPL-3.0 第 6 条提供对应源代码。

---

## 2. 变更清单

### 2026-12-20（渲染、Dock/收纳交互与稳定性修复）

1. **Direct2D 画布性能优化（`481eda3`）**
   - `native-rebuild/platform/windows/widget_ui/widget_canvas.{h,cpp}`：缓存 `ID2D1DeviceContext` 并提供原生 `StrokeRounded` 实现。
2. **Dock 与收纳区交互增强（`f7f3e2b`）**
   - `native-rebuild/apps/shell/{dock_session.cpp,organizer_session.cpp}`、`native-rebuild/core/dock/dock_model.cpp`、`native-rebuild/platform/windows/dock/*`、`native-rebuild/platform/windows/organizer/*`：新增拖拽文件到应用“打开方式”、更可靠的窗口置前与激活、Explorer 跨进程 COM 挂起防护及对应单元测试。
3. **并发竞态、退出卡死与资源泄漏修复（`3fb7abb`）**
   - `native-rebuild/apps/shell/wallpaper_session.cpp`、`native-rebuild/platform/windows/**`：修复控制中心、灵动岛、任务栏、桌面图标、托盘及组件窗口中的竞态、退出阻塞、资源泄漏与 PowerShell 7 构建兼容问题。

### 2026-12-20 ~ 2026-12-21（Dock 黑框回退修复与原生桌面级开机启动重构）

1. **Dock 运行中图标黑框占位修复**
   - `native-rebuild/apps/shell/dock_session.cpp`、`native-rebuild/tests/unit/dock_model_test.cpp`：当已固定应用通过启动包装器或运行态进程出现在 Dock 且其可执行文件图标尚在异步提取时，优先回退到对应固定快捷方式的已缓存图标，消除瞬时黑框占位。
2. **任务栏零重复启动快速接管管线**
   - `native-rebuild/core/taskbar/taskbar_controller.cpp`、`native-rebuild/tests/unit/taskbar_controller_test.cpp`：当上次进程因系统重启/非正常退出残留 `ownsCore=true` 且用户配置仍启用 Win11 任务栏透明时，直接接管隐藏与核心所有权，避免先拉起+关闭一次恢复进程再二次拉起（消除 3–17 秒卡顿及任务栏闪烁）。
   - `native-rebuild/platform/windows/taskbar/taskbar_port.cpp`、`taskbar_payload.cpp`：复用单 `BCRYPT_ALG_HANDLE` 校验载荷并在 `WindowsTaskbarPort` 内缓存已验证的载荷与 WinRT 框架状态，消除 `Acquire(true)` 与 `StartCore()` 重复校验 28 个文件及重复扫描 `PackageManager`。
   - `native-rebuild/platform/windows/taskbar/taskbar_core_process.cpp`、`taskbar_runtime.cpp`：`WaitReady()` 在核心诊断文件确认 `serviceReady && effectStatus == "applied"` 后立即就绪（省去固定 1200ms 延迟）；开机早于 Explorer 时对 `Discover`/`ReadAutoHide` 使用 150ms 快速重试探针。
3. **Dock 图标持久化磁盘缓存与快捷方式批量解析**
   - `native-rebuild/platform/windows/organizer/organizer_icons.{h,cpp}`、`native-rebuild/tests/unit/organizer_icons_test.cpp`：新增可选的持久化二进制图标缓存（`dock-icon-cache.v1.bin`，按文件大小与最后修改时间自动失效，后台原子写入），首帧绘制即可命中全部应用图标。
   - `native-rebuild/platform/windows/dock/dock_sources.{h,cpp}`、`native-rebuild/apps/shell/dock_session.cpp`：新增 `ShortcutTargets()` 复用单一 `IShellLinkW`/`IPersistFile` COM 实例并按时间戳缓存解析结果；启动阶段将控制中心 WinRT 预热延后至 `PrepareTimer`。
4. **启动顺序重排、按需加载与优先级调度**
   - `native-rebuild/apps/shell/desktop_application.cpp`、`wallpaper_session.{h,cpp}`：优先恢复桌面图标隐藏、任务栏、Dock、灵动岛和壁纸；`--tray-only` 开机模式在视觉恢复阶段临时提升进程优先级，延后非视觉后台任务（设置同步、账号检查、更新通知、自检、环境采集）并按需延迟解析数 MB 的在线壁纸目录缓存，输出 `startup-timing` 耗时诊断日志。
5. **Explorer 早期启动快速发现**
   - `native-rebuild/platform/windows/widget_ui/desktop_level.h`、`native-rebuild/platform/windows/desktop_icons/desktop_icons_runtime.cpp`：在系统刚登录 Explorer 尚未创建 `Progman`/`SHELLDLL_DefView`/`SysListView32` 时，采用 150ms 两阶段快速轮询（原为 1000ms–2000ms），缩短原生桌面图标和层级同步的响应延迟。
6. **WebView 管理端 UI 完整性并行校验**
   - `native-rebuild/platform/windows/ui_integrity.cpp`：复用每线程 `BCRYPT_ALG_HANDLE`、对父目录去重检查并启用 4 线程并行 SHA-256 校验，保持与串行校验完全一致的校验语义与损坏报告顺序。
