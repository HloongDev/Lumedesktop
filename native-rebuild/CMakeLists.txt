cmake_minimum_required(VERSION 3.25)
project(LumeDesktopModules VERSION 1.2.1 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "Use the MSVC toolchain and the Windows SDK.")
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_options(/utf-8 /EHsc /bigobj /Zc:__cplusplus)
add_compile_definitions(_CRT_SECURE_NO_WARNINGS UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
                        _WIN32_WINNT=0x0A00 WINVER=0x0A00)

file(GLOB_RECURSE core_sources CONFIGURE_DEPENDS core/*.cpp)
file(GLOB_RECURSE windows_sources CONFIGURE_DEPENDS platform/windows/*.cpp)
add_library(lume-core STATIC ${core_sources})
target_include_directories(lume-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(lume-core PUBLIC cxx_std_17)

add_library(lume-windows STATIC ${windows_sources})
target_link_libraries(lume-windows PUBLIC lume-core PRIVATE
    user32 gdi32 d2d1 dwrite dwmapi windowscodecs gdiplus comctl32 shell32
    ole32 oleaut32 uuid shlwapi advapi32 d3d11 d3dcompiler dxgi dbghelp
    propsys comdlg32 uxtheme winmm runtimeobject powrprof pdh version iphlpapi wlanapi imm32 dxva2 wbemuuid shcore
)

include(CTest)
if(BUILD_TESTING)
    file(GLOB module_tests CONFIGURE_DEPENDS tests/unit/*_test.cpp)
    foreach(source IN LISTS module_tests)
        get_filename_component(test_name "${source}" NAME_WE)
        add_executable(${test_name} "${source}")
        target_link_libraries(${test_name} PRIVATE lume-windows)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()
endif()
