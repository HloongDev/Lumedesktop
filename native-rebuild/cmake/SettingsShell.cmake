include_guard(GLOBAL)
include(cmake/TimeWidget.cmake)
include(cmake/DesktopWidgets.cmake)
include(cmake/MenuBar.cmake)
if(LUME_BUILD_SETTINGS_SHELL_ONLY)
  add_library(lume-installer-shutdown STATIC platform/windows/installer_shutdown.cpp)
  target_include_directories(lume-installer-shutdown PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_features(lume-installer-shutdown PUBLIC cxx_std_17)
  target_compile_definitions(lume-installer-shutdown PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(lume-installer-shutdown PRIVATE user32)
  lume_enable_native_warnings(lume-installer-shutdown)
  add_executable(LumeSetupShutdown WIN32 apps/setup-shutdown/main.cpp platform/windows/lume_app.rc)
  target_compile_definitions(LumeSetupShutdown PRIVATE LUME_SETUP_SHUTDOWN_ONLY)
  target_link_libraries(LumeSetupShutdown PRIVATE lume-installer-shutdown shell32)
  if(MINGW)
    target_link_options(LumeSetupShutdown PRIVATE -static)
  endif()
  lume_enable_native_warnings(LumeSetupShutdown)
endif()
add_library(lume-settings-island STATIC apps/settings-shell/island/island_controller.cpp)
target_compile_definitions(lume-settings-island PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-settings-island PUBLIC lume-dynamic-island)
lume_enable_native_warnings(lume-settings-island)

add_library(lume-settings-materials STATIC apps/settings-shell/material/material_settings.cpp)
target_compile_definitions(lume-settings-materials PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-settings-materials PUBLIC lume-widget-platform lume-widget-material)
lume_enable_native_warnings(lume-settings-materials)

lume_add_native_widget_library(lume-settings-desktop-widgets
  apps/settings-shell/widgets/desktop_widget_controller.cpp
  apps/settings-shell/widgets/desktop_widget_store.cpp
  apps/settings-shell/widgets/desktop_music_widget.cpp)
if(LUME_BUILD_SETTINGS_SHELL_ONLY)
  # Reuse the existing bounded lyrics lookup and public catalogue adapters.
  # No player host or provider account session is constructed by these widgets.
  lume_add_native_widget_library(lume-widget-lyrics
    apps/shell/external_lyrics.cpp
    core/music/music_lyrics.cpp
    core/music/music_online_lyrics.cpp
    platform/windows/music_online_provider.cpp
    platform/windows/music_provider_http.cpp
    platform/windows/music_provider_crypto.cpp
    platform/windows/music_providers/netease_account.cpp
    platform/windows/music_providers/netease_playback.cpp
    platform/windows/music_providers/qq_account.cpp
    platform/windows/music_providers/kugou_account.cpp)
  target_link_libraries(lume-widget-lyrics PRIVATE winhttp bcrypt crypt32 ws2_32)
  target_link_libraries(lume-settings-desktop-widgets PRIVATE lume-widget-lyrics)
else()
  target_link_libraries(lume-settings-desktop-widgets PRIVATE lume-music-online)
endif()
target_link_libraries(lume-settings-desktop-widgets PUBLIC
  lume-settings-widget-runtime lume-settings-materials lume-dynamic-island)

add_library(lume-settings-wallpaper STATIC
  apps/settings-shell/wallpaper/wallpaper_controller.cpp
  apps/settings-shell/wallpaper/wallpaper_playlist.cpp
  apps/settings-shell/wallpaper/wallpaper_catalog.cpp)
target_link_libraries(lume-settings-wallpaper PUBLIC lume-wallpaper-session lume-account-session
  PRIVATE lume-application-settings-session)
lume_enable_native_warnings(lume-settings-wallpaper)

add_library(lume-settings-dock STATIC apps/settings-shell/dock/dock_controller.cpp)
target_compile_definitions(lume-settings-dock PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-settings-dock PUBLIC lume-dock-session PRIVATE lume-dynamic-island)
lume_enable_native_warnings(lume-settings-dock)

add_library(lume-settings-taskbar STATIC apps/settings-shell/taskbar/taskbar_controller.cpp)
target_compile_definitions(lume-settings-taskbar PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-settings-taskbar PUBLIC lume-taskbar-session)
lume_enable_native_warnings(lume-settings-taskbar)

configure_file(apps/settings-shell/remake.rc.in "${CMAKE_CURRENT_BINARY_DIR}/remake.rc" @ONLY)
set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/remake.rc" APPEND PROPERTY OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/wallpaper/assets/static-nature-01285.jpg"
  "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/wallpaper/assets/static-nature-01196.jpg"
  "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/wallpaper/assets/static-nature-01787.jpg"
  "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/wallpaper/assets/static-nature-01607.jpg"
  "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/island/assets/preview-backdrop.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-preview/cover.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/widgets/music/vinyl-platter.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/icons/island-expanded/clock.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-simple.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-progress.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-digital.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-date.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-flip.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-pixel.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-simple-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-progress-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-digital-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-date-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-flip-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/clock-pixel-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/music.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/calendar-weather.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/todos.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/music-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/calendar-weather-en.png"
  "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/island-styles/todos-en.png")
foreach(compact_icon IN ITEMS lunar calendar date weekday clock dayProgress weekProgress monthProgress
    quarterProgress yearProgress network power battery cpu memory disk cpuMemory weather temperatureRange
    humidity windSpeed windDirection uv sunriseSunset pressure temperature visibility feelsLike precipitation)
  set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/remake.rc" APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/icons/island-compact/${compact_icon}.png")
