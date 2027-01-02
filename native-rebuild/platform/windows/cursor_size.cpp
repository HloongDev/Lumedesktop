#include "platform/windows/cursor_size.h"
#include "platform/windows/cursor_artwork.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <string_view>
#include <vector>

namespace lume::platform::windows {
namespace {

struct SystemCursor {
    std::wstring_view role;
    DWORD id;
};

constexpr std::array<SystemCursor, 17> SystemCursors{{
    {L"Arrow", 32512}, {L"Help", 32651}, {L"AppStarting", 32650},
    {L"Wait", 32514}, {L"Crosshair", 32515}, {L"IBeam", 32513},
    {L"NWPen", 32631}, {L"No", 32648}, {L"SizeNS", 32645},
    {L"SizeWE", 32644}, {L"SizeNWSE", 32642}, {L"SizeNESW", 32643},
    {L"SizeAll", 32646}, {L"UpArrow", 32516}, {L"Hand", 32649},
    {L"Pin", 32671}, {L"Person", 32672}
}};

struct LoadedCursor {
    DWORD id = 0;
    HCURSOR cursor = nullptr;

    LoadedCursor(DWORD systemId, HCURSOR loaded) : id(systemId), cursor(loaded) {}
    LoadedCursor(const LoadedCursor&) = delete;
    LoadedCursor& operator=(const LoadedCursor&) = delete;
    LoadedCursor(LoadedCursor&& other) noexcept : id(other.id), cursor(other.cursor) {
        other.cursor = nullptr;
    }
    ~LoadedCursor() {
        if (cursor) DestroyCursor(cursor);
    }
};

} // namespace

bool ApplyCursorSize(const std::vector<CursorSizeMapping>& mappings, unsigned size) noexcept {
    if (mappings.empty() || mappings.size() > SystemCursors.size() || size == 0 || size > 256)
        return false;
    try {
        std::vector<LoadedCursor> cursors;
        cursors.reserve(mappings.size());
        for (const auto& mapping : mappings) {
            const auto system = std::find_if(SystemCursors.begin(), SystemCursors.end(),
                [&](const SystemCursor& cursor) { return cursor.role == mapping.role; });
            if (system == SystemCursors.end() ||
                std::any_of(cursors.begin(), cursors.end(),
                    [&](const LoadedCursor& cursor) { return cursor.id == system->id; }))
                return false;
            HCURSOR cursor = nullptr;
            if (mapping.file.empty()) {
                const auto shared = LoadCursorW(nullptr, MAKEINTRESOURCEW(system->id));
                cursor = static_cast<HCURSOR>(CopyImage(shared, IMAGE_CURSOR,
                    static_cast<int>(size), static_cast<int>(size), 0));
            } else {
                cursor = static_cast<HCURSOR>(LoadImageW(nullptr, mapping.file.c_str(),
                    IMAGE_CURSOR, static_cast<int>(size), static_cast<int>(size), LR_LOADFROMFILE));
            }
            if (!cursor) return false;
            cursors.emplace_back(system->id, cursor);
            if (mapping.normalize && !mapping.file.empty()) {
                // If Windows cannot decode the artwork, retain the original
                // loaded handle (including its animation) rather than flatten it.
                if (auto fitted = artwork::Fit(mapping.file, cursor, static_cast<int>(size), mapping.role == L"Arrow")) {
                    DestroyCursor(cursor);
                    cursors.back().cursor = fitted;
                }
            }
        }

        // Preloading every handle keeps a missing or invalid cursor file from
        // changing any role. The caller owns rollback if a system call fails.
        for (auto& loaded : cursors) {
            if (!SetSystemCursor(loaded.cursor, loaded.id)) return false;
            loaded.cursor = nullptr;
        }
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace lume::platform::windows
