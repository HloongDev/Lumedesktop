# 编译与使用

在 Windows x64 上安装 Visual Studio 2022 或 Build Tools 的「使用 C++ 的桌面开发」工作负载、Windows SDK、CMake 3.25 或以上版本和 Ninja。打开 **x64 Native Tools Command Prompt for VS 2022**，进入仓库根目录。构建所需的第三方头文件已经随源码提供。

```powershell
cmake -S native-rebuild -B out -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out --parallel 8
ctest --test-dir out --output-on-failure --no-tests=error
```

默认生成 `out/lume-core.lib`、`out/lume-windows.lib` 和单元测试程序。如只需核心库，可在配置后运行 `cmake --build out --target lume-core`。配置时加 `-DBUILD_TESTING=OFF` 可关闭测试目标。

## 如何接入

在自己的 CMake 项目中用 `add_subdirectory` 引入 `native-rebuild`，然后将应用目标链接到 `lume-core` 或 `lume-windows`。使用 C++17 和相同的 MSVC 运行库配置（Release `/MT`，Debug `/MTd`）。

- **本地壁纸**：[测试示例](native-rebuild/tests/unit/wallpaper_service_test.cpp) 使用模拟播放器，演示多屏播放、暂停和恢复。接入应用时实现 [IMpvController](native-rebuild/core/wallpaper/mpv_controller.h)，将其传给 `WallpaperService`。仓库不含播放器程序。
- **日历**：[存储测试](native-rebuild/tests/unit/calendar_preferences_store_test.cpp) 展示如何提供文件读写接口，保存、迁移和恢复偏好。
- **Windows 界面**：应用负责窗口生命周期、消息循环和系统资源初始化。部分窗口依赖宿主接口，例如控制中心仅提供窗口声明。按需提供对应实现；材质组件和独立图标进程使用的 `LumeGlass.dll`、`LumeIconHost.exe` 不随本仓库提供。

静态库编译和测试验证的是所选模块。把这些模块链接到应用时，还需按实际使用的功能提供宿主和运行时依赖。
