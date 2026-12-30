include_guard(GLOBAL)
if(NOT TARGET lume-minimize-animation-runtime)
  add_subdirectory(platform/windows/minimize_animation min)
endif()

add_library(lume-dock-runtime STATIC
  platform/windows/dock/dock_app_identity.cpp
  platform/windows/dock/dock_target_repair.cpp
  platform/windows/dock/dock_sources.cpp
  platform/windows/dock/dock_desktop_layer.cpp
  platform/windows/dock/dock_window.cpp
  platform/windows/dock/launchpad_window.cpp)
target_include_directories(lume-dock-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-dock-runtime PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-runtime PUBLIC lume-dock-core lume-widget-ui lume-widget-material lume-shell-actions
  PRIVATE user32 gdi32 shell32 ole32 oleaut32 uuid dwmapi version comctl32 shcore shlwapi advapi32 propsys)
lume_enable_native_warnings(lume-dock-runtime)
add_library(lume-dock-session STATIC apps/shell/dock_session.cpp)
target_include_directories(lume-dock-session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-dock-session PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dock-session PUBLIC lume-dock-runtime lume-widget-platform PRIVATE lume-minimize-animation-runtime gdiplus shell32 ole32 uuid iphlpapi imm32 windowscodecs)
lume_enable_native_warnings(lume-dock-session)

# Control center opened from the Dock's right end (native panel + system controls).
add_library(lume-control-center STATIC
  platform/windows/control_center/input_profiles.cpp
  platform/windows/control_center/status_strip.cpp
  platform/windows/control_center/control_center_window.cpp
  platform/windows/control_center/system_controls.cpp
  platform/windows/control_center/network_controls.cpp)
target_include_directories(lume-control-center PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-control-center PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-control-center PRIVATE lume-dynamic-island lume-calendar-settings lume-window-surface lume-widget-ui lume-widget-material lume-native-dialogs
  lume-widget-platform user32 imm32 ole32 oleaut32 shell32 dwmapi wlanapi dxva2 wbemuuid iphlpapi runtimeobject uuid)
lume_enable_native_warnings(lume-control-center)
target_link_libraries(lume-dock-session PRIVATE lume-control-center)
if(BUILD_TESTING)
  add_executable(lume-input-profiles-test tests/unit/input_profiles_test.cpp)
  target_compile_features(lume-input-profiles-test PRIVATE cxx_std_17)
  target_compile_definitions(lume-input-profiles-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(lume-input-profiles-test PRIVATE lume-control-center)
  lume_enable_native_warnings(lume-input-profiles-test)
  add_test(NAME lume-input-profiles COMMAND lume-input-profiles-test)
  set_tests_properties(lume-input-profiles PROPERTIES TIMEOUT 10 LABELS "isolated;control-center;input-profiles")
  foreach(suite IN ITEMS dock_tray_requests tray_compatibility dock_app_identity dock_target_repair)
    string(REPLACE "_" "-" name "${suite}")
    set(target "lume-${name}-test")
    add_executable(${target} tests/unit/${suite}_test.cpp)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(${target} PRIVATE user32)
    lume_enable_native_warnings(${target})
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES TIMEOUT 15 LABELS "isolated;dock")
  endforeach()
  target_link_libraries(lume-dock-app-identity-test PRIVATE lume-dock-runtime)
  target_link_libraries(lume-dock-target-repair-test PRIVATE lume-dock-runtime)
  add_executable(lume-dock-start-menu-test tests/unit/dock_start_menu_test.cpp)
  target_compile_definitions(lume-dock-start-menu-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(lume-dock-start-menu-test PRIVATE lume-dock-session ole32)
  lume_enable_native_warnings(lume-dock-start-menu-test)
  add_test(NAME lume-dock-start-menu COMMAND lume-dock-start-menu-test)
  set_tests_properties(lume-dock-start-menu PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "isolated;dock")
endif()
if(NOT LUME_BUILD_SETTINGS_SHELL_ONLY)
  # Keep the original desktop target's transitive link contract for its callers.
  target_link_libraries(lume-dock-runtime PUBLIC lume-core lume-organizer-view)
  target_link_libraries(lume-dock-session PUBLIC lume-platform-windows)
endif()
