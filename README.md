# Lume Desktop · Windows 桌面模块

这里公开了 Lume Desktop 1.2.1 的部分本地功能源码。这不是完整客户端或安装器工程。你可以单独编译两个 C++ 静态库，运行单元测试，或将模块接入自己的 Windows 应用。

| 功能 | 从这里开始 |
| --- | --- |
| Dock、启动台、顶部菜单栏 | [Dock 交互模型](native-rebuild/core/dock/)、[Windows 窗口](native-rebuild/platform/windows/dock/)、[菜单栏](native-rebuild/platform/windows/menu_bar/) |
| 桌面图标、收纳和窗口吸附 | [图标策略](native-rebuild/core/desktop_icons/)、[收纳模型](native-rebuild/core/organizer/)、[组件布局](native-rebuild/core/widget/) |
| 日历、待办和提醒 | [日历](native-rebuild/core/calendar/)、[待办](native-rebuild/core/todo/)、[提醒](native-rebuild/core/reminder/) |
| 本地壁纸 | [多屏播放状态、偏好和收藏](native-rebuild/core/wallpaper/)、[静态图片](native-rebuild/platform/windows/wallpaper/) |
| 灵动岛和桌面工具 | [灵动岛状态与布局](native-rebuild/core/dynamic_island/)、[环形菜单](native-rebuild/core/radial/)、[截图编辑器](native-rebuild/platform/windows/screenshot/) |

个性化材质目前仅支持 **Windows 11 25H2 之后的版本**。

## 快速开始

在 Visual Studio 2022 的 x64 开发者命令行中，从仓库根目录运行：

```powershell
cmake -S native-rebuild -B out -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out --parallel 8
ctest --test-dir out --output-on-failure
```

详细要求和接入示例见 [构建说明](BUILDING.md)。

[更新记录](CHANGELOG.md) · [源码版本](SOURCE-REVISION.txt) · [第三方许可](THIRD-PARTY.md)

## 许可

Copyright (C) 2026–2027 Lume 作者

本仓库中由 Lume 作者编写的代码按 [GNU Affero General Public License 第 3 版（AGPL-3.0）](LICENSE) 发布。你可以按许可条款使用、研究、修改和再分发这些代码。本程序按现状提供，不提供任何担保。第三方组件保留各自的许可。

本授权不包括使用 “Lume” 名称、标志和图标的权利。分发修改版时，请使用你自己的名称和图标。
