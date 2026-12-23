add_library(lume-stage-manager-runtime STATIC
  platform/windows/stage_manager/window_tracker.cpp
  platform/windows/stage_manager/window_snapshot_cache.cpp
  platform/windows/stage_manager/wgc_live_capture.cpp
  platform/windows/stage_manager/stage_card_renderer.cpp
  platform/windows/stage_manager/stage_strip_window.cpp)
target_include_directories(lume-stage-manager-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-stage-manager-runtime PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-stage-manager-runtime PUBLIC lume-core lume-widget-ui lume-dock-runtime
  PRIVATE user32 gdi32 shell32 dwmapi comctl32 advapi32 d3d11 dxgi d3dcompiler ole32 uuid runtimeobject windowsapp)
lume_enable_native_warnings(lume-stage-manager-runtime)

add_library(lume-stage-manager-session STATIC apps/shell/stage_manager_session.cpp)
target_include_directories(lume-stage-manager-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-stage-manager-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-stage-manager-session PUBLIC lume-stage-manager-runtime lume-platform-windows)
lume_enable_native_warnings(lume-stage-manager-session)