endforeach()
add_library(lume-cursor-download STATIC
  platform/windows/cursor_theme_download.cpp
  vendor/miniz/miniz_tinfl.c)
set_source_files_properties(vendor/miniz/miniz_tinfl.c PROPERTIES LANGUAGE CXX
  COMPILE_DEFINITIONS "MINIZ_NO_ARCHIVE_APIS;MINIZ_NO_DEFLATE_APIS;MINIZ_NO_ZLIB_APIS;MINIZ_NO_MALLOC")
target_include_directories(lume-cursor-download PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(lume-cursor-download PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  WINVER=0x0A00 _WIN32_WINNT=0x0A00
  tinfl_decompress=lume_cursor_tinfl_decompress
  tinfl_decompress_mem_to_heap=lume_cursor_tinfl_decompress_mem_to_heap
  tinfl_decompress_mem_to_mem=lume_cursor_tinfl_decompress_mem_to_mem
  tinfl_decompress_mem_to_callback=lume_cursor_tinfl_decompress_mem_to_callback)
target_link_libraries(lume-cursor-download PRIVATE winhttp bcrypt)
lume_enable_native_warnings(lume-cursor-download)

add_library(lume-user-storage STATIC apps/settings-shell/user_storage.cpp)
target_include_directories(lume-user-storage PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(lume-user-storage PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(lume-user-storage PRIVATE lume-widget-platform advapi32)
lume_enable_native_warnings(lume-user-storage)

add_executable(LumeSettingsShell WIN32 apps/settings-shell/main.cpp
  apps/settings-shell/settings_notice.cpp
  apps/settings-shell/membership_dialog.cpp vendor/qrcodegen/qrcodegen.cpp
  apps/settings-shell/upgrade_profile.cpp
  apps/settings-shell/upgrade_startup.cpp
  apps/settings-shell/ui/guided_tour.cpp
  apps/settings-shell/whats_new_popup.cpp
  apps/settings-shell/ui/settings_canvas.cpp apps/settings-shell/ui/settings_rows.cpp
  apps/settings-shell/ui/choice_menu.cpp
  apps/settings-shell/ui/context_menu.cpp
  apps/settings-shell/ui/window_corners.cpp apps/settings-shell/ui/search_surface.cpp
  apps/settings-shell/ui/inline_name_editor.cpp
  apps/settings-shell/island/island_page.cpp apps/settings-shell/island/island_widgets_page.cpp
  apps/settings-shell/island/island_compact_editor.cpp
  apps/settings-shell/island/island_features_page.cpp
  apps/settings-shell/material/material_page.cpp
  apps/settings-shell/performance/performance_page.cpp
  apps/settings-shell/dock/dock_page.cpp
  apps/settings-shell/dock/dock_quick_editor.cpp
  apps/settings-shell/stage_manager/stage_manager_controller.cpp
  apps/settings-shell/stage_manager/stage_manager_page.cpp
  apps/settings-shell/taskbar/taskbar_page.cpp
  apps/settings-shell/desktop_icons/desktop_icons_page.cpp
  apps/settings-shell/mouse/midnight_process.cpp
  apps/settings-shell/mouse/mouse_appearance_controller.cpp
  apps/settings-shell/mouse/mouse_appearance_page.cpp
  platform/windows/cursor_size.cpp
  apps/settings-shell/widgets/desktop_widget_catalog_page.cpp
  apps/settings-shell/widgets/widget_gallery.cpp
  apps/settings-shell/widgets/widget_gallery_panel.cpp
  apps/settings-shell/todos/todo_page.cpp
  apps/settings-shell/widgets/widget_popover.cpp
  apps/settings-shell/widgets/organizer_quick_editor.cpp
  apps/settings-shell/widgets/widget_popover_glass.cpp
  apps/settings-shell/widgets/widget_color_panel.cpp
  apps/settings-shell/widgets/desktop_widget_page.cpp
  apps/settings-shell/widgets/location_page.cpp
  apps/settings-shell/widgets/time_widget_page.cpp
  apps/settings-shell/wallpaper/wallpaper_page.cpp
  apps/settings-shell/wallpaper/wallpaper_settings_page.cpp
  apps/settings-shell/wallpaper/wallpaper_panel.cpp
  apps/settings-shell/about_info.cpp apps/settings-shell/general_icons.cpp
  apps/settings-shell/remake_updates.cpp apps/settings-shell/settings_tray.cpp
  core/update_notification/update_notification.cpp
  platform/windows/shell_activation.cpp
  apps/settings-shell/login_loopback.cpp "${CMAKE_CURRENT_BINARY_DIR}/remake.rc")
if(LUME_BUILD_SETTINGS_SHELL_ONLY)
  set_target_properties(LumeSettingsShell PROPERTIES OUTPUT_NAME LumeShell)
else()
  # The full comparison build also contains the original LumeShell target.
  set_target_properties(LumeSettingsShell PROPERTIES OUTPUT_NAME LumeRemake)
endif()
if(MSVC)
  target_sources(LumeSettingsShell PRIVATE apps/settings-shell/memory.manifest)
endif()
if(LUME_BUILD_SETTINGS_SHELL_ONLY)
  include(cmake/SettingsShellNotificationIdentity.cmake)
endif()
target_link_libraries(LumeSettingsShell PRIVATE lume-user-storage lume-account-session lume-application-settings-session lume-settings-island
  lume-settings-materials lume-settings-wallpaper lume-settings-dock lume-stage-manager-session lume-settings-taskbar lume-settings-menu-bar lume-settings-time-widget lume-offscreen-liquid-glass
  lume-desktop-icons-session lume-settings-desktop-widgets lume-wallpaper-thumbnails d2d1 dwrite dwmapi comctl32 comdlg32
  shell32 windowscodecs ole32 crypt32 ws2_32 user32 gdi32 advapi32 winhttp bcrypt lume-cursor-download)
lume_enable_native_warnings(LumeSettingsShell)
add_custom_command(TARGET LumeSettingsShell POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory
    "$<TARGET_FILE_DIR:LumeSettingsShell>/ui/assets/cursor-previews"
  VERBATIM)
foreach(cursor_preview IN ITEMS
    lightning-1.png
    the-green-and-blue-trailing-neon.png
    the-green-glowing-nuclear.png
    curvy-chrome.png
    bubbles.png
    water-5.png
    green-gee-indeed.png
    purple-glowing.png
    hand-drawn-4.png
    glowing-rgb.png
    obsidian-8jan2016.png
    lightning-plasma.png
    internal-combustion-animated.png
    hacker.png
    bold-cartoon-pixel.png
    animated-drawn.png
    catalog.json)
  add_custom_command(TARGET LumeSettingsShell POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
      "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/cursor-previews/${cursor_preview}"
      "$<TARGET_FILE_DIR:LumeSettingsShell>/ui/assets/cursor-previews/${cursor_preview}"
    VERBATIM)
endforeach()
configure_file(vendor/qrcodegen/LICENSE.txt "${CMAKE_CURRENT_BINARY_DIR}/LumeMembershipQR.NOTICE" COPYONLY)
add_dependencies(LumeSettingsShell lume-minimize-animation-payload)
if(LUME_BUILD_SETTINGS_SHELL_ONLY)
  add_dependencies(LumeSettingsShell LumeSetupShutdown)
endif()

if(LUME_SIGNED_TASKBAR_SOURCE)
  add_custom_target(lume-remake-taskbar-runtime
    COMMAND "${CMAKE_COMMAND}" "-DTASKBAR_SOURCE=${lume_taskbar_source}"
      "-DTASKBAR_DESTINATION=${CMAKE_BINARY_DIR}/taskbar-runtime"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageTaskbar.cmake"
    VERBATIM)
elseif(EXISTS "${lume_taskbar_source}/SHA256SUMS.txt")
  add_custom_target(lume-remake-taskbar-runtime
    COMMAND "${LUME_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/stage-remake-taskbar.ps1" -Bin "${CMAKE_BINARY_DIR}"
    VERBATIM)
endif()
if(TARGET lume-remake-taskbar-runtime)
  add_dependencies(LumeSettingsShell lume-remake-taskbar-runtime)
else()
  message(STATUS "Building without taskbar binaries. See BUILDING.md for packaging.")
endif()

set(remake_notice_assets "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/notifications/off-work-squidward.wav")
foreach(icon IN ITEMS qq wechat water stand sleep severe rain temperature preview off-work off-work-squidward lume)
  list(APPEND remake_notice_assets "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/notifications/${icon}.png")
endforeach()
add_custom_target(lume-remake-notification-assets
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/ui/assets/notifications"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${remake_notice_assets}
    "${CMAKE_BINARY_DIR}/ui/assets/notifications"
  VERBATIM)
add_dependencies(LumeSettingsShell lume-remake-notification-assets)

set(remake_dock_artwork)
foreach(icon IN ITEMS launchpad system-tray control-center recycle-bin)
  list(APPEND remake_dock_artwork "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/dock/${icon}.png")
endforeach()
add_custom_target(lume-remake-dock-artwork
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/ui/assets/dock"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${remake_dock_artwork}
    "${CMAKE_BINARY_DIR}/ui/assets/dock"
  VERBATIM)
add_dependencies(LumeSettingsShell lume-remake-dock-artwork)

# Local player binaries are optional when building from source. Package
# creation always rechecks and stages the pinned validation runtime.
set(wallpaper_runtime "${CMAKE_CURRENT_SOURCE_DIR}/../build-artifacts/native-rebuild/wallpaper-runtime")
if(LUME_BUILD_SETTINGS_SHELL_ONLY AND EXISTS "${wallpaper_runtime}/mpv.exe"
    AND EXISTS "${wallpaper_runtime}/d3dcompiler_43.dll")
  set(stage_wallpaper "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/stage-remake-wallpaper.ps1")
  set(staged_runtime "${CMAKE_BINARY_DIR}/wallpaper-runtime")
  add_custom_command(OUTPUT "${staged_runtime}/VALIDATION-ONLY.txt"
    BYPRODUCTS "${staged_runtime}/mpv.exe" "${staged_runtime}/d3dcompiler_43.dll" "${staged_runtime}/lume-mpv-stream.dll"
    COMMAND "${LUME_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${stage_wallpaper}" -Bin "${CMAKE_BINARY_DIR}"
    DEPENDS lume-mpv-stream "${stage_wallpaper}" "${wallpaper_runtime}/mpv.exe" "${wallpaper_runtime}/d3dcompiler_43.dll"
    VERBATIM)
  add_custom_target(lume-remake-wallpaper-runtime DEPENDS "${staged_runtime}/VALIDATION-ONLY.txt")
  add_dependencies(LumeSettingsShell lume-remake-wallpaper-runtime)
endif()

if(BUILD_TESTING)
  add_executable(lume-mouse-appearance-test
    tests/unit/mouse_appearance_controller_test.cpp
    apps/settings-shell/mouse/mouse_appearance_controller.cpp
    platform/windows/cursor_size.cpp)
  target_include_directories(lume-mouse-appearance-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(lume-mouse-appearance-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  target_link_libraries(lume-mouse-appearance-test PRIVATE advapi32 user32 gdi32 lume-cursor-download)
  lume_enable_native_warnings(lume-mouse-appearance-test)
  add_test(NAME lume-mouse-appearance COMMAND lume-mouse-appearance-test)
  set_tests_properties(lume-mouse-appearance PROPERTIES TIMEOUT 60 LABELS "isolated;settings;mouse")

  add_executable(lume-cursor-theme-download-test tests/unit/cursor_theme_download_test.cpp)
  target_link_libraries(lume-cursor-theme-download-test PRIVATE lume-cursor-download bcrypt)
  target_compile_definitions(lume-cursor-theme-download-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  lume_enable_native_warnings(lume-cursor-theme-download-test)
  add_test(NAME lume-cursor-theme-download COMMAND lume-cursor-theme-download-test)
  set_tests_properties(lume-cursor-theme-download PROPERTIES TIMEOUT 30 LABELS "isolated;settings;mouse")

  add_executable(lume-cursor-size-test tests/unit/cursor_size_test.cpp platform/windows/cursor_size.cpp)
  target_include_directories(lume-cursor-size-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(lume-cursor-size-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(lume-cursor-size-test PRIVATE user32 gdi32)
  lume_enable_native_warnings(lume-cursor-size-test)
  add_test(NAME lume-cursor-size COMMAND lume-cursor-size-test "${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/cursors")
  set_tests_properties(lume-cursor-size PROPERTIES TIMEOUT 30 LABELS "isolated;settings;mouse")

  add_executable(lume-remake-daily-notice-test tests/unit/remake_daily_notice_test.cpp)
  target_include_directories(lume-remake-daily-notice-test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  lume_enable_native_warnings(lume-remake-daily-notice-test)
  add_test(NAME lume-remake-daily-notice COMMAND lume-remake-daily-notice-test)
  set_tests_properties(lume-remake-daily-notice PROPERTIES TIMEOUT 15 LABELS "isolated;updates")
  add_executable(lume-settings-notice-test tests/unit/settings_notice_test.cpp
    apps/settings-shell/settings_notice.cpp apps/settings-shell/ui/settings_canvas.cpp)
  target_compile_definitions(lume-settings-notice-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(lume-settings-notice-test PRIVATE lume-widget-ui d2d1 dwrite comctl32 windowscodecs ole32)
  lume_enable_native_warnings(lume-settings-notice-test)
  add_test(NAME lume-settings-notice COMMAND lume-settings-notice-test "${CMAKE_BINARY_DIR}/notice-tests")
  set_tests_properties(lume-settings-notice PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE LABELS "isolated;account;updates")
  add_executable(lume-membership-dialog-test tests/unit/membership_dialog_test.cpp
    apps/settings-shell/membership_dialog.cpp apps/settings-shell/ui/settings_canvas.cpp
    vendor/qrcodegen/qrcodegen.cpp)
  target_compile_definitions(lume-membership-dialog-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(lume-membership-dialog-test PRIVATE lume-widget-ui d2d1 dwrite comctl32 windowscodecs dwmapi)
  lume_enable_native_warnings(lume-membership-dialog-test)
  add_test(NAME lume-membership-dialog COMMAND lume-membership-dialog-test "${CMAKE_BINARY_DIR}/membership-tests")
  set_tests_properties(lume-membership-dialog PROPERTIES TIMEOUT 25 RUN_SERIAL TRUE LABELS "isolated;account")
  if(LUME_BUILD_SETTINGS_SHELL_ONLY)
    add_executable(lume-clock-controller-test tests/unit/clock_controller_test.cpp)
    target_link_libraries(lume-clock-controller-test PRIVATE ${LUME_TIME_WIDGET_CORE_TARGET})
    lume_enable_native_warnings(lume-clock-controller-test)
    add_test(NAME lume-clock-controller-test COMMAND lume-clock-controller-test)
    add_executable(lume-json-settings-codec-test tests/unit/json_settings_codec_test.cpp)
    target_link_libraries(lume-json-settings-codec-test PRIVATE ${LUME_TIME_WIDGET_CORE_TARGET})
    lume_enable_native_warnings(lume-json-settings-codec-test)
    add_test(NAME lume-json-settings-codec-test COMMAND lume-json-settings-codec-test)
    add_executable(lume-widget-styles-test tests/unit/widget_styles_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/remake.rc")
    target_link_libraries(lume-widget-styles-test PRIVATE lume-settings-widget-runtime lume-settings-time-widget ole32)
    lume_enable_native_warnings(lume-widget-styles-test)
    add_test(NAME lume-widget-styles COMMAND lume-widget-styles-test)
    set_tests_properties(lume-widget-styles PROPERTIES TIMEOUT 75 RUN_SERIAL TRUE LABELS "isolated;widgets")
    foreach(part IN ITEMS metrics runtime view)
      add_executable(lume-performance-${part}-test tests/unit/performance_${part}_test.cpp)
      target_compile_definitions(lume-performance-${part}-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
      target_link_libraries(lume-performance-${part}-test PRIVATE lume-performance-view ole32)
      lume_enable_native_warnings(lume-performance-${part}-test)
      add_test(NAME lume-performance-${part} COMMAND lume-performance-${part}-test)
      set_tests_properties(lume-performance-${part} PROPERTIES TIMEOUT 90 LABELS "isolated;widgets")
    endforeach()
    add_executable(lume-widget-gallery-test tests/unit/widget_gallery_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/remake.rc"
      apps/settings-shell/wallpaper/wallpaper_panel.cpp
      apps/settings-shell/widgets/widget_gallery.cpp apps/settings-shell/widgets/widget_gallery_panel.cpp
      apps/settings-shell/widgets/widget_popover_glass.cpp apps/settings-shell/ui/settings_canvas.cpp
      apps/settings-shell/widgets/desktop_widget_page.cpp apps/settings-shell/ui/settings_rows.cpp
      apps/settings-shell/ui/choice_menu.cpp apps/settings-shell/widgets/widget_popover.cpp
      apps/settings-shell/widgets/widget_color_panel.cpp)
    target_link_libraries(lume-widget-gallery-test PRIVATE lume-settings-desktop-widgets lume-settings-time-widget
      lume-settings-menu-bar lume-settings-wallpaper lume-wallpaper-thumbnails lume-offscreen-liquid-glass lume-dynamic-island
      d2d1 dwrite dwmapi comctl32 comdlg32 windowscodecs ole32)
    lume_enable_native_warnings(lume-widget-gallery-test)
    add_test(NAME lume-widget-gallery COMMAND lume-widget-gallery-test "${CMAKE_BINARY_DIR}/widget-gallery-tests")
    set_tests_properties(lume-widget-gallery PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE LABELS "isolated;widgets;menu-bar")
    add_executable(lume-launchpad-fullscreen-test tests/unit/launchpad_fullscreen_test.cpp)
    target_compile_definitions(lume-launchpad-fullscreen-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(lume-launchpad-fullscreen-test PRIVATE lume-dock-runtime lume-menu-bar-runtime ole32)
    lume_enable_native_warnings(lume-launchpad-fullscreen-test)
    add_test(NAME lume-launchpad-fullscreen COMMAND lume-launchpad-fullscreen-test)
    set_tests_properties(lume-launchpad-fullscreen PROPERTIES TIMEOUT 35 RUN_SERIAL TRUE LABELS "isolated;dock")

    add_executable(lume-dock-window-test tests/unit/dock_window_test.cpp)
    target_compile_definitions(lume-dock-window-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(lume-dock-window-test PRIVATE lume-dock-runtime ole32)
    lume_enable_native_warnings(lume-dock-window-test)
    add_test(NAME lume-dock-artwork COMMAND lume-dock-window-test --artwork)
    add_test(NAME lume-dock-special-reflections COMMAND lume-dock-window-test --special-item-reflections-only)
    set_tests_properties(lume-dock-artwork lume-dock-special-reflections
      PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE LABELS "isolated;dock")

    add_executable(lume-wallpaper-screen-picker-test tests/unit/wallpaper_screen_picker_test.cpp
      apps/settings-shell/ui/settings_canvas.cpp apps/settings-shell/widgets/widget_popover_glass.cpp)
    target_compile_definitions(lume-wallpaper-screen-picker-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_link_libraries(lume-wallpaper-screen-picker-test PRIVATE lume-settings-wallpaper lume-widget-ui
      lume-offscreen-liquid-glass d2d1 dwrite comctl32 windowscodecs ole32 user32 gdi32)
    lume_enable_native_warnings(lume-wallpaper-screen-picker-test)
    add_test(NAME lume-wallpaper-screen-picker COMMAND lume-wallpaper-screen-picker-test)
    set_tests_properties(lume-wallpaper-screen-picker PROPERTIES TIMEOUT 20 LABELS "isolated;settings;wallpaper")

    add_executable(lume-wallpaper-settings-page-test tests/unit/wallpaper_settings_page_test.cpp
      apps/settings-shell/ui/settings_rows.cpp apps/settings-shell/ui/settings_canvas.cpp
      apps/settings-shell/ui/choice_menu.cpp apps/settings-shell/wallpaper/wallpaper_settings_page.cpp)
    target_compile_definitions(lume-wallpaper-settings-page-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_link_libraries(lume-wallpaper-settings-page-test PRIVATE lume-settings-wallpaper lume-wallpaper-thumbnails
      lume-widget-ui d2d1 dwrite comdlg32 comctl32 windowscodecs ole32 user32 gdi32)
    lume_enable_native_warnings(lume-wallpaper-settings-page-test)
    add_test(NAME lume-wallpaper-settings-page COMMAND lume-wallpaper-settings-page-test
      "${CMAKE_CURRENT_SOURCE_DIR}/apps/settings-shell/wallpaper/assets")
    set_tests_properties(lume-wallpaper-settings-page PROPERTIES TIMEOUT 30 LABELS "isolated;settings;wallpaper")

    add_executable(lume-remake-group-reset-test tests/unit/remake_group_reset_test.cpp
      apps/settings-shell/ui/settings_rows.cpp apps/settings-shell/ui/settings_canvas.cpp
      apps/settings-shell/ui/choice_menu.cpp apps/settings-shell/performance/performance_page.cpp)
    target_compile_definitions(lume-remake-group-reset-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_link_libraries(lume-remake-group-reset-test PRIVATE lume-user-storage lume-widget-ui d2d1 dwrite comdlg32 comctl32 user32 gdi32 shell32 ole32)
    lume_enable_native_warnings(lume-remake-group-reset-test)
    add_test(NAME lume-remake-group-reset COMMAND lume-remake-group-reset-test)
    set_tests_properties(lume-remake-group-reset PROPERTIES TIMEOUT 10 LABELS "isolated;settings")

    add_executable(lume-remake-context-menu-test tests/unit/remake_context_menu_test.cpp
      apps/settings-shell/ui/context_menu.cpp apps/settings-shell/ui/settings_canvas.cpp)
    target_compile_definitions(lume-remake-context-menu-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    target_link_libraries(lume-remake-context-menu-test PRIVATE lume-widget-ui lume-widget-material d2d1 dwrite dwmapi comctl32
      shell32 windowscodecs ole32 user32 gdi32 advapi32)
    lume_enable_native_warnings(lume-remake-context-menu-test)
    add_test(NAME lume-remake-context-menu COMMAND lume-remake-context-menu-test)
    set_tests_properties(lume-remake-context-menu PROPERTIES TIMEOUT 15 LABELS "isolated;settings" SKIP_RETURN_CODE 77)

    add_executable(lume-remake-desktop-widgets-test tests/unit/remake_desktop_widgets_test.cpp)
    target_link_libraries(lume-remake-desktop-widgets-test PRIVATE lume-settings-desktop-widgets)
    lume_enable_native_warnings(lume-remake-desktop-widgets-test)
    add_test(NAME lume-remake-desktop-widgets COMMAND lume-remake-desktop-widgets-test
      "${CMAKE_BINARY_DIR}/desktop-widget-tests")
    # Give the editor its own private desktop and input-method lifecycle.
    add_test(NAME lume-remake-todo-page COMMAND lume-remake-desktop-widgets-test
      "${CMAKE_BINARY_DIR}/desktop-widget-tests" --todo-page)
    set_tests_properties(lume-remake-desktop-widgets lume-remake-todo-page PROPERTIES TIMEOUT 30 LABELS "isolated;widgets"
      RUN_SERIAL TRUE SKIP_RETURN_CODE 77)


    add_executable(lume-remake-upgrade-profile-test tests/unit/remake_upgrade_profile_test.cpp
      apps/settings-shell/upgrade_profile.cpp)
    target_link_libraries(lume-remake-upgrade-profile-test PRIVATE lume-account-session lume-application-settings-session
      lume-settings-island lume-settings-dock lume-settings-taskbar lume-settings-desktop-widgets)
    target_compile_definitions(lume-remake-upgrade-profile-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    lume_enable_native_warnings(lume-remake-upgrade-profile-test)
    target_link_libraries(lume-remake-upgrade-profile-test PRIVATE lume-desktop-icons-core lume-menu-bar-core)
    add_executable(lume-remake-upgrade-startup-test tests/unit/remake_upgrade_startup_test.cpp
      apps/settings-shell/upgrade_startup.cpp)
    target_link_libraries(lume-remake-upgrade-startup-test PRIVATE lume-application-settings-session)
    target_compile_definitions(lume-remake-upgrade-startup-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    lume_enable_native_warnings(lume-remake-upgrade-startup-test)
    add_test(NAME lume-remake-upgrade-startup COMMAND lume-remake-upgrade-startup-test)
    set_tests_properties(lume-remake-upgrade-startup PROPERTIES TIMEOUT 15 LABELS "isolated;settings;upgrade")
    file(REAL_PATH "${CMAKE_BINARY_DIR}" lume_upgrade_fixture_root)
    add_test(NAME lume-remake-upgrade-profile COMMAND lume-remake-upgrade-profile-test
      "${lume_upgrade_fixture_root}/upgrade-profile-fixtures")
    set_tests_properties(lume-remake-upgrade-profile PROPERTIES TIMEOUT 120 LABELS "isolated;settings;upgrade")

    add_executable(lume-remake-user-storage-test tests/unit/remake_user_storage_test.cpp)
    target_compile_definitions(lume-remake-user-storage-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(lume-remake-user-storage-test PRIVATE lume-user-storage)
    lume_enable_native_warnings(lume-remake-user-storage-test)
    add_test(NAME lume-remake-user-storage COMMAND lume-remake-user-storage-test)
    set_tests_properties(lume-remake-user-storage PROPERTIES TIMEOUT 60 LABELS "isolated;settings;upgrade")

    add_executable(lume-local-settings-file-store-test tests/unit/local_settings_file_store_test.cpp)
    target_compile_definitions(lume-local-settings-file-store-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(lume-local-settings-file-store-test PRIVATE lume-widget-platform lume-settings-time-widget-core)
    lume_enable_native_warnings(lume-local-settings-file-store-test)
    add_test(NAME lume-local-settings-file-store-test COMMAND lume-local-settings-file-store-test)
    set_tests_properties(lume-local-settings-file-store-test PROPERTIES TIMEOUT 60 LABELS "isolated;settings;upgrade")

    add_executable(lume-installer-shutdown-test tests/unit/installer_shutdown_test.cpp)
    target_link_libraries(lume-installer-shutdown-test PRIVATE lume-installer-shutdown shell32)
    target_compile_definitions(lume-installer-shutdown-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    lume_enable_native_warnings(lume-installer-shutdown-test)
    add_dependencies(lume-installer-shutdown-test LumeSetupShutdown)
    add_test(NAME lume-installer-shutdown-test COMMAND lume-installer-shutdown-test "$<TARGET_FILE:LumeSetupShutdown>")
    set_tests_properties(lume-installer-shutdown-test PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)

    add_executable(lume-remake-time-widget-test tests/unit/remake_time_widget_controller_test.cpp)
    target_compile_definitions(lume-remake-time-widget-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
      _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(lume-remake-time-widget-test PRIVATE lume-settings-time-widget)
    lume_enable_native_warnings(lume-remake-time-widget-test)
    add_test(NAME lume-remake-time-widget COMMAND lume-remake-time-widget-test)
    set_tests_properties(lume-remake-time-widget PROPERTIES TIMEOUT 20 LABELS "isolated;widgets" RUN_SERIAL TRUE)
  endif()
  foreach(suite IN ITEMS dock taskbar)
    add_executable(lume-remake-${suite}-test tests/unit/remake_${suite}_controller_test.cpp)
    target_link_libraries(lume-remake-${suite}-test PRIVATE lume-settings-${suite})
    lume_enable_native_warnings(lume-remake-${suite}-test)
    add_test(NAME lume-remake-${suite} COMMAND lume-remake-${suite}-test)
    set_tests_properties(lume-remake-${suite} PROPERTIES TIMEOUT 30 LABELS "isolated;${suite}")
  endforeach()
  add_executable(lume-island-anchor-test tests/unit/island_anchor_test.cpp)
  add_executable(lume-domestic-player-test tests/unit/domestic_player_test.cpp)
  add_executable(lume-player-probe EXCLUDE_FROM_ALL tests/tools/system_media_probe.cpp)
  foreach(target IN ITEMS lume-domestic-player-test lume-player-probe)
    target_compile_definitions(${target} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(${target} PRIVATE lume-dynamic-island)
    lume_enable_native_warnings(${target})
  endforeach()
  add_test(NAME lume-domestic-player COMMAND lume-domestic-player-test)
  set_tests_properties(lume-domestic-player PROPERTIES TIMEOUT 15 LABELS "isolated;music")
  target_compile_definitions(lume-island-anchor-test PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_link_libraries(lume-island-anchor-test PRIVATE lume-dynamic-island ole32 gdiplus)
  lume_enable_native_warnings(lume-island-anchor-test)
  add_test(NAME lume-island-anchor-test COMMAND lume-island-anchor-test)
  set_tests_properties(lume-island-anchor-test PROPERTIES TIMEOUT 25 LABELS "isolated;dynamic-island" RUN_SERIAL TRUE SKIP_RETURN_CODE 77)
  add_executable(lume-remake-materials-test tests/unit/remake_material_settings_test.cpp
    apps/settings-shell/material/material_page.cpp apps/settings-shell/ui/settings_rows.cpp
    apps/settings-shell/ui/settings_canvas.cpp apps/settings-shell/ui/choice_menu.cpp)
  target_link_libraries(lume-remake-materials-test PRIVATE lume-settings-materials d2d1 dwrite comdlg32 comctl32)
  lume_enable_native_warnings(lume-remake-materials-test)
  add_test(NAME lume-remake-materials COMMAND lume-remake-materials-test "${CMAKE_BINARY_DIR}/material-tests")
  set_tests_properties(lume-remake-materials PROPERTIES TIMEOUT 45 LABELS "isolated;material")
  add_executable(lume-remake-island-test tests/unit/remake_island_controller_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/remake.rc")
  target_link_libraries(lume-remake-island-test PRIVATE lume-settings-island ole32 user32)
  lume_enable_native_warnings(lume-remake-island-test)
  add_test(NAME lume-remake-island COMMAND lume-remake-island-test "${CMAKE_BINARY_DIR}/island-tests")
  set_tests_properties(lume-remake-island PROPERTIES TIMEOUT 35 LABELS "isolated;dynamic-island" RUN_SERIAL TRUE)
  if(LUME_BUILD_SETTINGS_SHELL_ONLY)
    # Only the shared session tests parse the legacy host's text commands.
    add_library(lume-test-page-commands STATIC core/ui/page_bridge.cpp core/weather/weather.cpp)
    target_link_libraries(lume-test-page-commands PUBLIC lume-widget-core lume-dock-core)
    lume_enable_native_warnings(lume-test-page-commands)
    foreach(suite IN ITEMS tools-session notification-session reminder-scheduler notification-receiver notification-audio shape-mask)
      string(REPLACE "-" "_" source "${suite}")
      set(target "lume-island-${suite}-test")
      add_executable(${target} "tests/unit/island_${source}_test.cpp")
      if(suite STREQUAL "shape-mask")
        target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
      else()
        target_link_libraries(${target} PRIVATE lume-settings-island lume-test-page-commands ole32 gdiplus)
      endif()
      lume_enable_native_warnings(${target})
      if(suite STREQUAL "notification-audio")
        add_dependencies(${target} lume-remake-notification-assets)
        add_test(NAME ${target} COMMAND ${target} "${CMAKE_BINARY_DIR}/ui/assets/notifications/off-work-squidward.wav")
      else()
        add_test(NAME ${target} COMMAND ${target})
      endif()
      set_tests_properties(${target} PROPERTIES TIMEOUT 30 LABELS "isolated;dynamic-island" RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME lume-island-notification-activation-test COMMAND lume-island-notification-receiver-test --tray-activation)
    set_tests_properties(lume-island-notification-activation-test PROPERTIES TIMEOUT 15 LABELS "isolated;dynamic-island" RUN_SERIAL TRUE)
    add_executable(lume-island-universal-notifications-test tests/unit/island_universal_notifications_test.cpp)
    target_link_libraries(lume-island-universal-notifications-test PRIVATE lume-settings-island ole32 gdiplus)
    lume_enable_native_warnings(lume-island-universal-notifications-test)
    add_test(NAME lume-island-universal-notifications COMMAND lume-island-universal-notifications-test)
    set_tests_properties(lume-island-universal-notifications PROPERTIES TIMEOUT 20 LABELS "isolated;dynamic-island")
  endif()
  if(TARGET lume-application-settings-session-test)
    add_test(NAME lume-remake-startup-preferences COMMAND lume-application-settings-session-test --startup-isolation-only)
  endif()
  add_executable(lume-remake-loopback-test tests/unit/remake_loopback_test.cpp apps/settings-shell/login_loopback.cpp)
  target_link_libraries(lume-remake-loopback-test PRIVATE lume-account-session ws2_32 user32)
  lume_enable_native_warnings(lume-remake-loopback-test)
  add_test(NAME lume-remake-loopback COMMAND lume-remake-loopback-test)
  set_tests_properties(lume-remake-loopback PROPERTIES TIMEOUT 20)
endif()
