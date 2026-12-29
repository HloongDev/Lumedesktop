#pragma once
#include "core/dock/dock_model.h"
#include "platform/windows/material/widget_material_runtime.h"
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {
struct LaunchpadPorts {
    std::function<std::vector<dock::Entry>()> entries;  // desktop and added items, arranged
    std::function<std::vector<dock::Entry>(const std::vector<dock::Entry>&, const std::string& query)> filter;
    std::function<std::shared_ptr<const WidgetBitmap>(const std::string& path)> icon;
    std::function<void(const dock::Entry&)> open;
    std::function<void(const dock::Entry&, POINT screen)> context;
    std::function<void(POINT screen)> add;
    std::function<void()> visibility;  // shown or hidden
    // Collection sub-page: back to the flat grid, rename the open collection,
    // and accept files dropped on a collection tile / into the open collection.
    std::function<void()> back;
    std::function<void(const std::string& id, const std::string& title)> rename;
    std::function<bool(const std::vector<std::string>&, const std::string&)> dropIntoCollection;
    std::function<bool(const std::vector<std::string>&)> dropPaths;
    std::function<bool(const dock::Entry&, const std::string&)> moveIntoCollection;
    // Drag an item out of the open collection: remove it from the collection
    // and return to the flat grid.
    std::function<bool(const dock::Entry&)> removeFromCollection;
    // The full arrangement (paths) after a drag; only offered without a search.
    std::function<void(std::vector<std::string>)> arrange;
    // A dragged item over the screen point outside the panel (the Dock): returns
    // true when it would be accepted there; drop commits it, leave cancels.
    std::function<bool(POINT screen)> dragOutside;
    std::function<bool(const dock::Entry&, POINT screen)> dropOutside;
    std::function<void()> leaveOutside;
    std::function<void(POINT screen)> backgroundContext;
    // The maximize button toggled the full-screen launchpad (persist it).
    std::function<void(bool maximized)> maximized;
    // The user dragged, resized, or reset the classic floating launchpad (persist it).
    std::function<void(const dock::LaunchpadCustomBounds& bounds, bool resetScale)> boundsChanged;
    // An explicit shell image-list update invalidates existing file icons too.
    std::function<void()> refreshIcons;
    std::function<void()> pageChanged;
    // The out-of-process Shell menu owns activation until its asynchronous reply.
    std::function<bool()> shellMenuPending;
    // Visual-only progress for the originating Dock; visibility remains owned
    // by the ordinary callback until the launchpad fully closes.
    std::function<void(BYTE)> returnOpacity;
};
// A fullscreen paged grid with a native search box. It springs open
// from the Dock and fades out on close. Items can be dragged to rearrange,
// turning pages at the grid edges. It is an activated window: it closes on
// Escape or when another program activates.
class LaunchpadWindow final {
public:
    static constexpr float CornerRadius = 32, PreferredWidth = 900, PreferredHeight = 540;
    enum ResizeEdge : unsigned {
        ResizeNone = 0,
        ResizeLeft = 1,
        ResizeRight = 2,
        ResizeTop = 4,
        ResizeBottom = 8
    };
    static constexpr float ResizeRimBand = 9.f, ResizeCornerBand = 22.f;
    struct Layout {
        float width = 0, height = 0;
        int columns = 7, rows = 3;
        bool dots = true;
        float iconSide = 52;
        WidgetRect panel, search, add, grid, previous, next, page, back, maximize;
    };
    enum class HitKind { None, Item, Add, Previous, Next, Back, Maximize, Page };
    struct HitResult {
        HitKind kind = HitKind::None;
        int index = -1;
    };
    enum class Presentation { Launchpad, CollectionPopup };
    LaunchpadWindow(HINSTANCE, LaunchpadPorts, Presentation = Presentation::Launchpad);
    ~LaunchpadWindow();
    bool Show(RECT dock, bool frosted, dock::Edge edge = dock::Edge::Bottom, bool transparent = false, bool acrylic = false);
    // Prepare the hidden window and inventory. Show owns the drawing surfaces
    // and material, which are released after the panel stays closed.
    bool Prepare(RECT dock, bool frosted, dock::Edge edge = dock::Edge::Bottom, bool transparent = false, bool acrylic = false);
    // Animated close; Visible() is false immediately.
    void Hide();
    bool Visible() const;
    // Re-reads entries, keeping the query and clamping the page.
    void Refresh();
    void SetFrosted(bool);
    void SetMaterial(bool frosted, bool transparent, bool acrylic = false);
    bool SetAppearance(int panelScale,int iconScale);
    bool SetCustomBounds(const dock::LaunchpadCustomBounds&);
    dock::LaunchpadCustomBounds CustomBounds() const;
    // Maximized, the launchpad uses the entire monitor, including the Dock area.
    bool SetMaximized(bool);
    bool Maximized() const;
    // True only while the visible grid or its closing animation covers the screen.
    bool CoversScreen() const;
    bool Paint();
    // Re-renders now, or once the open/close animation settles.
    void Invalidate();
    void RefreshLanguage();
    void Stop();
    HWND Handle() const;
    HWND SearchHandle() const;
    HWND ResetHandle() const;
    WidgetMaterialState MaterialState() const;
    // Empty id returns to the flat grid. An expanded launchpad collection has
    // its own search query at the top and its title at the bottom.
    void SetCollection(std::string id, std::string title);
    // Rename a collection tile in the flat grid, or the open collection. The
    // native edit is positioned over the tile label for a flat entry.
    void BeginRename(std::string id, std::string title);
    int Page() const;
    int Pages() const;
    std::vector<dock::Entry> PageEntries() const;
    // Keep the departing page's icons cached while the two grids slide.
    std::vector<dock::Entry> IconEntries() const;
    void Turn(int delta);
    // Testing: true while the open/close or item springs are moving.
    bool Animating() const;
    // Testing: opening progress (0 closed, 1 open).
    float Presence() const;
    float CollectionPresence() const;
    WidgetRect CollectionBounds() const;
    // Testing: retained foreground pixels, without capturing the user's desktop
    // or claiming that the separate glass surface is part of the snapshot.
    WidgetBitmap ContentSnapshot() const;
    // Testing: skip to the end of running animations.
    void Settle();
    static constexpr int MaximizedRows = 5;
    // Support both the classic floating panel and fullscreen launchpad.
    static constexpr bool FullScreenOnly = false;
    // Expose the top-right maximize / restore control in the launchpad header.
    static constexpr bool MaximizeAvailable = true;
    static Layout LayoutFor(float width, float height, bool collection = false,int iconScale = 100, bool maximized = false);
    static Layout PopupLayoutFor(float width, float height);
    static Layout MaximizedLayoutFor(RECT screen, unsigned dpi,
                                    bool collection = false, int iconScale = 100);
    static WidgetRect Cell(const Layout&, int index);
    static WidgetRect PagerDot(const Layout&, int page, int pages, int targetPage);
    static HitResult Hit(const Layout&, std::size_t itemsOnPage, int page, int pages, float x, float y,
                         bool collection = false);
    static unsigned ResizeEdgesAt(float width, float height, float x, float y, bool resizable = true);
    static RECT ResizePanelRect(const RECT& start, unsigned edges, LONG dx, LONG dy,
                                const RECT& work, unsigned dpi);
    static RECT MovePanelRect(const RECT& start, LONG dx, LONG dy, const RECT& work, unsigned dpi);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace lume::platform::windows
