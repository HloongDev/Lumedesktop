include_guard(GLOBAL)

# Native capabilities shared by the settings shell and the desktop manager.
add_library(lume-widget-platform STATIC
  platform/windows/display_monitors.cpp
  platform/windows/diagnostics/runtime_log.cpp
  platform/windows/local_settings_file_store.cpp)
target_include_directories(lume-widget-platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-widget-platform PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-widget-platform PRIVATE user32 advapi32 dbghelp)
lume_enable_native_warnings(lume-widget-platform)

add_library(lume-wallpaper-static-image STATIC platform/windows/wallpaper/static_image.cpp)
target_include_directories(lume-wallpaper-static-image PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(lume-wallpaper-static-image PUBLIC cxx_std_17)
target_compile_definitions(lume-wallpaper-static-image PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-wallpaper-static-image PRIVATE gdi32 windowscodecs ole32 uuid)
lume_enable_native_warnings(lume-wallpaper-static-image)

add_library(lume-performance-runtime STATIC
  platform/windows/performance/performance_sampler.cpp
  platform/windows/performance/performance_monitor.cpp
)
target_include_directories(lume-performance-runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-performance-runtime PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-performance-runtime PUBLIC lume-widget-core PRIVATE pdh iphlpapi)
lume_enable_native_warnings(lume-performance-runtime)

add_library(lume-widget-ui STATIC
  platform/windows/material/acrylic_background.cpp
  platform/windows/widget_ui/widget_canvas.cpp
  platform/windows/widget_ui/vinyl_record.cpp
  platform/windows/widget_ui/icon_art.cpp
  platform/windows/widget_ui/direct_write_text.cpp
  platform/windows/widget_ui/LumeWidgetMenu.cpp
  platform/windows/organizer/shell_menu_appearance.cpp
)
target_include_directories(lume-widget-ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-widget-ui PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-widget-ui PRIVATE lume-wallpaper-static-image gdiplus dwmapi user32 gdi32 comctl32 uxtheme d2d1 dwrite windowscodecs ole32 uuid imm32 msimg32 shell32)
lume_enable_native_warnings(lume-widget-ui)

find_program(LUME_POWERSHELL NAMES pwsh powershell REQUIRED)
file(GLOB_RECURSE LUME_MATERIAL_SOURCES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/material/*")
list(FILTER LUME_MATERIAL_SOURCES EXCLUDE REGEX "/acrylic_background\\.(cpp|h)$")
add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/LumeGlass.dll" "${CMAKE_BINARY_DIR}/LumeGlass.NOTICE"
  BYPRODUCTS "${CMAKE_BINARY_DIR}/material-shader-bytecode.h"
  COMMAND "${LUME_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/material/build-material.ps1" -OutputDirectory "${CMAKE_BINARY_DIR}"
  DEPENDS ${LUME_MATERIAL_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/core/dynamic_island/island_shape.h"
  VERBATIM)
add_custom_target(lume-material-dll ALL DEPENDS "${CMAKE_BINARY_DIR}/LumeGlass.dll" "${CMAKE_BINARY_DIR}/LumeGlass.NOTICE")

add_library(lume-widget-material STATIC platform/windows/material/widget_material_runtime.cpp)
target_include_directories(lume-widget-material PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(lume-widget-material PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
lume_enable_native_warnings(lume-widget-material)

add_library(lume-offscreen-liquid-glass STATIC platform/windows/material/offscreen_liquid_glass.cpp)
target_include_directories(lume-offscreen-liquid-glass PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE "${CMAKE_BINARY_DIR}")
target_compile_features(lume-offscreen-liquid-glass PUBLIC cxx_std_17)
target_compile_definitions(lume-offscreen-liquid-glass PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-offscreen-liquid-glass PRIVATE d3d11)
add_dependencies(lume-offscreen-liquid-glass lume-material-dll)
lume_enable_native_warnings(lume-offscreen-liquid-glass)

add_executable(LumeIconHost WIN32
  platform/windows/organizer/organizer_icon_host.cpp
  platform/windows/organizer/shell_menu_content.cpp
  platform/windows/organizer/shell_menu_appearance.cpp)
target_include_directories(LumeIconHost PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(LumeIconHost PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(LumeIconHost PRIVATE shell32 windowscodecs ole32 uuid dwmapi msimg32 advapi32)
if(MINGW)
  target_link_options(LumeIconHost PRIVATE -static -municode)
endif()
lume_enable_native_warnings(LumeIconHost)

if(BUILD_TESTING)
  add_executable(lume-shell-open-test tests/unit/shell_open_test.cpp)
  target_include_directories(lume-shell-open-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(lume-shell-open-test PRIVATE cxx_std_17)
  target_compile_definitions(lume-shell-open-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(lume-shell-open-test PRIVATE ole32 shell32 uuid)
  lume_enable_native_warnings(lume-shell-open-test)
  add_test(NAME lume-shell-open COMMAND lume-shell-open-test)
  set_tests_properties(lume-shell-open PROPERTIES TIMEOUT 10 LABELS "isolated;organizer;dock")
endif()

# File shelf: shell drag/drop, animated arrangement, and isolated icon loading.
add_library(lume-file-shelf STATIC
  platform/windows/organizer/organizer_motion.cpp
  platform/windows/organizer/organizer_icons.cpp
  platform/windows/organizer/organizer_icon_client.cpp
  platform/windows/organizer/organizer_drop_target.cpp
  platform/windows/organizer/shell_drag.cpp)
target_compile_definitions(lume-file-shelf PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-file-shelf PUBLIC lume-widget-core lume-widget-ui PRIVATE lume-widget-platform normaliz shell32 windowscodecs ole32 oleaut32 advapi32 uuid)
lume_enable_native_warnings(lume-file-shelf)
add_dependencies(lume-file-shelf LumeIconHost)
