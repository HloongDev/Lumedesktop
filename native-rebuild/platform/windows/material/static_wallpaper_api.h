#pragma once
#include <windows.h>
#include <cstdint>

// Optional extension to material_api.h. The shell owns the top-down opaque
// BGRA pixels for the duration of the synchronous callback only.
struct LumeMaterialWallpaper {
    HWND host;
    std::uint64_t generation;
    unsigned width, height;
    int canvasWidth, canvasHeight;
    const std::uint32_t* pixels;
};
using LumeMaterialWallpaperSink = void (__cdecl*)(void*, const LumeMaterialWallpaper*);
using LumeMaterialWallpaperProvider = void (__cdecl*)(void*, LumeMaterialWallpaperSink);
using LumeMaterialSetWallpaperProviderFn = void (__cdecl*)(LumeMaterialWallpaperProvider);
