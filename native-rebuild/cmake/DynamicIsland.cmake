configure_file(platform/windows/dynamic_island/LumeMusic.NOTICE "${CMAKE_BINARY_DIR}/LumeMusic.NOTICE" COPYONLY)
add_library(lume-dynamic-island STATIC
  core/dynamic_island/island_model.cpp
  apps/shell/dynamic_island_session.cpp
  apps/shell/island_unread_messages.cpp
  apps/shell/island_notification_preferences.cpp
  apps/shell/island_tools_preferences.cpp
  apps/shell/island_reminder_scheduler.cpp
  platform/windows/dynamic_island/notification_receiver.cpp
  platform/windows/dynamic_island/remote_message_receiver.cpp
  platform/windows/dynamic_island/notification_icon.cpp
  platform/windows/dynamic_island/notification_audio.cpp
  platform/windows/dynamic_island/island_desktop_cards.cpp
  platform/windows/dynamic_island/island_window.cpp
  platform/windows/dynamic_island/island_tools_data.cpp
  platform/windows/dynamic_island/compact_widgets.cpp
  platform/windows/dynamic_island/island_preview.cpp
  platform/windows/dynamic_island/system_media_session.cpp
  platform/windows/dynamic_island/domestic_player.cpp
  platform/windows/dynamic_island/netease_transport.cpp
  platform/windows/dynamic_island/netease_artwork.cpp
  platform/windows/dynamic_island/player_position.cpp)
target_sources(lume-dynamic-island INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/platform/windows/dynamic_island/island_assets.rc")
target_include_directories(lume-dynamic-island PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(lume-dynamic-island PRIVATE ${CMAKE_BINARY_DIR})
add_dependencies(lume-dynamic-island lume-material-dll)
target_compile_definitions(lume-dynamic-island PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_link_libraries(lume-dynamic-island PUBLIC lume-widget-core lume-widget-platform
  lume-widget-ui lume-widget-material lume-performance-runtime lume-performance-view lume-file-shelf
  PRIVATE lume-native-clock lume-native-calendar user32 gdi32 gdiplus windowscodecs crypt32 runtimeobject shell32 dwmapi ole32 oleaut32 uuid oleacc winsqlite3 uiautomationcore d3d11 winmm winhttp)
if(NOT LUME_BUILD_SETTINGS_SHELL_ONLY)
  # Preserve the desktop target's transitive dependencies for existing callers.
  target_link_libraries(lume-dynamic-island PUBLIC lume-core lume-platform-windows
    lume-native-calendar lume-organizer-view)
endif()
lume_enable_native_warnings(lume-dynamic-island)
