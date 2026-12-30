include_guard(GLOBAL)

add_library(lume-stage-manager-core STATIC
  core/stage_manager/stage_manager_model.cpp
  core/stage_manager/stage_manager_store.cpp)
target_include_directories(lume-stage-manager-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(lume-stage-manager-core PUBLIC cxx_std_17)
lume_enable_native_warnings(lume-stage-manager-core)

add_library(lume-stage-manager-runtime STATIC
  platform/windows/stage_manager/window_tracker.cpp
  platform/windows/stage_manager/window_snapshot_cache.cpp
  platform/windows/stage_manager/wgc_live_capture.cpp
  platform/windows/stage_manager/stage_card_renderer.cpp
  platform/windows/stage_manager/stage_strip_window.cpp)
target_include_directories(lume-stage-manager-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-stage-manager-runtime PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-stage-manager-runtime PUBLIC lume-stage-manager-core lume-widget-core lume-widget-ui lume-dock-runtime
  PRIVATE user32 gdi32 shell32 dwmapi comctl32 advapi32 d3d11 dxgi d3dcompiler ole32 uuid runtimeobject windowsapp)
lume_enable_native_warnings(lume-stage-manager-runtime)

add_library(lume-stage-manager-session STATIC apps/shell/stage_manager_session.cpp)
target_include_directories(lume-stage-manager-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-stage-manager-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-stage-manager-session PUBLIC lume-stage-manager-runtime lume-widget-platform)
lume_enable_native_warnings(lume-stage-manager-session)

if(BUILD_TESTING)
  add_executable(lume-stage-manager-model-test tests/unit/stage_manager_model_test.cpp)
  target_link_libraries(lume-stage-manager-model-test PRIVATE lume-stage-manager-core lume-test-page-commands)
  lume_enable_native_warnings(lume-stage-manager-model-test)
  add_test(NAME lume-stage-manager-model COMMAND lume-stage-manager-model-test)
  set_tests_properties(lume-stage-manager-model PROPERTIES TIMEOUT 20 LABELS "isolated;stage-manager")

  add_executable(lume-stage-manager-renderer-test tests/unit/stage_manager_renderer_test.cpp)
  target_link_libraries(lume-stage-manager-renderer-test PRIVATE lume-stage-manager-runtime)
  lume_enable_native_warnings(lume-stage-manager-renderer-test)
  add_test(NAME lume-stage-manager-renderer COMMAND lume-stage-manager-renderer-test)
  set_tests_properties(lume-stage-manager-renderer PROPERTIES TIMEOUT 20 LABELS "isolated;stage-manager")
endif()
