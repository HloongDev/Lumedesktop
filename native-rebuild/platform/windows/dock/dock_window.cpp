#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/dock/dock_text.h"
#include "platform/windows/widget_ui/widget_corner.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/dock_reflection.h"
#include "platform/windows/dock/dock_desktop_layer.h"
#include "platform/windows/dock/dock_popup_bounds.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/text_fit.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "core/window/screen_fit.h"
#include "core/ui/motion.h"
#include "platform/windows/dock/dock_slots.h"
#include "platform/windows/dock/dock_animation_targets.h"
#include "platform/windows/dock/dock_sources.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace lume::platform::windows {
namespace {
constexpr const wchar_t* IconClass = lume::window_ids::DockIconsClass;
constexpr const wchar_t* BarClass = lume::window_ids::DockBarClass;
constexpr wchar_t GhostClass[] = L"LumeNativeDockDragIcon", PreviewClass[] = L"LumeNativeDockPreview";
constexpr UINT_PTR PreviewTimer = 0x7c3;
constexpr UINT PreviewHoverDelayMs = 500;
constexpr UINT_PTR PreviewLeaveTimer = 0x7c4;
constexpr UINT_PTR PreviewCloseTimer = 0x7c5;
constexpr UINT FrameMessage = WM_APP + 0x7c1;
constexpr UINT PaintMessage = WM_APP + 0x7c3;
constexpr double MinFrameInterval = 1.0 / 90.0;
constexpr int DragThreshold = 5;
constexpr float DragLift = 12, DragScale = 1.12f;
constexpr double RecycleAbsorbSeconds = .210, RecycleSettleSeconds = .200, RecycleStillSeconds = .150;
constexpr std::uint32_t RecycleAccent = 0x9ee5ff;
// A dragged icon this far (DIPs) beyond the glass is removed when released.
constexpr float RemoveDistance = 36;
// A minimized window's thumbnail: at most this share of the icon height, and
// its program's icon as a badge on the lower-right corner.
constexpr float ThumbnailHeight = .82f, BadgeSize = .44f;
float ItemWidth(const dock::Item& item) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    return DockWindow::IconSize;
}
float ItemWidth(const dock::Item& item, float scale) {
    if (item.kind == dock::Kind::Separator) return 1.f;
    return DockWindow::IconSize * scale;
}
using dock::Movable;
using dock::Removable;
const auto Key = dock::MotionKey;
void LaunchpadGlyph(WidgetCanvas& canvas, WidgetRect r) {
    const float cell = r.width * .2f, gap = (r.width - 3 * cell) / 4;
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            canvas.Rounded({r.x + gap + column * (cell + gap), r.y + gap + row * (cell + gap), cell, cell},
                           cell * .3f, 0xffffff, .92f);
}
void StartGlyph(WidgetCanvas& canvas, WidgetRect r) {
    const float tile = r.width * .374f, gap = r.width * .035f;
    const float inset = (r.width - 2 * tile - gap) / 2;
    constexpr std::uint32_t blues[2][2]{{0x32b9f4, 0x169de8}, {0x168ee0, 0x0878d5}};
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 2; ++column)
            canvas.Rounded({r.x + inset + column * (tile + gap), r.y + inset + row * (tile + gap), tile, tile},
                           0, blues[row][column]);
}
// Control center, drawn like the launchpad glyph: two white sliders whose
// knobs sit at opposite ends, on the Dock itself without a tile.
void ControlCenterGlyph(WidgetCanvas& canvas, WidgetRect r) {
    const float w = r.width * .74f, track = r.width * .23f, x = r.x + (r.width - w) / 2, knob = track * .72f, inset = (track - knob) / 2;
    const float top = r.y + r.height * .2f, bottom = r.y + r.height * .57f;
    canvas.Rounded({x, top, w, track}, track / 2, 0xffffff, .92f);
    canvas.Ellipse({x + inset, top + inset, knob, knob}, 0x1b1c20, .85f);
    canvas.Rounded({x, bottom, w, track}, track / 2, 0xffffff, .92f);
    canvas.Ellipse({x + w - track + inset, bottom + inset, knob, knob}, 0x1b1c20, .85f);
}
void NotificationAreaGlyph(WidgetCanvas& canvas, WidgetRect r) {
    // Preserve the white mark from ui/assets/dock/system-tray.png without its tile.
    const float sx = r.width * 1.4f / 256.f, sy = r.height * 1.4f / 256.f;
    const float x = r.x + r.width / 2 - 128.f * sx;
    const float y = r.y + r.height / 2 - 131.f * sy;
    for (const float center : {78.f, 128.f, 178.f})
        canvas.Ellipse({x + (center - 16.f) * sx, y + 78.f * sy, 32.f * sx, 32.f * sy},
                       0xffffff, .92f);
    canvas.Polyline({x + 69.f * sx, y + 134.f * sy,
                     x + 128.f * sx, y + 172.f * sy,
                     x + 187.f * sx, y + 134.f * sy}, 0xffffff, .92f, 24.f * sx);
}
}  // namespace

float DockWindow::Width(const std::vector<dock::Item>& items, float spacing) {
    float width = Padding * 2;
    for (std::size_t i = 0; i < items.size(); ++i) width += ItemWidth(items[i]) + (i ? spacing : 0.f);
    return width;
}
WidgetRect DockWindow::Slot(const std::vector<dock::Item>& items, std::size_t index, float spacing) {
    float x = Padding;
    for (std::size_t i = 0; i < index && i < items.size(); ++i) x += ItemWidth(items[i]) + spacing;
    return {x, BarHeight - IconBottom - IconSize, index < items.size() ? ItemWidth(items[index]) : 0.f, IconSize};
}
std::size_t DockWindow::Hit(const std::vector<dock::Item>& items, float x, float y) {
    if (y < 0 || y >= BarHeight) return None;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].kind == dock::Kind::Separator) continue;
        const auto slot = Slot(items, i);
        if (x >= slot.x - Gap / 2 && x < slot.x + slot.width + Gap / 2) return i;
    }
    return None;
}
float DockWindow::Magnification(float distance, float spacing) {
    const float t = distance / (IconSize + spacing) / Reach;
    if (t >= 1) return 1;
    const float falloff = (1 - t * t) * (1 - t * t);
    return 1 + (MaxScale - 1) * falloff;
}
std::size_t DockWindow::DropSlot(const std::vector<dock::Item>& items, float x, std::size_t skip, float spacing) {
    // Count the other pinned items whose centre lies left of x; before the
    // first pinned item (over the launchpad or Lume) the slot is 0.
    std::size_t slot = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (i == skip || items[i].kind != dock::Kind::Pinned) continue;
        const auto r = Slot(items, i, spacing);
        if (r.x + r.width / 2 < x) ++slot;
    }
    return slot;
}

struct DockWindow::Impl {
    struct Motion { DockSpring scale{1, 0}, offset, lift; };
    HINSTANCE instance;
    DockWindowPorts ports;
    HWND icons = nullptr, bar = nullptr;
    unsigned dpi = 96;
    bool frosted = false, visible = false, hovering = false, reducedMotion = false;
    bool hiddenByLaunchpad = false, warmingLaunchpadReturn = false;
    BYTE launchpadReturnOpacity = 0;
    BYTE LayerOpacity() const { return hiddenByLaunchpad ? launchpadReturnOpacity : 255; }
    ui::MotionValue launchpadReturnTint{0};
    bool paintPending=false;
    DockAppearance look;
    unsigned monitorDpi = 96;  // dpi is this times the icon scale
    // Reflections cached per icon bitmap (keyed by identity, dropped with it).
    std::map<const WidgetBitmap*, std::pair<std::weak_ptr<const WidgetBitmap>, std::shared_ptr<const WidgetBitmap>>> mirrors;
    struct GlyphKey {
        dock::Kind kind{};
        dock::Edge edge{};
        unsigned pixels = 0;
        bool operator<(const GlyphKey& other) const {
            if (kind != other.kind)
                return static_cast<int>(kind) < static_cast<int>(other.kind);
            if (edge != other.edge)
                return static_cast<int>(edge) < static_cast<int>(other.edge);
            return pixels < other.pixels;
        }
    };
    std::map<GlyphKey, std::shared_ptr<const WidgetBitmap>> glyphs;
    HWND preview = nullptr;
    struct PreviewSource {
        dock::ProgramWindow info;
        DWORD process = 0, thread = 0;
        HWND Handle() const { return reinterpret_cast<HWND>(info.handle); }
        bool Alive() const {
            DWORD pid = 0;
            return thread && GetWindowThreadProcessId(Handle(), &pid) == thread &&
                   pid == process && IsWindowVisible(Handle());
        }
    };
    enum class PreviewAction { None, Focus, Close, Previous, Next };
    struct PreviewTarget {
        PreviewAction action = PreviewAction::None;
        std::uint64_t window = 0;
        bool operator==(const PreviewTarget& other) const {
            return action == other.action && window == other.window;
        }
    };
    struct PreviewCard {
        std::uint64_t window = 0;
        std::wstring title, caption;
        WidgetRect card{}, image{};
        RECT bounds{}, imageRect{}, close{};
        std::shared_ptr<const WidgetBitmap> snapshot;
        HTHUMBNAIL thumbnail = nullptr;
    };
    std::vector<PreviewCard> previewCards;
    std::vector<PreviewSource> previewWindows;
    std::size_t pendingPreview = None, previewIndex = None, previewPage = 0, previewPageSize = 1;
    PreviewTarget previewPressed, previewHot;
    RECT previousPage{}, nextPage{};
    float previewWidth = 0, previewHeight = 0;
    unsigned closeChecks = 0;
    static constexpr float PageGutter = 24.f, ImageInset = 8.f, ImageTop = 40.f;
    std::vector<std::string> runningOrder;
    std::unique_ptr<WidgetCanvas> previewCanvas;
    WidgetBitmap previewBitmap;
    LayeredSurface previewSurface;
    POINT previewOrigin{};
    double previewSlideStart = 0;
    // Published positions for the minimize animation (dock_slots.h).
    HANDLE slotsMapping = nullptr;
    dock_slots::Table* slots = nullptr;
    dock_animation::Publisher animationTargets;
    std::vector<std::vector<ULONGLONG>> collectionProgramKeys;
    RECT AnimationRect(std::size_t index) {
        const auto window = items[index].window;
        const auto thumb = thumbnails.find(window);
        return ScreenRect(window ? WindowBox(index, thumb == thumbnails.end() ? SIZE{1,1} : thumb->second.source)
                                 : IconRect(index));
    }
    void PublishAnimationTargets() {
        if (!look.animation) { animationTargets.Reset(); return; }
        dock_animation::Targets table{};
        table.bar = HandleToLong(bar);
        table.icons = HandleToLong(icons);
        table.edge = static_cast<LONG>(look.edge);
        if (visible && !hiddenByLaunchpad && !desktopLayer.Covered() && layoutX.size() == items.size()) {
            auto add = [&](LONG kind, ULONGLONG key, RECT r, LONG area = 0) {
                if (key && table.count < dock_animation::Capacity)
                    table.slots[table.count++] = {kind, area, key, r.left, r.top, r.right, r.bottom};
            };
            // Keep visible running icons first even if a very large collection fills the table.
            for (auto kind : {dock::Kind::Running, dock::Kind::Window, dock::Kind::Pinned, dock::Kind::Lume, dock::Kind::Collection}) {
                for (std::size_t i = 0; i < items.size(); ++i) {
                    const auto& item = items[i];
                    if (item.kind != kind) continue;
                    const RECT r = AnimationRect(i);
                    const LONG area = kind == dock::Kind::Running || kind == dock::Kind::Window ? dock_animation::RunningArea : 0;
                    if (kind == dock::Kind::Collection) {
                        for (const auto hwnd : item.animationWindows) add(dock_animation::CollectionWindow, hwnd, r);
                        for (const auto key : collectionProgramKeys[i]) add(dock_animation::CollectionProgram, key, r);
                        continue;
                    }
                    for (const auto window : item.animationWindows) add(dock_slots::WindowSlot, window, r, area);
                    if (item.window && item.animationWindows.empty()) add(dock_slots::WindowSlot, item.window, r, area);
                    const auto& path = !item.runningProgram.empty() ? item.runningProgram :
                                       !item.target.empty() ? item.target : item.path;
                    if (item.appId.empty() || (!item.window && item.animationWindows.empty()))
                        add(dock_slots::ProgramSlot, dock_slots::ProgramKey(OrganizerWide(path)), r, area);
                }
            }
        }
        animationTargets.Publish(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), table);
    }
    void PublishSlots() {
        PublishAnimationTargets();
        if (!ports.publishSlots) return;
        if (!slots) {
            slotsMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(dock_slots::Table),
                                              ports.slotsName.empty() ? dock_slots::MappingName : ports.slotsName.c_str());
            if (!slotsMapping) return;
            slots = static_cast<dock_slots::Table*>(MapViewOfFile(slotsMapping, FILE_MAP_WRITE, 0, 0, sizeof(dock_slots::Table)));
            if (!slots) { CloseHandle(slotsMapping); slotsMapping = nullptr; return; }
        }
        InterlockedIncrement(&slots->sequence);
        LONG count = 0;
        const bool shown = visible && !hiddenByLaunchpad && !desktopLayer.Covered() && layoutX.size() == items.size();
        for (std::size_t i = 0; shown && i < items.size() && count < dock_slots::Capacity; ++i) {
            const auto& item = items[i];
            dock_slots::Slot slot{};
            RECT r{};
            if (item.kind == dock::Kind::Window && item.window) {
                const auto found = thumbnails.find(item.window);
                r = ScreenRect(WindowBox(i, found == thumbnails.end() ? SIZE{1, 1} : found->second.source));
                slot.kind = dock_slots::WindowSlot;
                slot.key = item.window;
            } else if (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) {
                const float size = IconSize * motion[Key(item)].scale.value, bottom = Headroom + BarHeight - IconBottom;
                r = ScreenRect(Physical({barLeft + Visual(i), bottom - size, size, size}));
                slot.kind = dock_slots::ProgramSlot;
                slot.key = dock_slots::ProgramKey(OrganizerWide(item.target.empty() ? item.path : item.target));
            } else continue;
            slot.left = r.left; slot.top = r.top; slot.right = r.right; slot.bottom = r.bottom;
            slots->slots[count++] = slot;
        }
        // A restored window leaves the Dock at once, but its restore animation
        // starts a moment later: keep publishing where its thumbnail was.
        const auto now = GetTickCount64();
        for (const auto& slot : lastWindowSlots) {
            const bool still = std::any_of(slots->slots, slots->slots + count, [&](const dock_slots::Slot& s) {
                return s.kind == dock_slots::WindowSlot && s.key == slot.key;
            });
            if (!still) recentWindows.push_back({slot, now});
        }
        recentWindows.erase(std::remove_if(recentWindows.begin(), recentWindows.end(),
                                           [&](const auto& r) { return now - r.second > 1500; }), recentWindows.end());
        lastWindowSlots.clear();
        for (LONG i = 0; i < count; ++i)
            if (slots->slots[i].kind == dock_slots::WindowSlot) lastWindowSlots.push_back(slots->slots[i]);
        for (const auto& r : recentWindows)
            if (count < dock_slots::Capacity) slots->slots[count++] = r.first;
        slots->count = count;
        InterlockedIncrement(&slots->sequence);
    }
    std::vector<dock_slots::Slot> lastWindowSlots;
    std::vector<std::pair<dock_slots::Slot, ULONGLONG>> recentWindows;
    void ReleaseSlots() {
        animationTargets.Reset();
        if (slots) { InterlockedIncrement(&slots->sequence); slots->count = 0; InterlockedIncrement(&slots->sequence); UnmapViewOfFile(slots); }
        slots = nullptr;
        if (slotsMapping) CloseHandle(slotsMapping);
        slotsMapping = nullptr;
    }
    std::vector<dock::Item> items;
    std::vector<std::size_t> order;  // display order (indices into items)
    std::map<std::string, Motion> motion;
    std::vector<float> layoutX;      // animated left edge per item index (bar-relative)
    float barWidth = 0, overlayWidth = 0, barLeft = 0;
    DockSpring anchor;               // bar left edge (icon-layer DIPs) once the pointer leaves
    POINT overlayOrigin{};
    double lastFrame = 0;
    float pointerX = -1e9f, pointerY = -1e9f;
    std::size_t hover = None, pressed = None, dragged = None, dropSlot = 0;
    HWND minimizeCandidate = nullptr;
    HWND organizerDrop = nullptr;
    POINT pressScreen{};
    SIZE dragTolerance{};
    float dragX = 0, dragY = 0, grabOffset = 0, grabOffsetY = 0;
    // The dragged icon follows the pointer anywhere on screen in its own window.
    HWND ghost = nullptr;
    std::unique_ptr<WidgetCanvas> ghostCanvas;
    WidgetBitmap ghostBitmap;
    LayeredSurface ghostSurface;
    bool removing = false, pinningRunning = false;
    // Live DWM thumbnails of minimized windows, drawn on the bar window so the
    // icon layer above can put each program's badge over them.
    struct Thumbnail { HTHUMBNAIL handle = nullptr; SIZE source{}; RECT shown{}; bool visible = false; BYTE opacity = 255; };
    std::map<std::uint64_t, Thumbnail> thumbnails;
    std::vector<dock::Item> pending;
    bool hasPending = false;
    DockAppearance pendingLook;
    // External drop: a spring-opened gap at a pinned slot.
    std::size_t gapSlot = None, lastGapSlot = 0;
    std::size_t collectTarget = None;
    std::size_t discardTarget = None;  // The Recycle Bin under a dragged Dock icon.
    std::string dropCollection;
    std::string recycleHover;
    struct RecycleVisual {
        std::string target;
        POINT release{};  // Screen pixels, so a layout refresh can't move the origin.
        std::shared_ptr<const WidgetBitmap> bitmap;
        bool multiple = false;
        double started = 0;
    };
    RecycleVisual pendingRecycle, recycling;
    DockSpring gap;
    std::unique_ptr<WidgetCanvas> iconCanvas, barCanvas;
    LayeredSurface iconSurface, barSurface;
    WidgetMaterialRuntime material;
    LumeMaterialParameters lastMaterial{};
    FrameClock clock;
    DockDesktopLayer desktopLayer;
    OrganizerDropTarget dropTarget;
    Impl(HINSTANCE i, DockWindowPorts p) : instance(i), ports(std::move(p)) {}
    ~Impl() { Stop(); }
    float Px(float dip) const { return dip * static_cast<float>(dpi) / 96; }
    static constexpr float BaseDepth = Headroom + BarHeight + BottomMargin;
    static constexpr float SurfaceDepth = BaseDepth + IconSize * MaxScale;
    bool Vertical() const { return dock::Vertical(look.edge); }
    float AlongOrigin() const { return static_cast<float>(Vertical() ? overlayOrigin.y : overlayOrigin.x) * 96 / dpi; }
    WidgetRect Physical(WidgetRect slot) const {
        switch (look.edge) {
        case dock::Edge::Top: return {slot.x, SurfaceDepth - slot.y - slot.height, slot.width, slot.height};
        case dock::Edge::Left: return {SurfaceDepth - slot.y - slot.height, slot.x, slot.height, slot.width};
        case dock::Edge::Right: return {slot.y, slot.x, slot.height, slot.width};
        default: return slot;
        }
    }
    RECT ScreenRect(WidgetRect physical) const {
        return {overlayOrigin.x + std::lround(Px(physical.x)), overlayOrigin.y + std::lround(Px(physical.y)),
                overlayOrigin.x + std::lround(Px(physical.x + physical.width)),
                overlayOrigin.y + std::lround(Px(physical.y + physical.height))};
    }
    WidgetRect IconRect(std::size_t index) {
        const auto& frame = motion[Key(items[index])];
        const float size = IconSize * frame.scale.value;
        return Physical({barLeft + Visual(index), Headroom + BarHeight - IconBottom - size - frame.lift.value, size, size});
    }
    bool Register(const wchar_t* name) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = instance;
        wc.lpfnWndProc = Procedure;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = name;
        return RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    bool Create() {
        if (icons) return true;
        if (!Register(IconClass) || !Register(BarClass)) return false;
        bar = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, BarClass, L"Lume Dock",
                              WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        icons = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, IconClass, L"Lume Dock", WS_POPUP,
                                0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!bar || !icons) { Stop(); return false; }
        if(!window_layer::Register(icons,window_layer::Kind::Desktop)||
           !window_layer::Register(bar,window_layer::Kind::Desktop,icons)){Stop();return false;}
        desktopLayer.Start(icons, bar);
        iconCanvas = std::make_unique<WidgetCanvas>();
        barCanvas = std::make_unique<WidgetCanvas>();
        // The organizer also hands files to windows marked as drop receivers.
        // Keep this separate from DesktopShelfProp so pinning leaves its icons in place.
        if (dropTarget.Attach(icons, [this](const OrganizerDropFeedback& feedback) { DragOver(feedback); },
                          [this](const std::vector<std::string>& paths, POINT point) { return DropPaths(paths, point); },
                           true))  // 回收站, 此电脑 and other shell locations can be pinned too.
            SetPropW(icons, lume::window_ids::FileDropProp, reinterpret_cast<HANDLE>(1));
        return true;
    }
    // Only the dragged section participates in insertion. Indices always refer
    // to the input snapshot; visual reordering never rewrites that snapshot.
    std::vector<std::size_t> Primary(std::size_t skip = None) const {
        std::vector<std::size_t> result;
        const bool movingRunning = !pinningRunning && dragged != None && dragged < items.size() && items[dragged].kind == dock::Kind::Running;
        for (const auto i : order) {
            if (i == skip) continue;
            if (movingRunning ? items[i].kind == dock::Kind::Running :
                items[i].kind == dock::Kind::Lume || items[i].kind == dock::Kind::Pinned)
                result.push_back(i);
        }
        return result;
    }
    std::vector<std::size_t> RestOrder() const {
        std::vector<std::size_t> result, running;
        for (std::size_t i = 0; i < items.size(); ++i) {
            result.push_back(i);
            if (items[i].kind == dock::Kind::Running) running.push_back(i);
        }
        std::stable_sort(running.begin(), running.end(), [&](auto a, auto b) {
            return std::find(runningOrder.begin(), runningOrder.end(), Key(items[a])) <
                   std::find(runningOrder.begin(), runningOrder.end(), Key(items[b]));
        });
        std::size_t n = 0;
        for (auto& i : result) if (items[i].kind == dock::Kind::Running) i = running[n++];
        return result;
    }
    std::vector<std::size_t> DisplayOrder() const {
        auto result = RestOrder();
        if (dragged == None || items[dragged].kind == dock::Kind::StartMenu) return result;
        auto primary = Primary(dragged);
        if (pinningRunning) {
            result.erase(std::find(result.begin(), result.end(), dragged));
            const auto before = dropSlot < primary.size() ? std::find(result.begin(), result.end(), primary[dropSlot]) :
                std::find_if(result.begin(), result.end(), [&](auto index) { return items[index].kind == dock::Kind::Separator; });
            result.insert(before, dragged);
            return result;
        }
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(std::min(dropSlot, primary.size())), dragged);
        const bool running = items[dragged].kind == dock::Kind::Running;
        std::size_t n = 0;
        for (auto& i : result) {
            const auto kind = items[i].kind;
            if (running ? kind == dock::Kind::Running : kind == dock::Kind::Pinned || kind == dock::Kind::Lume)
                i = primary[n++];
        }
        return result;
    }
    float Spacing() const { return static_cast<float>(look.iconSpacing); }
    float RestWidth() const { return Width(items, Spacing()); }
    float GapWidth() const { return gap.value * (IconSize + Spacing()); }
    // Animated layout in display order from the current scales and drop gap.
    void Layout() {
        layoutX.assign(items.size(), 0);
        float x = Padding;
        std::size_t pinned = 0;
        bool gapPlaced = gap.value < .001f;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const auto kind = items[i].kind;
            const bool pastPinned = kind == dock::Kind::Separator || kind == dock::Kind::Running ||
                                    kind == dock::Kind::Window || kind == dock::Kind::SystemTray ||
                                    kind == dock::Kind::NotificationArea;
            const bool gapAtLume = kind == dock::Kind::Lume && items[i].orderIndex == lastGapSlot;
            if (!gapPlaced && ((kind == dock::Kind::Pinned && pinned == lastGapSlot) || gapAtLume || pastPinned)) {
                x += GapWidth();
                gapPlaced = true;
            }
            if (kind == dock::Kind::Pinned) ++pinned;
            const float scale = motion[Key(items[i])].scale.value;
            const float width = ItemWidth(items[i], scale);
            layoutX[i] = x;
            // An icon dragged out shrinks its slot away, spacing included.
            x += width + (i == dragged && removing ? Spacing() * std::min(1.f, scale) : Spacing());
        }
        if (!gapPlaced) x += GapWidth();
        barWidth = std::max(Padding * 2, x - Spacing() + Padding);
        Anchor();
    }
    float Centered() const { return std::max(0.f, (overlayWidth - barWidth) / 2); }
    float RestAnchor() const {
        const float edge = std::max(0.f, overlayWidth - barWidth);
        const float center = edge / 2;
        const float progress = std::clamp(look.positionOffset, 0, 50) / 50.f;
        if (look.positionMode == dock::PositionLeft) return center * progress;
        if (look.positionMode == dock::PositionRight) return edge - center * progress;
        return center;
    }
    // The rest-layout position (bar-relative) shown at animated position q.
    float RestOf(float q) const {
        float restX = Padding;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            const float restWidth = ItemWidth(items[i]);
            const auto found = motion.find(Key(items[i]));
            const float scale = found == motion.end() ? 1.f : found->second.scale.value;
            const float width = ItemWidth(items[i], scale);
            const float ax = layoutX[i];
            if (q < ax) return restX - (ax - q);
            if (q < ax + width + Spacing() || n + 1 == order.size()) return restX + (q - ax) / (width + Spacing()) * (restWidth + Spacing());
            restX += restWidth + Spacing();
        }
        return q;
    }
    // The bar stays centred; magnified icons widen it evenly on both sides.
    void Anchor() { barLeft = std::clamp(anchor.value, 0.f, std::max(0.f, overlayWidth - barWidth)); }
    float Visual(std::size_t i) { return layoutX[i] + motion[Key(items[i])].offset.value; }
    // Changes the display order while keeping every icon where it is on screen.
    void Reorder(std::vector<std::size_t> next) {
        if (next == order && layoutX.size() == items.size()) return;
        std::vector<float> before(items.size(), 0);
        const bool had = layoutX.size() == items.size();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
        order = std::move(next);
        Layout();
        if (had)
            for (std::size_t i = 0; i < items.size(); ++i)
                motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
    }
    bool Position() {
        const auto monitor = look.monitor ? MonitorFromRect(&look.monitor->bounds, MONITOR_DEFAULTTONEAREST) :
            MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info)) return false;
        if (look.monitor) { info.rcMonitor = look.monitor->bounds; info.rcWork = look.monitor->work; }
        UINT dpiX = 96, dpiY = 96;
        monitorDpi = SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX ? dpiX : 96;
        // The icon size zooms the whole Dock: every DIP below becomes larger.
        // 100% is the standard size for this display: smaller displays (most
        // laptops) get a proportionally smaller Dock.
        const double fit = window::FitScale((info.rcMonitor.right - info.rcMonitor.left) * 96.0 / monitorDpi,
                                            (info.rcMonitor.bottom - info.rcMonitor.top) * 96.0 / monitorDpi);
        dpi = std::max(48u, static_cast<unsigned>(std::lround(monitorDpi * look.iconScale / 100.0 * fit)));
        // With many icons, shrink the whole Dock until it fits the work area.
        const float needed = RestWidth() + IconSize + Spacing();
        const int available = Vertical() ? info.rcWork.bottom - info.rcWork.top : info.rcWork.right - info.rcWork.left;
        if (needed * static_cast<float>(dpi) / 96 > static_cast<float>(available))
            dpi = std::max(1u, static_cast<unsigned>(std::floor(static_cast<float>(available) * 96 / needed)));
        const float workWidth = static_cast<float>(available) * 96 / dpi;
        overlayWidth = std::min(RestWidth() + ExtraWidth + IconSize + Spacing(), workWidth);
        const int width = static_cast<int>(std::lround(Px(overlayWidth)));
        const int height = static_cast<int>(std::lround(Px(BaseDepth)));
        const int flippedDepth = static_cast<int>(std::lround(Px(SurfaceDepth - BaseDepth)));
        const int horizontalSpace = std::max(0, available - width);
        const int towardCenter = MulDiv(horizontalSpace, std::clamp(look.positionOffset, 0, 50), 100);
        const int along = (Vertical() ? info.rcWork.top : info.rcWork.left) +
            (look.positionMode == dock::PositionLeft ? towardCenter :
             look.positionMode == dock::PositionRight ? horizontalSpace - towardCenter : horizontalSpace / 2);
        const LONG offset = MulDiv(look.bottomOffset, static_cast<int>(monitorDpi), 96);
        switch (look.edge) {
        case dock::Edge::Top:
            overlayOrigin = {along, std::min(info.rcWork.top + offset, std::max(info.rcWork.top, info.rcWork.bottom - height)) - flippedDepth};
            break;
        case dock::Edge::Left:
            overlayOrigin = {std::min(info.rcWork.left + offset, std::max(info.rcWork.left, info.rcWork.right - height)) - flippedDepth, along};
            break;
        case dock::Edge::Right: overlayOrigin = {std::max(info.rcWork.left, info.rcWork.right - height - offset), along}; break;
        default: overlayOrigin = {along, std::max(info.rcWork.top, info.rcWork.bottom - height - offset)}; break;
        }
        // The bar's content is constant (a near-transparent fill under the glass):
        // render it once at the widest size and show a slice of it each frame.
        const auto shape = Physical({0, Headroom, overlayWidth, BarHeight});
        if (!barCanvas->Begin(shape.width, shape.height, dpi)) return false;
        barCanvas->Rounded({0, 0, shape.width, shape.height}, 0, 0xffffff, 1.f / 255);
        const bool vertical = Vertical();
        const auto stage = vertical ? lume::window_ids::DockVerticalStageProp : lume::window_ids::DockHorizontalStageProp;
        const auto previousStage = vertical ? lume::window_ids::DockHorizontalStageProp : lume::window_ids::DockVerticalStageProp;
        SetPropW(bar, stage, icons);
        RemovePropW(bar, previousStage);
        return barCanvas->Finish(barSurface);
    }
    void HideDockLayers() {
        // Both input HWNDs are on this thread. An asynchronous hide could
        // otherwise arrive after a fast reversal has already restored them.
        for (const auto layer : {icons, bar}) {
            window_layer::WantHidden(layer);
            if (IsWindowVisible(layer)) ShowWindow(layer, SW_HIDE);
        }
    }
    void SyncGlassVisibility() {
        // The worker must resolve visibility when it processes the message,
        // not replay an obsolete SW_HIDE after a rapid reversal.
        EnumWindows([](HWND surface, LPARAM owner) -> BOOL {
            if (GetPropW(surface, window_ids::GlassSurfaceOwnerProp) == reinterpret_cast<HWND>(owner))
                PostMessageW(surface, window_ids::GlassRestackMessage, 0, 0);
            return TRUE;
        }, reinterpret_cast<LPARAM>(bar));
    }
    void CheckLaunchpadReturnMaterial() {
        if (launchpadReturnTint.Target() == 0.f || hiddenByLaunchpad || !IsWindowVisible(bar) ||
            material.State() != WidgetMaterialState::Ready) return;
        struct Search { HWND owner; bool found = false; } search{bar};
        EnumWindows([](HWND surface, LPARAM param) -> BOOL {
            auto& search = *reinterpret_cast<Search*>(param);
            if (GetPropW(surface, window_ids::GlassSurfaceOwnerProp) != search.owner ||
                !IsWindowVisible(surface)) return TRUE;
            search.found = true;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&search));
        if (search.found) {
            if (reducedMotion) { launchpadReturnTint.Snap(0.f); RequestPaint(); }
            else {
                launchpadReturnTint.Retarget(0.f, ui::MotionValue::Clock::now(), std::chrono::milliseconds(65));
                Animate();
            }
        }
    }
    void RestackVisible() {
        if (!icons || !bar || !visible) return;
        if (!LayerOpacity()) { HideDockLayers(); return; }
        // Explorer can hide either layered window during a desktop-host
        // restart. Reinsert both windows as one pair and explicitly show
        // them so a refresh can recover without restarting Lume.
        const bool wasCovered = desktopLayer.Covered();
        desktopLayer.Place();
        if (desktopLayer.Covered() == wasCovered) return;
        if (desktopLayer.Covered()) {
            // Fullscreen protection: release the glass too.
            hovering = false;
            HidePreview();
            material.Detach();
            lastMaterial = {};
        } else if (Paint()) desktopLayer.Place();  // The new glass surface joins the pair.
    }
    bool Show(std::vector<dock::Item> next, const DockAppearance& nextLook) {
        if (!Create()) return false;
        // A periodic refresh must not cancel a drag; apply it when the drag ends.
        if (dragged != None) { pending = std::move(next); pendingLook = nextLook; hasPending = true; return true; }
        hasPending = false;
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        reducedMotion = !animate;
        const bool horizontalPositionChanged = !(look.monitor == nextLook.monitor) || look.edge != nextLook.edge || look.positionMode != nextLook.positionMode ||
                                              look.positionOffset != nextLook.positionOffset;
        // Keep where every surviving icon is on screen, then adopt the new items.
        std::map<std::string, float> screen;
        const float oldOrigin = AlongOrigin();
        if (!horizontalPositionChanged && layoutX.size() == items.size())
            for (std::size_t i = 0; i < items.size(); ++i) screen[Key(items[i])] = barLeft + oldOrigin + Visual(i);
        const float oldLeft = barLeft + oldOrigin;
        // Running windows and work areas can change between button-down and
        // button-up. Follow the pressed item, never the slot that replaces it.
        if (pressed != None) {
            const auto key = Key(items[pressed]);
            const auto match = std::find_if(next.begin(), next.end(), [&](const auto& item) { return Key(item) == key; });
            if (match == next.end()) CancelPress();
            else pressed = static_cast<std::size_t>(match - next.begin());
        }
        // Closing a member can change the running icon's representative
        // window. Follow the same application, never the old slot number.
        std::size_t keepPreview = None;
        if (previewIndex < items.size() && !horizontalPositionChanged &&
            look.iconScale == nextLook.iconScale && look.bottomOffset == nextLook.bottomOffset) {
            const auto& old = items[previewIndex];
            const auto key = Key(old);
            const auto match = std::find_if(next.begin(), next.end(), [&](const auto& item) {
                return Key(item) == key && item.appId == old.appId && item.runningProgram == old.runningProgram &&
                       item.target == old.target && (item.running || item.kind == dock::Kind::Running ||
                                                      item.kind == dock::Kind::Window);
            });
            if (match != next.end()) keepPreview = static_cast<std::size_t>(match - next.begin());
        }
        items = std::move(next);
        collectionProgramKeys.assign(items.size(), {});
        for (std::size_t i = 0; i < items.size(); ++i)
            for (const auto& program : items[i].collectionPrograms)
                collectionProgramKeys[i].push_back(dock_slots::ProgramKey(OrganizerWide(program)));
        PruneSnapshots();
        runningOrder.erase(std::remove_if(runningOrder.begin(), runningOrder.end(), [&](const auto& key) {
            return std::none_of(items.begin(), items.end(), [&](const auto& item) { return Key(item) == key; });
        }), runningOrder.end());
        if (look.reflectionRatio != nextLook.reflectionRatio || look.edge != nextLook.edge) mirrors.clear();
        look = nextLook;
        if (!dock::ValidEdge(look.edge)) look.edge = dock::Edge::Bottom;
        look.reflectionRatio = std::clamp(look.reflectionRatio, 0, 100);
        look.reflectionTransparency = std::clamp(look.reflectionTransparency, 0, 100);
        look.iconScale = std::clamp(look.iconScale, 50, 200);
        if (!dock::ValidPosition(look.position)) look.position = dock::DefaultPosition;
        if (!dock::ValidPositionMode(look.positionMode)) look.positionMode = dock::PositionCenter;
        if (!dock::ValidPositionOffset(look.positionOffset)) look.positionOffset = dock::DefaultPositionOffset;
        if (!dock::ValidBottomOffset(look.bottomOffset)) look.bottomOffset = dock::DefaultBottomOffset;
        if (!dock::ValidIconSpacing(look.iconSpacing)) look.iconSpacing = dock::DefaultIconSpacing;
        frosted = look.frosted;
        if (look.transparent || look.acrylic) { material.Detach(); lastMaterial = {}; }
        const float previousPointerX = pointerX, previousPointerY = pointerY;
        const bool hadPointer = hovering && previousPointerX > -1e8f && previousPointerY > -1e8f;
        hover = None;
        if (keepPreview == None) HidePreview();
        else previewIndex = keepPreview;
        std::map<std::string, Motion> kept;
        for (const auto& item : items) {
            const auto key = Key(item);
            const auto found = motion.find(key);
            if (found != motion.end()) kept[key] = found->second;
            else {
                Motion fresh;
                fresh.scale.value = visible && !reducedMotion ? .3f : 1.f;  // new icons pop in
                kept[key] = fresh;
            }
        }
        motion = std::move(kept);
        if (!Position()) {
            HidePreview();
            // Let the session retry if a monitor/D2D transition temporarily
            // prevents the new surface from being prepared.
            visible = false;
            return false;
        }
        const float newOrigin = AlongOrigin();
        anchor = {visible && !horizontalPositionChanged ? oldLeft - newOrigin : RestAnchor(), 0};
        order = RestOrder();
        Layout();
        if (!visible || horizontalPositionChanged) { anchor = {RestAnchor(), 0}; barLeft = RestAnchor(); }
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto found = screen.find(Key(items[i]));
            if (found != screen.end()) motion[Key(items[i])].offset.value = found->second - (barLeft + newOrigin + layoutX[i]);
        }
        visible = true;
        // A settings/material refresh can happen while the pointer remains
        // over the Dock. Re-hit-test immediately so the transition never
        // paints one frame with a stale hover target.
        RefreshPointer(hadPointer ? previousPointerX : -1e9f, hadPointer ? previousPointerY : -1e9f);
        if (!Paint()) {
            HidePreview();
            // A transient D2D/layered-window failure must not leave a
            // logically-running but unrendered Dock that future refreshes
            // would incorrectly skip.
            visible = false;
            return false;
        }
        if (previewIndex != None) RefreshPreview(true);
        RestackVisible();
        Animate();
        return true;
    }
    void Animate() {
        if (!icons || hiddenByLaunchpad || clock.Running()) return;
        lastFrame = AnimationSeconds();
        clock.Start(icons, FrameMessage);
    }
    void RequestPaint() {
        if (icons && !hiddenByLaunchpad && !paintPending) paintPending = PostMessageW(icons, PaintMessage, 0, 0) != FALSE;
    }
    void RecycleHover(std::string target) {
        if (recycleHover == target) return;
        recycleHover = std::move(target);
        RequestPaint();
    }
    void CompleteRecycle(const std::string& target, bool success) {
        if (target.empty() || pendingRecycle.target != target) return;
        auto visual = std::exchange(pendingRecycle, {});
        if (!success || !visible || desktopLayer.Covered() ||
            std::none_of(items.begin(), items.end(), [&](const dock::Item& item) {
                return item.kind == dock::Kind::Pinned && item.path == target;
            })) return;
        visual.started = AnimationSeconds();
        recycling = std::move(visual);
        RequestPaint();
        Animate();
    }
    bool Step() {
        const double now = AnimationSeconds();
        const float dt = std::clamp(static_cast<float>(now - lastFrame), .0005f, .05f);
        lastFrame = now;
        std::vector<dock::Item> rest;
        for (const auto i : order) rest.push_back(items[i]);
        const float pointerRest = layoutX.size() == items.size() ? RestOf(pointerX - barLeft) : -1e9f;
        bool moving = false;
        for (std::size_t n = 0; n < order.size(); ++n) {
            const auto i = order[n];
            auto& m = motion[Key(items[i])];
            const auto slot = Slot(rest, n, Spacing());
            float target = 1;
            if (i == dragged) target = removing ? 0.f : DragScale;
            else if (hovering && dragged == None && gapSlot == None && items[i].kind != dock::Kind::Separator)
                target = Magnification(std::abs(pointerRest - (slot.x + slot.width / 2)), Spacing());
            moving |= m.scale.Step(target, dt, MagnifyOmega, MagnifyZeta, .0005f, reducedMotion);
            moving |= m.offset.Step(0, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
            moving |= m.lift.Step(i == dragged ? DragLift : 0.f, dt, SlideOmega, SlideZeta, .05f, reducedMotion);
        }
        moving |= gap.Step(gapSlot == None ? 0.f : 1.f, dt, SlideOmega, SlideZeta, .002f, reducedMotion);
        if (recycling.started) {
            const double duration = reducedMotion ? RecycleStillSeconds : RecycleAbsorbSeconds + RecycleSettleSeconds;
            if (now - recycling.started < duration) moving = true;
            else recycling = {};
        }
        Layout();
        moving |= anchor.Step(RestAnchor(), dt, SlideOmega, SlideZeta, .05f, reducedMotion);
        Anchor();
        return moving;
    }
    // The radius chosen on the settings page (圆角), or the bar's own.
    float BarCornerRadius() const {
        return std::min(widget_corner::Resolve(glass_scope::Dock, static_cast<float>(CornerRadius)), BarHeight / 2.f);
    }
    bool Paint() {
        if (!icons || !visible || !iconCanvas) return false;
        if (!LayerOpacity()) return true;
        if (look.reflection) {
            for (auto it = mirrors.begin(); it != mirrors.end();)
                it = it->second.first.expired() ? mirrors.erase(it) : std::next(it);
        }
        if (!iconCanvas->Begin(Vertical() ? SurfaceDepth : overlayWidth, Vertical() ? overlayWidth : SurfaceDepth, dpi)) {
            visible = false; return false;
        }
        // A near-transparent body over the bar keeps it hit-testable; the
        // headroom stays fully transparent and passes clicks through.
        const auto body = Physical({barLeft, Headroom, barWidth, BarHeight});
        if (look.acrylic) {
            const auto rasterLimit = static_cast<unsigned>(std::clamp(
                std::ceil(static_cast<double>(Px(std::max(body.width, body.height)))), 1.0, 8192.0));
            PaintAcrylic(*iconCanvas, icons, glass_scope::Dock, body, BarCornerRadius(), &overlayOrigin,
                0, dpi, rasterLimit);
        } else {
            ForgetAcrylicWindow(icons);
            const float tint = look.transparent ? 0.f : launchpadReturnTint.Value(ui::MotionValue::Clock::now());
            if (tint > 0.f) iconCanvas->Rounded(body, BarCornerRadius(), 0x26303a, tint);
            else iconCanvas->Rounded(body, BarCornerRadius(), 0xffffff, 1.f / 255);
        }
        const auto barRect = ScreenRect(body);
        const POINT barOrigin{barRect.left, barRect.top};
        const SIZE barSize{std::lround(Px(body.width)), std::lround(Px(body.height))};
        if (!barSurface.Compose(bar, barOrigin, barSize)) { visible = false; return false; }
        UpdateThumbnails(barOrigin);
        std::size_t labelled = None;
        for (const auto i : order) {
            if (i == dragged) continue;
            DrawItem(i);
            if (i == hover && dragged == None && gapSlot == None && dropCollection.empty() &&
                items[i].kind != dock::Kind::Separator) labelled = i;
        }
        DrawRecycleInFlight();
        if (labelled != None && previewIndex == None) DrawLabel(labelled);
        if (dragged != None) PaintGhost();
        if (!iconCanvas->Finish(iconSurface) || !iconSurface.PresentFrame(icons, &overlayOrigin, LayerOpacity())) {
            visible = false;
            return false;
        }
        PublishSlots();
        if (look.transparent || look.acrylic || desktopLayer.Covered()) return true;  // "无": no glass under the icons
        PaintMaterial(body);
        return true;
    }
    void PaintMaterial(WidgetRect body) {
        LumeMaterialParameters p;
        std::memset(&p, 0, sizeof(p));
        p.size = sizeof(p);
        p.owner = bar;
        p.frosted = frosted;
        p.studioScope = lume::platform::windows::glass_scope::Dock;
        // Profile 3 selects the cool tint in the frosted shader; liquid glass
        // ignores the profile.
        p.opticalProfile = 3;
        p.lightForeground = 1;
        // The material measures in the monitor's DIPs, not the zoomed ones.
        // The material API reserves zero for its default shape. A subpixel
        // positive radius preserves the user's square-corner selection.
        p.cornerRadius = std::max(.001f, BarCornerRadius() * look.iconScale / 100.f);
        p.reducedMotion = reducedMotion;
        p.opacityEnabled = 1;
        p.opacity = LayerOpacity() / 255.f;
        // While an icon is dragged (a Dock reorder, or a launchpad item
        // hovering for a drop) the pointer sits on the bar, and a moving
        // contact point makes the engine re-render refraction every frame.
        // Keep the last contact for the gesture, as the launchpad does.
        if (frosted && lastMaterial.size) {
            // Frosted glass does not use the liquid interaction contact, so
            // keep it stable while the pointer moves over icons. Recomputing
            // this value would submit a material update on every hover frame.
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else if ((dragged != None || gapSlot != None || !dropCollection.empty()) && lastMaterial.size) {
            p.contactX = lastMaterial.contactX;
            p.contactY = lastMaterial.contactY;
        } else {
            MaterialContact(bar, body.width, body.height, dpi, p.contactX, p.contactY);
        }
        SubmitMaterial(material, p, lastMaterial);
    }
    void ResetMaterial() {
        material.Detach();
        lastMaterial = {};
    }
    void PresentLaunchpadReturn(BYTE opacity) {
        if (!hiddenByLaunchpad || !warmingLaunchpadReturn || !visible || !icons || !bar ||
            opacity == launchpadReturnOpacity) return;
        const bool first = launchpadReturnOpacity == 0;
        launchpadReturnOpacity = opacity;
        if (!opacity) {
            HideDockLayers();
            ResetMaterial();
            launchpadReturnTint.Snap(0.f);
            return;
        }
        if (first) {
            // Prime the pixels at their first visible alpha before placing the
            // pair. Keep normal desktop, fullscreen and temporary summon rules.
            launchpadReturnTint.Snap(!look.transparent && !look.acrylic ? .68f : 0.f);
            if (!Paint()) return;
            RestackVisible();
            if (!desktopLayer.Covered()) SyncGlassVisibility();
            return;
        }
        if (desktopLayer.Covered()) return;
        // The launchpad supplies the frame clock. The foreground DIB already
        // contains the tint, icons and snapshots. The live DWM thumbnails and
        // the glass visual are composed independently of that DIB.
        if (!iconSurface.PresentFrame(icons, &overlayOrigin, opacity)) {
            Paint();
            return;
        }
        for (auto& entry : thumbnails) {
            auto& t = entry.second;
            if (!t.handle || !t.visible || t.opacity == opacity) continue;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_OPACITY;
            p.opacity = opacity;
            if (SUCCEEDED(DwmUpdateThumbnailProperties(t.handle, &p))) t.opacity = opacity;
        }
        if (!look.transparent && !look.acrylic)
            PaintMaterial(Physical({barLeft, Headroom, barWidth, BarHeight}));
    }
    WidgetRect RecycleTile(WidgetRect tile, float padding) const {
        return {tile.x - padding, tile.y - padding, tile.width + 2 * padding, tile.height + 2 * padding};
    }
    float RecycleSettling() const {
        return std::clamp(static_cast<float>((AnimationSeconds() - recycling.started - RecycleAbsorbSeconds) /
                                             RecycleSettleSeconds), 0.f, 1.f);
    }
    void DrawRecycleInFlight() {
        if (!recycling.started || reducedMotion) return;
        const float t = std::clamp(static_cast<float>((AnimationSeconds() - recycling.started) / RecycleAbsorbSeconds), 0.f, 1.f);
        if (t >= 1) return;
        const auto bin = std::find_if(order.begin(), order.end(), [&](std::size_t index) {
            return items[index].kind == dock::Kind::Pinned && items[index].path == recycling.target;
        });
        if (bin == order.end()) return;
        const auto bounds = IconRect(*bin);
        const float x0 = (recycling.release.x - overlayOrigin.x) * 96.f / dpi;
        const float y0 = (recycling.release.y - overlayOrigin.y) * 96.f / dpi;
        const float x1 = bounds.x + bounds.width / 2, y1 = bounds.y + bounds.height * .40f;
        const float travel = t * t * (3 - 2 * t);
        const float x = x0 + (x1 - x0) * travel;
        const float y = y0 + (y1 - y0) * travel - 12 * std::sin(t * 3.14159265f);
        const float size = (recycling.bitmap ? 48.f : 32.f) * (1 - .9f * travel);
        const float opacity = 1 - t * t;
        const WidgetRect box{x - size / 2, y - size / 2, size, size};
        if (recycling.bitmap) {
            iconCanvas->ImageBitmap(recycling.bitmap, box, opacity);
        } else {
            if (recycling.multiple)
                iconCanvas->Rounded({box.x + size * .24f, box.y - size * .10f, size * .68f, size * .88f},
                                    size * .12f, RecycleAccent, opacity * .72f);
            const WidgetRect page{box.x + size * .08f, box.y, size * .68f, size * .88f};
            iconCanvas->Rounded(page, size * .12f, 0xf6faff, opacity);
            for (float row : {.36f, .58f})
                iconCanvas->Line(page.x + size * .16f, page.y + size * row,
                                 page.x + size * .49f, page.y + size * row,
                                 0x296582, opacity * .8f, size * .055f);
        }
    }
    // A grouped running program (several File Explorer folders, for example)
    // carries the number of its open windows on the icon's lower-right corner.
    void DrawWindowCountBadge(WidgetRect icon, std::size_t count) {
        if (!iconCanvas || count < 2) return;
        const std::wstring text = count > 99 ? L"99+" : std::to_wstring(count);
        const float height = std::clamp(icon.height * .28f, 14.f, 20.f);
        const float font = height * .68f;
        const float textWidth = iconCanvas->MeasureText(text, font, WidgetTextWeight::Semibold);
        const float width = std::max(height, textWidth + height * .46f);
        const float overhang = height * .10f;
        const WidgetRect badge{icon.x + icon.width - width + overhang,
                               icon.y + icon.height - height + overhang, width, height};
        iconCanvas->Rounded(badge, height / 2, 0xe5484d, 1.f);
        iconCanvas->Text(text, badge, font, 0xffffff, 1.f, WidgetTextWeight::Semibold, WidgetTextAlign::Center);
    }
    void DrawItem(std::size_t i) {
        const auto& item = items[i];
        auto& m = motion[Key(item)];
        const float bottom = Headroom + BarHeight - IconBottom;
        if (item.kind == dock::Kind::Separator) {
            const float x = barLeft + Visual(i);
            // Nearly the height of the glass, as on macOS.
            const auto rule = Physical({x + .5f, Headroom + 12, 0.f, BarHeight - 24});
            iconCanvas->Line(rule.x, rule.y, rule.x + rule.width, rule.y + rule.height, 0xffffff, .7f, 2);
            return;
        }
        const float size = IconSize * m.scale.value;
        float left = barLeft + Visual(i);
        if (i == dragged) left = dragX - grabOffset * m.scale.value;
        WidgetRect r = Physical({left, bottom - size - m.lift.value, size, size});
        const bool binHover = i == discardTarget || (!recycleHover.empty() && item.path == recycleHover);
        const bool binPulse = recycling.started && item.kind == dock::Kind::Pinned && item.path == recycling.target;
        if (binHover || binPulse) {
            const float settle = binPulse ? RecycleSettling() : 0.f;
            const float alpha = binHover ? 1.f : reducedMotion ? .9f : (1 - settle);
            const auto target = RecycleTile(r, 4 + (binPulse && !reducedMotion ? 2 * settle : 0));
            iconCanvas->Rounded(target, 12, 0x102733, .64f * alpha);
            iconCanvas->DashedRounded(target, 12, RecycleAccent, .98f * alpha, 1.6f);
            if (binPulse && !reducedMotion && settle > 0) {
                const float compress = 4.5f * std::sin(settle * 6.2831853f) * (1 - settle);
                r = RecycleTile(r, -compress);
            }
        }
        if (item.window) {
            const auto cover = item.kind == dock::Kind::Window && ports.cover ? ports.cover(item) : nullptr;
            const auto found = thumbnails.find(item.window);
            const auto snapshot = cover ? nullptr : BarSnapshot(item);
            const auto box = WindowBox(i, snapshot ? SIZE{static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)}
                                                   : cover || found == thumbnails.end() ? SIZE{1, 1} : found->second.source);
            if (cover) iconCanvas->ImageBitmap(cover, box);
            else if (snapshot) iconCanvas->ImageBitmap(snapshot, box);
            if (cover || snapshot || (found != thumbnails.end() && found->second.visible)) {
                const float badge = size * BadgeSize;
                if (const auto icon = Icon(item))
                    iconCanvas->ImageBitmap(icon, {box.x + box.width - badge * .78f, box.y + box.height - badge * .86f, badge, badge});
                return;
            }
            // Fall back to the app icon if DWM cannot supply a thumbnail.
        }
        if (item.kind == dock::Kind::Launchpad || item.kind == dock::Kind::SystemTray || item.kind == dock::Kind::NotificationArea) {
            if (item.kind == dock::Kind::Launchpad) LaunchpadGlyph(*iconCanvas, r);
            else if (item.kind == dock::Kind::SystemTray) ControlCenterGlyph(*iconCanvas, r);
            else NotificationAreaGlyph(*iconCanvas, r);
            DrawReflection(SpecialGlyph(item.kind, size), left, bottom, size, i);
        }
        else if (item.kind == dock::Kind::StartMenu) {
            StartGlyph(*iconCanvas, r);
            DrawReflection(SpecialGlyph(item.kind, size), left, bottom, size, i);
        }
        else if (item.kind == dock::Kind::Collection) {
            const bool target = i == collectTarget || (!dropCollection.empty() && item.path == dropCollection);
            iconCanvas->Rounded(r, size * .22f, 0xffffff, target ? .28f : frosted ? .16f : .10f);
            const float mini = size * .29f, margin = size * .14f, pitch = size * .43f;
            for (std::size_t n = 0; n < item.previewPaths.size() && n < 4; ++n) {
                const WidgetRect slot{r.x + margin + static_cast<float>(n % 2) * pitch,
                                      r.y + margin + static_cast<float>(n / 2) * pitch, mini, mini};
                const auto image = Icon({dock::Kind::Pinned, item.previewPaths[n], {}});
                if (image) iconCanvas->ImageBitmap(image, slot);
                else iconCanvas->Rounded(slot, mini * .2f, 0xffffff, .2f);
            }
        }
        else if (const auto bitmap = Icon(item)) {
            iconCanvas->ImageBitmap(bitmap, r);
            DrawReflection(bitmap, left, bottom, size, i);
        }
        else iconCanvas->Rounded(r, size * .22f, 0xffffff, .14f);
        if (item.windowCount > 1 && i != dragged)
            DrawWindowCountBadge(r, item.windowCount);
        if (item.running && i != dragged)
            iconCanvas->Rounded(Physical({left + size / 2 - 2, bottom + 6, 4, 4}), 2, 0xffffff, .85f);
    }
    std::shared_ptr<const WidgetBitmap> Icon(const dock::Item& item) {
        return ports.icon ? ports.icon(item) : nullptr;
    }
    std::shared_ptr<const WidgetBitmap> SpecialGlyph(dock::Kind kind, float size) {
        if (!look.reflection || look.reflectionRatio <= 0 || look.reflectionTransparency >= 100 ||
            !std::isfinite(size) || size <= 0 || !dpi)
            return {};
        const auto pixels = std::clamp(static_cast<int>(std::lround(size * dpi / 96.f)), 1, 256);
        const GlyphKey key{kind, look.edge, static_cast<unsigned>(pixels)};
        if (const auto found = glyphs.find(key); found != glyphs.end()) return found->second;
        // Keep this cache bounded during hover magnification, which produces
        // a stream of intermediate icon sizes.
        if (glyphs.size() >= 32) {
            glyphs.clear();
            mirrors.clear();
        }
        WidgetCanvas canvas;
        const float renderSize = static_cast<float>(pixels) * 96.f / dpi;
        if (!canvas.Begin(renderSize, renderSize, dpi)) return {};
        const WidgetRect bounds{0, 0, renderSize, renderSize};
        if (kind == dock::Kind::Launchpad) LaunchpadGlyph(canvas, bounds);
        else if (kind == dock::Kind::SystemTray) ControlCenterGlyph(canvas, bounds);
        else if (kind == dock::Kind::NotificationArea) NotificationAreaGlyph(canvas, bounds);
        else if (kind == dock::Kind::StartMenu) StartGlyph(canvas, bounds);
        else return {};
        WidgetBitmap bitmap;
        if (!canvas.Finish(bitmap)) return {};
        auto result = std::make_shared<const WidgetBitmap>(std::move(bitmap));
        glyphs.emplace(key, result);
        return result;
    }
    void DrawReflection(const std::shared_ptr<const WidgetBitmap>& bitmap, float left, float bottom,
                        float size, std::size_t index) {
        if (!bitmap || !look.reflection || index == dragged || look.reflectionRatio <= 0 ||
            look.reflectionTransparency >= 100)
            return;
        const float mirrorHeight = size * look.reflectionRatio / 100.f;
        if (mirrorHeight <= 0) return;
        // The reflection stays on the row while the icon lifts or is dragged.
        iconCanvas->ImageBitmap(Mirror(bitmap), Physical({left, bottom + 1, size, size}),
                                (100 - look.reflectionTransparency) / 100.f);
    }
    // A non-modal gallery for both single-window and grouped running icons.
    // Moving through the gap into the gallery gets a grace period.
    void SyncPreview() {
        const bool valid = hover < items.size() && dragged == None &&
            (items[hover].kind == dock::Kind::Window || items[hover].kind == dock::Kind::Running ||
             ((items[hover].kind == dock::Kind::Pinned || items[hover].kind == dock::Kind::Lume) && items[hover].running));
        if (valid && (hover == previewIndex || hover == pendingPreview)) {
            KillTimer(icons, PreviewLeaveTimer);
            previewLeaving = false;
            return;
        }
        if (!valid && hover == None && dragged == None && previewIndex != None) {
            if (!previewLeaving) {
                previewLeaving = true;
                SetTimer(icons, PreviewLeaveTimer, 350, nullptr);
            }
            return;
        }
        HidePreview();
        if (!valid || !icons) return;
        pendingPreview = hover;
        SetTimer(icons, PreviewTimer, PreviewHoverDelayMs, nullptr);
    }
    bool previewLeaving = false;
    void ReleasePreviewCards() {
        previewHot = previewPressed = {};
        if (preview && GetCapture() == preview) ReleaseCapture();
        for (auto& card : previewCards)
            if (card.thumbnail) DwmUnregisterThumbnail(card.thumbnail);
        previewCards.clear();
    }
    void HidePreview() {
        if (icons) {
            KillTimer(icons, PreviewTimer);
            KillTimer(icons, PreviewLeaveTimer);
        }
        pendingPreview = previewIndex = None;
        previewSlideStart = 0;
        if (preview) KillTimer(preview, PreviewCloseTimer);
        closeChecks = 0;
        previewLeaving = false;
        ReleasePreviewCards();
        previewWindows.clear();
        if (preview) ShowWindow(preview, SW_HIDE);
        previewSurface.Release();
        previewBitmap = {};
        previewCanvas.reset();
    }
    PreviewTarget PreviewHit(POINT point) const {
        if (previewIndex == None) return {};
        if (previewPage && PtInRect(&previousPage, point)) return {PreviewAction::Previous};
        if ((previewPage + 1) * previewPageSize < previewWindows.size() && PtInRect(&nextPage, point))
            return {PreviewAction::Next};
        for (const auto& card : previewCards) {
            if (!PtInRect(&card.bounds, point)) continue;
            return {PtInRect(&card.close, point) ? PreviewAction::Close : PreviewAction::Focus, card.window};
        }
        return {};
    }
    void PreviewHover(PreviewTarget hit) {
        if (previewHot == hit || previewIndex == None) return;
        previewHot = hit;
        DrawPreview();
    }
    void ChangePreviewPage(bool forward) {
        if (previewIndex == None) return;
        if (forward) {
            if ((previewPage + 1) * previewPageSize >= previewWindows.size()) return;
            ++previewPage;
        } else {
            if (!previewPage) return;
            --previewPage;
        }
        PaintPreview();
    }
    bool ContainsPreviewPoint(POINT screen) const {
        RECT bounds{};
        return preview && IsWindowVisible(preview) && GetWindowRect(preview, &bounds) && PtInRect(&bounds, screen);
    }
    std::vector<dock::ProgramWindow> WindowsForPreview(const dock::Item& item) const {
        if (item.kind == dock::Kind::Window)
            return {{item.path, item.name, item.window, true}};
        if (ports.windowsFor) return ports.windowsFor(item);
        const auto& executable = !item.runningProgram.empty() ? item.runningProgram :
            !item.target.empty() ? item.target : item.path;
        return dock_sources::ProgramWindowsFor(executable, item.appId, item.kind == dock::Kind::Running ?
            dock_sources::MatchScope::Running : dock_sources::MatchScope::Pin);
    }
    void ReadPreviewWindows(std::size_t index) {
        previewWindows.clear();
        for (auto& window : WindowsForPreview(items[index])) {
            PreviewSource source{std::move(window)};
            source.thread = GetWindowThreadProcessId(source.Handle(), &source.process);
            if (source.Alive()) previewWindows.push_back(std::move(source));
        }
    }
    void RefreshPreview(bool rebuild = false) {
        if (previewIndex >= items.size()) return;
        if (rebuild) ReadPreviewWindows(previewIndex);
        else {
            const auto removed = std::remove_if(previewWindows.begin(), previewWindows.end(),
                [](const PreviewSource& source) { return !source.Alive(); });
            if (removed == previewWindows.end()) return;
            previewWindows.erase(removed, previewWindows.end());
        }
        PaintPreview();
    }
    void ActivatePreview(PreviewTarget hit) {
        if (previewIndex >= items.size()) return;
        if (hit.action == PreviewAction::Next || hit.action == PreviewAction::Previous) {
            ChangePreviewPage(hit.action == PreviewAction::Next);
            return;
        }
        const auto found = std::find_if(previewWindows.begin(), previewWindows.end(),
            [&](const PreviewSource& source) { return source.info.handle == hit.window; });
        if (found == previewWindows.end() || !found->Alive()) { RefreshPreview(); return; }
        if (hit.action == PreviewAction::Focus) {
            HidePreview();
            if (ports.focusWindow) ports.focusWindow(hit.window);
            else dock_sources::FocusWindow(hit.window);
            return;
        }
        if (hit.action != PreviewAction::Close) return;
        const auto target = *found;
        const auto members = WindowsForPreview(items[previewIndex]);
        if (std::none_of(members.begin(), members.end(), [&](const auto& member) {
            return member.handle == hit.window && member.executable == target.info.executable;
        })) { RefreshPreview(true); return; }
        // WM_CLOSE is a request. An editor can show a save prompt, reject it
        // or hide its frame instead. Never dismiss a live window optimistically.
        if (target.Alive() && IsWindowEnabled(target.Handle()) &&
            !(GetClassLongPtrW(target.Handle(), GCL_STYLE) & CS_NOCLOSE) &&
            PostMessageW(target.Handle(), WM_CLOSE, 0, 0)) {
            closeChecks = 8;
            SetTimer(preview, PreviewCloseTimer, 90, nullptr);
        }
    }
    void ShowPreview(std::size_t index) {
        if (index >= items.size() || layoutX.size() != items.size()) return;
        HidePreview();
        PruneSnapshots();
        ReadPreviewWindows(index);
        if (previewWindows.empty()) return;
        if (!preview) {
            if (!Register(PreviewClass)) return;
            // Accept input: WS_EX_TRANSPARENT would send preview clicks through.
            preview = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                PreviewClass, dock_ui::Text(L"Lume Dock 窗口预览", L"Lume Dock 視窗預覽", L"Lume Dock window preview"), WS_POPUP, 0, 0, 1, 1, icons, nullptr, instance, this);
            if (!preview) return;
            window_layer::Register(preview,window_layer::Kind::Popup,icons);
            // The hover preview must be able to sit above a foreground or
            // always-on-top application; ordinary popups are kept below the
            // application ceiling by the shared window-layer policy.
            window_layer::ConfigurePopupOverlay(preview, true);
        }
        previewCanvas = std::make_unique<WidgetCanvas>();
        previewIndex = index;
        previewPage = 0;
        PaintPreview(true);
    }
    void PaintPreview(bool opening = false) {
        if (previewIndex >= items.size() || previewWindows.empty()) { HidePreview(); return; }
        ReleasePreviewCards();
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(MonitorFromWindow(icons, MONITOR_DEFAULTTOPRIMARY), &info)) { HidePreview(); return; }
        if (look.monitor) info.rcWork = look.monitor->work;
        const float unit = static_cast<float>(monitorDpi) / 96;
        const float size = IconSize * motion[Key(items[previewIndex])].scale.value;
        const auto anchorRect = ScreenRect(Physical({barLeft + Visual(previewIndex), std::min(Headroom, Headroom + BarHeight - IconBottom - size),
                                                      size, std::max(BarHeight, size)}));
        auto work = info.rcWork;
        const int margin = MulDiv(8, static_cast<int>(monitorDpi), 96);
        InflateRect(&work, -margin, -margin);
        if (IsRectEmpty(&work)) { HidePreview(); return; }
        const auto space = SpaceInsideDock(work, anchorRect, look.edge, margin);
        // One continuous strip, sized against this monitor's *usable* work
        // area in DIP. Keep captions and targets usable before paging.
        const float availableWidth = std::min<LONG>(8192, space.right - space.left) / unit;
        const float availableHeight = (space.bottom - space.top) / unit;
        if (availableWidth < 80 || availableHeight < ImageTop + ImageInset + 24) { HidePreview(); return; }
        const auto total = previewWindows.size();
        constexpr float minimum = 128.f;
        const bool paged = total > 1 && total * minimum > availableWidth;
        const float gutter = paged ? std::min(PageGutter, (availableWidth - 80.f) / 2) : 0.f;
        const float room = availableWidth - gutter * 2;
        previewPageSize = paged ? std::max<std::size_t>(1, static_cast<std::size_t>(room / minimum)) : total;
        const auto pages = (total + previewPageSize - 1) / previewPageSize;
        previewPage = std::min(previewPage, pages - 1);
        // Backfill the last page: neither arrow moves underneath the mouse.
        const auto begin = std::min(previewPage * previewPageSize, total - previewPageSize);
        const float cardWidth = std::min(180.f, room / previewPageSize);
        const float maxImageWidth = cardWidth - ImageInset * 2;
        const float maxImageHeight = std::min(availableHeight - ImageTop - ImageInset, maxImageWidth * 2.f / 3.f);
        float widest = 0, tallest = 0;
        auto galleryTitle = OrganizerWide(items[previewIndex].name) + L" · " + std::to_wstring(total) +
            dock_ui::Text(L" 个窗口", L" 個視窗", L" windows");
        if (paged) galleryTitle += L"  (" + std::to_wstring(previewPage + 1) + L"/" + std::to_wstring(pages) +
            dock_ui::Text(L"，滚轮或两侧箭头翻页)", L"，滾輪或兩側箭頭翻頁)", L", wheel or arrows to change page)");
        SetWindowTextW(preview, galleryTitle.c_str());
        const auto pixels = [unit](WidgetRect r) {
            return RECT{std::lround(r.x * unit), std::lround(r.y * unit),
                        std::lround((r.x + r.width) * unit), std::lround((r.y + r.height) * unit)};
        };
        for (std::size_t n = 0; n < previewPageSize; ++n) {
            const auto& window = previewWindows[begin + n];
            const auto source = window.Handle();
            PreviewCard entry;
            entry.window = window.info.handle;
            wchar_t title[512]{};
            const int length = GetWindowTextW(source, title, static_cast<int>(std::size(title)));
            entry.title = length > 0 ? std::wstring(title, length) : OrganizerWide(window.info.title);
            if (entry.title.empty()) entry.title = dock_ui::Text(L"点击打开窗口", L"按一下開啟視窗", L"Click to open window");
            entry.snapshot = Snapshot(entry.window, window.info.executable);
            SIZE sourceSize{};
            if (entry.snapshot) sourceSize = {static_cast<LONG>(entry.snapshot->width), static_cast<LONG>(entry.snapshot->height)};
            else if (SUCCEEDED(DwmRegisterThumbnail(preview, source, &entry.thumbnail))) {
                if (FAILED(DwmQueryThumbnailSourceSize(entry.thumbnail, &sourceSize)) || sourceSize.cx <= 0 || sourceSize.cy <= 0) {
                    DwmUnregisterThumbnail(entry.thumbnail);
                    entry.thumbnail = nullptr;
                    sourceSize = {};
                }
            }
            auto& image = entry.image;
            image = {0, 0, maxImageWidth, maxImageHeight};
            if (sourceSize.cx > 0 && sourceSize.cy > 0) {
                const float fit = std::min(image.width / sourceSize.cx, image.height / sourceSize.cy);
                image.width = sourceSize.cx * fit;
                image.height = sourceSize.cy * fit;
            }
            widest = std::max(widest, image.width);
            tallest = std::max(tallest, image.height);
            previewCards.push_back(std::move(entry));
        }
        // Trim letterboxing shared by the whole row. An all-widescreen group
        // should not inherit the empty bottom margin of a taller window.
        const float width = paged ? cardWidth : std::min(cardWidth, std::max(minimum, widest + 2 * ImageInset));
        previewWidth = previewPageSize * width + gutter * 2;
        previewHeight = ImageTop + tallest + ImageInset;
        previousPage = pixels({0, 0, gutter, previewHeight});
        nextPage = pixels({previewWidth - gutter, 0, gutter, previewHeight});
        float left = gutter;
        for (auto& entry : previewCards) {
            entry.card = {left, 0, width, previewHeight};
            entry.bounds = pixels(entry.card);
            entry.close = pixels({left + width - 34, 6, 28, 28});
            entry.image.x = left + (width - entry.image.width) / 2;
            entry.image.y = ImageTop + (tallest - entry.image.height) / 2;
            entry.imageRect = pixels(entry.image);
            left += width;
        }
        previewOrigin = DockPopupOrigin(space, anchorRect, look.edge, std::lround(previewWidth * unit),
                                       std::lround(previewHeight * unit));
        if (opening) {
            window_layer::SetFullscreenBypass(preview, desktopLayer.FullscreenBypass());
            if (!reducedMotion) previewSlideStart = AnimationSeconds();
        }
        DrawPreview();
        if (previewIndex == None) return;
        if (opening) {
            // A hover preview is transient and follows the pointer: keep it
            // above normal application windows so it is visible even when
            // the resident Dock itself sits behind the foreground window.
            // A window that is already topmost is not reordered by a plain
            // HWND_TOPMOST call, so leave the topmost band first; otherwise a
            // topmost app opened after the preview was created stays above it.
            SetWindowPos(preview, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            SetWindowPos(preview, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        }
        if (previewSlideStart) Animate();
    }
    // Pointer changes only repaint the strip. DWM registrations and source
    // images belong to the page and survive hover, press and release.
    void DrawPreview() {
        if (previewIndex >= items.size() || !previewCanvas) return;
        auto& canvas = *previewCanvas;
        if (!canvas.Begin(previewWidth, previewHeight, monitorDpi)) { HidePreview(); return; }
        canvas.Rounded({0, 0, previewWidth, previewHeight}, 9, 0xe6e6eb, .96f);
        const auto appIcon = Icon(items[previewIndex]);
        for (auto& entry : previewCards) {
            const auto& card = entry.card;
            const bool hot = previewHot.window == entry.window;
            if (hot) canvas.Rounded({card.x + 1, 1, card.width - 2, card.height - 2}, 7, 0xffffff, .72f);
            if (appIcon) canvas.ImageBitmap(appIcon, {card.x + ImageInset, 12, 16, 16});
            const float start = appIcon ? ImageInset + 24 : ImageInset;
            const WidgetRect caption{card.x + start, 3, card.width - start - (hot ? 38.f : ImageInset), 34};
            constexpr auto weight = WidgetTextWeight::Normal;
            entry.caption = FitWeightedText(canvas, entry.title, caption.width, 14, weight);
            canvas.Text(entry.caption, caption, 14, 0x414146, 1, weight);
            if (hot) {
                const bool close = previewHot.action == PreviewAction::Close;
                const float x = card.x + card.width - 20, y = 20;
                if (close) canvas.Rounded({x - 14, y - 14, 28, 28}, 5,
                    previewPressed == previewHot ? 0xb51e29 : 0xc42b35);
                const auto ink = close ? 0xffffff : 0x65656a;
                canvas.Line(x - 4.5f, y - 4.5f, x + 4.5f, y + 4.5f, ink, 1, 1.3f);
                canvas.Line(x + 4.5f, y - 4.5f, x - 4.5f, y + 4.5f, ink, 1, 1.3f);
            }
            const auto& image = entry.image;
            if (entry.snapshot || entry.thumbnail) {
                canvas.Rounded(image, 3, 0x272b30);
                if (entry.snapshot) canvas.ImageBitmap(entry.snapshot, image, 1, 3);
            } else {
                canvas.Rounded(image, 3, 0xcbd5da);
                const float side = std::min({48.f, image.width, image.height});
                if (appIcon) canvas.ImageBitmap(appIcon, {image.x + (image.width - side) / 2,
                    image.y + (image.height - side) / 2, side, side});
            }
        }
        if (previewPageSize < previewWindows.size()) {
            const float gutter = previewCards.front().card.x;
            const auto arrow = [&](bool right, bool enabled) {
                const float x = right ? previewWidth - gutter / 2 : gutter / 2, y = previewHeight / 2;
                const float sign = right ? 1.f : -1.f;
                const auto action = right ? PreviewAction::Next : PreviewAction::Previous;
                if (enabled && previewHot.action == action) canvas.Rounded({x - 10, y - 18, 20, 36}, 5, 0xffffff, .8f);
                for (float dy : {-5.f, 5.f})
                    canvas.Line(x - sign * 2, y + dy, x + sign * 2, y, 0x37373b, enabled ? 1.f : .25f, 1.6f);
            };
            arrow(false, previewPage > 0);
            arrow(true, (previewPage + 1) * previewPageSize < previewWindows.size());
        }
        if (!canvas.Finish(previewBitmap) || !previewSurface.Upload(previewBitmap)) { HidePreview(); return; }
        PresentPreviewFrame();
    }
    void PresentPreviewFrame() {
        const double progress = previewSlideStart ? std::clamp((AnimationSeconds() - previewSlideStart) / .22, 0., 1.) : 1.;
        const double remaining = (1. - progress) * (1. - progress) * (1. - progress);
        const LONG offset = std::lround(36. * monitorDpi / 96. * remaining);
        const BYTE opacity = static_cast<BYTE>(std::lround(255. * (1. - remaining)));
        POINT position = previewOrigin;
        switch (look.edge) {
        case dock::Edge::Top: position.y -= offset; break;
        case dock::Edge::Left: position.x -= offset; break;
        case dock::Edge::Right: position.x += offset; break;
        default: position.y += offset; break;
        }
        const SIZE size{static_cast<LONG>(previewBitmap.width), static_cast<LONG>(previewBitmap.height)};
        if (!previewSurface.Compose(preview, position, size, {}, opacity)) { HidePreview(); return; }
        for (const auto& card : previewCards) {
            if (!card.thumbnail) continue;
            DWM_THUMBNAIL_PROPERTIES properties{};
            properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
            properties.rcDestination = card.imageRect;
            properties.fVisible = TRUE;
            properties.opacity = opacity;
            DwmUpdateThumbnailProperties(card.thumbnail, &properties);
        }
        if (progress >= 1.) previewSlideStart = 0;
    }
    // Where a minimized window is drawn (icon-layer DIPs): its shape fitted
    // into the icon's square, standing on the icon baseline.
    WidgetRect WindowBox(std::size_t i, SIZE source) {
        const float size = IconSize * motion[Key(items[i])].scale.value;
        const float left = barLeft + Visual(i), bottom = Headroom + BarHeight - IconBottom - motion[Key(items[i])].lift.value;
        const float aspect = source.cx > 0 && source.cy > 0 ? static_cast<float>(source.cx) / source.cy : 1.f;
        float width = size, height = size / aspect;
        if (height > size * ThumbnailHeight) { height = size * ThumbnailHeight; width = height * aspect; }
        if (Vertical()) return Physical({left + (size - height) / 2, bottom - width, height, width});
        return Physical({left + (size - width) / 2, bottom - height, width, height});
    }
    std::shared_ptr<const WidgetBitmap> BarSnapshot(const dock::Item& item) {
        if (item.kind == dock::Kind::Running && !IsIconic(reinterpret_cast<HWND>(item.window))) return nullptr;
        return Snapshot(item.window, item.path);
    }
    void UpdateThumbnails(POINT barOrigin) {
        std::map<std::uint64_t, bool> live;
        const bool show = !desktopLayer.Covered();
        for (const auto i : order) {
            const auto& item = items[i];
            if (!item.window || i == dragged) continue;
            const auto source = reinterpret_cast<HWND>(item.window);
            if (!IsWindow(source)) continue;
            live[item.window] = true;
            auto& t = thumbnails[item.window];
            if (!t.handle) {
                if (FAILED(DwmRegisterThumbnail(bar, source, &t.handle))) { t.handle = nullptr; continue; }
                DwmQueryThumbnailSourceSize(t.handle, &t.source);
            }
            const bool cover = item.kind == dock::Kind::Window && ports.cover && ports.cover(item);
            // A snapshot from just before minimizing replaces DWM's image (grey for some apps).
            const auto snapshot = BarSnapshot(item);
            const auto box = WindowBox(i, snapshot ? SIZE{static_cast<LONG>(snapshot->width), static_cast<LONG>(snapshot->height)} : t.source);
            const LONG dx = overlayOrigin.x - barOrigin.x, dy = overlayOrigin.y - barOrigin.y;
            const RECT shown{static_cast<LONG>(std::lround(Px(box.x))) + dx, static_cast<LONG>(std::lround(Px(box.y))) + dy,
                             static_cast<LONG>(std::lround(Px(box.x + box.width))) + dx,
                             static_cast<LONG>(std::lround(Px(box.y + box.height))) + dy};
            const bool visibleNow = show && !cover && !snapshot && shown.right > shown.left + 1 && shown.bottom > shown.top + 1;
            if (visibleNow == t.visible && EqualRect(&shown, &t.shown) && t.opacity == LayerOpacity()) continue;
            DWM_THUMBNAIL_PROPERTIES p{};
            p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            p.rcDestination = shown;
            p.fVisible = visibleNow;
            p.opacity = LayerOpacity();
            p.fSourceClientAreaOnly = FALSE;
            if (SUCCEEDED(DwmUpdateThumbnailProperties(t.handle, &p))) {
                t.shown = shown; t.visible = visibleNow; t.opacity = p.opacity;
            }
        }
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (live.count(it->first)) { ++it; continue; }
            if (it->second.handle) DwmUnregisterThumbnail(it->second.handle);
            it = thumbnails.erase(it);
        }
    }
    // Snapshots published by the minimize animation, re-read when their serial changes.
    struct CachedSnapshot {
        LONG serial = -1;
        std::shared_ptr<const WidgetBitmap> image;
        ULONGLONG checked = 0;
        std::string programKey;
    };
    std::map<std::uint64_t, CachedSnapshot> snapshots;
    void PruneSnapshots() {
        if (snapshots.empty()) return;
        std::set<std::uint64_t> windows;
        std::set<std::string> programs;
        for (const auto& item : items) {
            if (item.kind == dock::Kind::Window) windows.insert(item.window);
            else if (item.kind == dock::Kind::Running || item.kind == dock::Kind::Pinned) {
                programs.insert(dock_sources::PathKey(item.target.empty() ? item.path : item.target));
                if (!item.runningProgram.empty()) programs.insert(dock_sources::PathKey(item.runningProgram));
            }
        }
        // Keep a live minimized window's last image: DWM may no longer have
        // usable pixels for it. Historical windows and removed programs do
        // not need that protection, and must not accumulate for a Dock session.
        for (auto it = snapshots.begin(); it != snapshots.end();) {
            if (!IsWindow(reinterpret_cast<HWND>(it->first)) ||
                (!windows.count(it->first) && !programs.count(it->second.programKey)))
                it = snapshots.erase(it);
            else ++it;
        }
    }
    std::shared_ptr<const WidgetBitmap> Snapshot(std::uint64_t window, const std::string& program) {
        if (!window || !IsWindow(reinterpret_cast<HWND>(window))) {
            snapshots.erase(window);
            return nullptr;
        }
        const auto programKey = dock_sources::PathKey(program);
        auto& cached = snapshots[window];
        if (cached.programKey != programKey) {
            cached = {};
            cached.programKey = programKey;
        }
        const auto now = GetTickCount64();
        if (cached.checked && now - cached.checked < 250) return cached.image;
        cached.checked = now;
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, dock_slots::SnapshotName(window).c_str());
        if (!mapping) { cached.serial = -1; cached.image.reset(); return nullptr; }
        const auto* view = static_cast<const unsigned char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, dock_slots::SnapshotBytes));
        if (view) {
            const auto& header = *reinterpret_cast<const dock_slots::SnapshotHeader*>(view);
            const LONG serial = header.serial;
            const LONG w = header.width, h = header.height;
            if (!(serial & 1) && serial != cached.serial && w > 0 && h > 0 && w <= dock_slots::SnapshotSide && h <= dock_slots::SnapshotSide) {
                auto image = std::make_shared<WidgetBitmap>();
                image->width = static_cast<unsigned>(w);
                image->height = static_cast<unsigned>(h);
                image->pixels.resize(static_cast<std::size_t>(w) * h);
                std::memcpy(image->pixels.data(), view + sizeof(dock_slots::SnapshotHeader), image->pixels.size() * 4);
                MemoryBarrier();
                if (header.serial == serial) { cached.serial = serial; cached.image = std::move(image); }
            }
            UnmapViewOfFile(view);
        }
        CloseHandle(mapping);
        return cached.image;
    }
    void ReleaseThumbnails() {
        snapshots.clear();
        for (auto& [window, t] : thumbnails)
            if (t.handle) DwmUnregisterThumbnail(t.handle);
        thumbnails.clear();
    }
    bool EnsureGhost() {
        if (ghost) return true;
        if (!Register(GhostClass)) return false;
        ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
                                GhostClass, L"Lume Dock", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
        if (!ghost) return false;
        window_layer::Register(ghost,window_layer::Kind::Popup,icons);
        ghostCanvas = std::make_unique<WidgetCanvas>();
        return true;
    }
    // The dragged icon under the pointer, with "移除" above it once releasing
    // would take it off the Dock.
    void PaintGhost() {
        if (dragged >= items.size() || !EnsureGhost()) return;
        const auto& item = items[dragged];
        const float size = IconSize * DragScale, labelHeight = 26, labelGap = 8;
        const float width = std::max(size, 88.f), height = labelHeight + labelGap + size;
        if (!ghostCanvas->Begin(width, height, dpi)) return;
        const WidgetRect r{(width - size) / 2, labelHeight + labelGap, size, size};
        if (const auto bitmap = Icon(item)) ghostCanvas->ImageBitmap(bitmap, r, removing ? .8f : 1.f);
        else ghostCanvas->Rounded(r, size * .22f, 0xffffff, .14f);
        if (organizerDrop || removing) {
            const std::wstring label = organizerDrop ? dock_ui::Text(L"添加到收纳", L"新增至收納", L"Add to collection") :
                item.kind == dock::Kind::Running ? dock_ui::Text(L"关闭窗口", L"關閉視窗", L"Close window") : dock_ui::Text(L"移除图标", L"移除圖示", L"Remove icon");
            SetWindowTextW(ghost, label.c_str());
            const float labelWidth = ghostCanvas->MeasureText(label, 12) + 22;
            const WidgetRect pill{(width - labelWidth) / 2, 0, labelWidth, labelHeight};
            ghostCanvas->Rounded(pill, 8, 0x1c1c1e, .78f);
            ghostCanvas->Text(label, pill, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
        }
        if (!ghostCanvas->Finish(ghostBitmap)) return;
        const auto slot = Physical({dragX - grabOffset * DragScale, dragY - grabOffsetY * DragScale, size, size});
        const float left = slot.x - (width - size) / 2;
        const float top = slot.y - (labelHeight + labelGap);
        const POINT origin{overlayOrigin.x + static_cast<LONG>(std::lround(Px(left))),
                           overlayOrigin.y + static_cast<LONG>(std::lround(Px(top)))};
        if (ghostSurface.Present(ghost, ghostBitmap, &origin) && !IsWindowVisible(ghost))
            ShowWindow(ghost, SW_SHOWNOACTIVATE);
    }
    void HideGhost() { if (ghost) ShowWindow(ghost, SW_HIDE); }
    // The mirrored portion is cached for the current ratio.
    std::shared_ptr<const WidgetBitmap> Mirror(const std::shared_ptr<const WidgetBitmap>& source) {
        const auto found = mirrors.find(source.get());
        if (found != mirrors.end()) return found->second.second;
        auto result=std::make_shared<const WidgetBitmap>(MakeDockReflection(*source, look.reflectionRatio, look.edge));
        mirrors[source.get()] = {source, result};
        return result;
    }
    void DrawLabel(std::size_t i) {
        const auto& m = motion[Key(items[i])];
        const float size = IconSize * m.scale.value;
        const auto icon = IconRect(i);
        const float textSpace = Vertical() ? (look.edge == dock::Edge::Left ? SurfaceDepth - icon.x - size : icon.x) - 28 : 220;
        const auto text = FitText(*iconCanvas, OrganizerWide(items[i].name), std::max(24.f, textSpace), 12);
        const float width = iconCanvas->MeasureText(text, 12) + 20, height = 24;
        float x = icon.x + (size - width) / 2, y = icon.y + (size - height) / 2;
        switch (look.edge) {
        case dock::Edge::Top: y = icon.y + size + 8; break;
        case dock::Edge::Left: x = icon.x + size + 8; break;
        case dock::Edge::Right: x = icon.x - width - 8; break;
        default: y = icon.y - height - 8; break;
        }
        x = std::clamp(x, 0.f, std::max(0.f, (Vertical() ? SurfaceDepth : overlayWidth) - width));
        y = std::clamp(y, 0.f, std::max(0.f, (Vertical() ? overlayWidth : SurfaceDepth) - height));
        iconCanvas->Rounded({x, y, width, height}, 8, 0x1c1c1e, .72f);
        iconCanvas->Text(text, {x, y, width, height}, 12, 0xffffff, .95f, false, WidgetTextAlign::Center);
    }
    // Animated hit test in icon-layer coordinates.
    std::size_t HitAt(float x, float y) {
        if (y < Headroom - IconSize * (MaxScale - 1) || y > Headroom + BarHeight || x < barLeft || x > barLeft + barWidth)
            return None;
        for (const auto i : order) {
            if (items[i].kind == dock::Kind::Separator) continue;
            const float left = barLeft + Visual(i);
            const float width = ItemWidth(items[i], motion[Key(items[i])].scale.value);
            const float top = Headroom - IconSize * (MaxScale - 1), bottom = Headroom + BarHeight;
            if (y >= top && y <= bottom && x >= left - Spacing() / 2 && x < left + width + Spacing() / 2) return i;
        }
        return None;
    }
    float Dip(LPARAM l, bool vertical) const {
        const auto value = static_cast<float>((vertical != Vertical()) ? GET_Y_LPARAM(l) : GET_X_LPARAM(l)) * 96 / dpi;
        return vertical && (look.edge == dock::Edge::Top || look.edge == dock::Edge::Left) ? SurfaceDepth - value : value;
    }
    void Pointer(float x, float y) {
        hovering = dragged != None || (y >= Headroom && y <= Headroom + BarHeight && x >= barLeft && x <= barLeft + barWidth) ||
                   (hover != None && y >= Headroom - IconSize * (MaxScale - 1));
        pointerX = x;
        pointerY = y;
        hover = hovering ? HitAt(x, y) : None;
        SyncPreview();
        Animate();
    }
    void RefreshPointer(float fallbackX = -1e9f, float fallbackY = -1e9f) {
        if (!icons || !visible) return;
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            RECT bounds{};
            GetWindowRect(icons, &bounds);
            if (PtInRect(&bounds, cursor)) {
                POINT client = cursor;
                ScreenToClient(icons, &client);
                const LPARAM position = MAKELPARAM(client.x, client.y);
                Pointer(Dip(position, false), Dip(position, true));
                return;
            }
        }
        if (fallbackX > -1e8f && fallbackY > -1e8f) Pointer(fallbackX, fallbackY);
        else Leave();
    }
    void Leave() { hovering = false; hover = None; SyncPreview(); Animate(); }
    // Pinned insertion slot for a point in icon-layer DIPs, against the rest
    // layout centred where the bar is now. Animated positions are not used: they
    // still carry hover magnification when a drag starts and skew the slot.
    std::size_t SlotAt(float x, std::size_t skip) const {
        const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
        return DropSlot(items, x - restLeft, skip, Spacing());
    }
    std::size_t TargetAt(float x, std::size_t skip) const {
        // Use the current preview order so the insertion threshold follows
        // the icons that have already made room for the dragged item.
        const auto primary = Primary(skip);
        std::size_t slot = 0;
        for (const auto i : primary) {
            const auto found = motion.find(Key(items[i]));
            const float scale = found == motion.end() ? 1.f : found->second.scale.value;
            const float center = barLeft + layoutX[i] + IconSize * scale / 2;
            if (x >= center) ++slot;
        }
        return std::min(slot, primary.size());
    }
    struct PlaceTarget {
        std::size_t pinnedSlot = None;
        std::size_t lumePosition = None;
    };
    PlaceTarget PersistenceTarget(std::size_t skip, std::size_t insertion) const {
        auto primary = Primary(skip);
        insertion = std::min(insertion, primary.size());
        primary.insert(primary.begin() + static_cast<std::ptrdiff_t>(insertion), skip);
        PlaceTarget target;
        std::size_t pinnedBefore = 0;
        for (std::size_t i = 0; i < primary.size(); ++i) {
            const auto kind = items[primary[i]].kind;
            if (primary[i] == skip && (kind == dock::Kind::Pinned || kind == dock::Kind::Running))
                target.pinnedSlot = pinnedBefore;
            if (kind == dock::Kind::Lume)
                target.lumePosition = pinnedBefore;
            if (kind == dock::Kind::Pinned || (primary[i] == skip && kind == dock::Kind::Running))
                ++pinnedBefore;
        }
        return target;
    }
    // Centre of the dragged icon as drawn.
    float DraggedCentre() const {
        const auto found = motion.find(Key(items[dragged]));
        const float scale = found == motion.end() ? 1.f : found->second.scale.value;
        return dragX - grabOffset * scale + IconSize * scale / 2;
    }
    // Input distances are measured on the screen. Resizing or repositioning
    // the layered window must not turn a stationary press into a drag.
    bool WithinPress(LPARAM l) const {
        POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        return ClientToScreen(icons, &screen) && std::abs(screen.x - pressScreen.x) <= dragTolerance.cx &&
               std::abs(screen.y - pressScreen.y) <= dragTolerance.cy;
    }
    void CancelPress() {
        pressed = None;
        minimizeCandidate = nullptr;
        if (dragged != None) EndDrag(false);
        if (icons && GetCapture() == icons) ReleaseCapture();
    }
    void BeginDrag() {
        dragged = pressed;
        pinningRunning = false;
        const float scale = motion[Key(items[dragged])].scale.value;
        POINT pressPoint = pressScreen;
        ScreenToClient(icons, &pressPoint);
        const auto start = MAKELPARAM(pressPoint.x, pressPoint.y);
        grabOffset = std::clamp(Dip(start, false) - (barLeft + Visual(dragged)), 0.f, IconSize * scale) / scale;
        const float top = Headroom + BarHeight - IconBottom - IconSize * scale - motion[Key(items[dragged])].lift.value;
        grabOffsetY = std::clamp(Dip(start, true) - top, 0.f, IconSize * scale) / scale;
        removing = false;
        organizerDrop = nullptr;
        dropSlot = TargetAt(DraggedCentre(), dragged);
        Reorder(DisplayOrder());
        Animate();
    }
    void Drag(float x, float y) {
        dragX = x;
        dragY = y;
        const auto& item = items[dragged];
        const auto pointer = ScreenRect(Physical({x, y, 0, 0}));
        organizerDrop = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
            ? OrganizerDropTarget::ShelfAt({pointer.left, pointer.top}) : nullptr;
        // Shortcuts leave the Dock; running items request their windows to close.
        const bool outside = y < Headroom - RemoveDistance || y > Headroom + BarHeight + RemoveDistance || x < barLeft - RemoveDistance ||
                             x > barLeft + barWidth + RemoveDistance;
        const bool nextRemoving = !organizerDrop && outside && Removable(item);
        if (nextRemoving != removing) {
            removing = nextRemoving;
            if (!removing) {
                dropSlot = TargetAt(DraggedCentre(), dragged);
                Reorder(DisplayOrder());
            }
        }
        if (organizerDrop || removing) { collectTarget = discardTarget = None; Animate(); return; }
        const auto hit = HitAt(x, y);
        collectTarget = hit != None && items[hit].kind == dock::Kind::Collection &&
            items[dragged].kind == dock::Kind::Pinned ? hit : None;
        if (collectTarget != None) { discardTarget = None; Animate(); return; }
        // Pinned icons and Lume can be dropped on the Recycle Bin to leave the Dock.
        const auto previousDiscardTarget = discardTarget;
        discardTarget = hit != None && hit != dragged && AcceptsDrop(hit) &&
            (items[dragged].kind == dock::Kind::Pinned || items[dragged].kind == dock::Kind::Lume ||
             items[dragged].kind == dock::Kind::StartMenu) ? hit : None;
        if (discardTarget != previousDiscardTarget) RequestPaint();
        if (discardTarget != None) { Animate(); return; }
        if (items[dragged].kind == dock::Kind::StartMenu) { Animate(); return; }
        const bool wasPinning = pinningRunning;
        if (items[dragged].kind == dock::Kind::Running) {
            const auto divider = std::find_if(items.begin(), items.end(), [](const auto& item) { return item.kind == dock::Kind::Separator; });
            const float restLeft = barLeft + (barWidth - RestWidth()) / 2;
            pinningRunning = divider != items.end() && x < restLeft + Slot(items, static_cast<std::size_t>(divider - items.begin()), Spacing()).x;
        }
        const auto target = TargetAt(DraggedCentre(), dragged);
        if (wasPinning != pinningRunning || target != dropSlot) {
            dropSlot = target;
            Reorder(DisplayOrder());
        }
        Animate();
    }
    void EndDrag(bool commit) {
        const auto from = dragged;
        if (from == None) return;
        const auto group = collectTarget < items.size() ? items[collectTarget].path : std::string{};
        const auto sourcePath = items[from].path;
        const bool removed = removing && Removable(items[from]);
        const bool onBin = discardTarget < items.size();
        const bool discard = onBin || removed;
        const auto bin = onBin && commit ? items[discardTarget] : dock::Item{};
        const auto discarded = items[from];
        RecycleVisual visual;
        if (onBin && commit && ports.recycleItem && pendingRecycle.target.empty()) {
            const float size = IconSize * DragScale;
            const auto span = ScreenRect(Physical({dragX - grabOffset * DragScale,
                                                  dragY - grabOffsetY * DragScale, size, size}));
            visual = {bin.path, {(span.left + span.right) / 2, (span.top + span.bottom) / 2}, Icon(discarded)};
        }
        const auto committedOrder = DisplayOrder();
        collectTarget = None;
        discardTarget = None;
        organizerDrop = nullptr;
        removing = false;
        HideGhost();
        const auto target = PersistenceTarget(from, dropSlot);
        const auto originalPinned =
            items[from].kind == dock::Kind::Pinned ? items[from].orderIndex : None;
        const auto originalLume = [&] {
            for (const auto& item : items)
                if (item.kind == dock::Kind::Lume) return item.orderIndex;
            return None;
        }();
        const bool changed = items[from].kind == dock::Kind::Running ? pinningRunning : items[from].kind == dock::Kind::Lume
                                 ? target.lumePosition != originalLume
                                 : items[from].kind == dock::Kind::Pinned
                                       ? target.pinnedSlot != originalPinned || target.lumePosition != originalLume
                                       : target.pinnedSlot != None;
        // Leave the icon where it was released; its offset springs it home.
        auto& m = motion[Key(items[from])];
        m.offset.value = (dragX - grabOffset * m.scale.value) - (barLeft + layoutX[from]);
        // ...and from the height it was released at, so it drops back into the row.
        const float restTop = Headroom + BarHeight - IconBottom - IconSize * m.scale.value;
        m.lift.value = std::clamp(restTop - (dragY - grabOffsetY * DragScale), -60.f, 600.f);
        if (removed) m.scale.value = 0;
        if (commit && !discard && !pinningRunning && items[from].kind == dock::Kind::Running) {
            runningOrder.clear();
            for (const auto index : committedOrder)
                if (index < items.size() && items[index].kind == dock::Kind::Running)
                    runningOrder.push_back(Key(items[index]));
        }
        dragged = None;
        Reorder(commit && !discard && !pinningRunning && group.empty() ? committedOrder : RestOrder());
        pinningRunning = false;
        Animate();
        if (commit && onBin && ports.recycleItem) {
            if (hasPending) Show(std::move(pending), pendingLook);
            if (!visual.target.empty()) {
                pendingRecycle = std::move(visual);
                if (!ports.recycleItem(discarded, bin)) CompleteRecycle(bin.path, false);
            }
            return;
        }
        if (commit && discard && ports.discard) {
            if (hasPending) Show(std::move(pending), pendingLook);
            ports.discard(discarded);
            return;
        }
        if (commit && !group.empty() && ports.collect) {
            if (!ports.collect(sourcePath, group) && hasPending) Show(std::move(pending), pendingLook);
        }
        else if (commit && changed && ports.place)
            ports.place(from, target.pinnedSlot, target.lumePosition);
        if (hasPending) Show(std::move(pending), pendingLook);
    }
    void DragOver(const OrganizerDropFeedback& feedback) {
        if (!visible) return;
        if (feedback.phase == OrganizerDropFeedback::Phase::Leave || !feedback.supported) {
            gapSlot = None;
            dropCollection.clear();
            RecycleHover({});
            Animate();
            return;
        }
        const auto point = MAKELPARAM(feedback.point.x, feedback.point.y);
        const float x = Dip(point, false);
        const auto hit = HitAt(x, Dip(point, true));
        const bool bin = hit != None && !feedback.hasShellLocations && AcceptsDrop(hit);
        dropCollection = hit != None && (items[hit].kind == dock::Kind::Collection || bin) ? items[hit].path : std::string{};
        RecycleHover(bin ? items[hit].path : std::string{});
        if (!dropCollection.empty()) {
            gapSlot = hover = None;
            hovering = false;
            HidePreview();
            Animate();
            return;
        }
        const auto slot = SlotAt(x, None);
        gapSlot = slot;
        if (slot != lastGapSlot) {
            // Moving an open gap: icons keep their screen place and slide over.
            std::vector<float> before(items.size(), 0);
            const bool had = layoutX.size() == items.size();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i) before[i] = barLeft + Visual(i);
            lastGapSlot = slot;
            Layout();
            if (had)
                for (std::size_t i = 0; i < items.size(); ++i)
                    motion[Key(items[i])].offset.value = before[i] - (barLeft + layoutX[i]);
        }
        hovering = false;
        hover = None;
        Animate();
    }
    bool AcceptsDrop(std::size_t index) const {
        return index < items.size() && items[index].kind == dock::Kind::Pinned && ports.acceptsDrop && ports.acceptsDrop(items[index]);
    }
    bool DropPaths(const std::vector<std::string>& paths, POINT point) {
        const auto position = MAKELPARAM(point.x, point.y);
        const auto hit = HitAt(Dip(position, false), Dip(position, true));
        // A shell item is a location to pin, including when it lands over
        // the Recycle Bin. Keep its shared shortcut out of file operations.
        if (hit != None && AcceptsDrop(hit) &&
            std::none_of(paths.begin(), paths.end(), IsManagedShellLocationShortcut)) {
            const auto target = items[hit];  // The port may refresh items.
            dropCollection.clear(); RecycleHover({}); gapSlot = None; gap = {0, 0}; Animate();
            if (paths.empty() || !ports.dropOnto || !pendingRecycle.target.empty()) return false;
            POINT release = point;
            if (!ClientToScreen(icons, &release)) {
                release = {overlayOrigin.x + point.x, overlayOrigin.y + point.y};
            }
            pendingRecycle = {target.path, release, paths.size() == 1 ? Icon({dock::Kind::Pinned, paths.front(), {}}) : nullptr,
                              paths.size() > 1};
            if (ports.dropOnto(paths, target)) return true;
            CompleteRecycle(target.path, false);
            return false;
        }
        const auto group = hit != None && items[hit].kind == dock::Kind::Collection ? items[hit].path : std::string{};
        dropCollection.clear();
        RecycleHover({});
        const auto slot = SlotAt(Dip(position, false), None);
        gapSlot = None;
        // The new icons take the open gap's place, so it closes at once.
        gap = {0, 0};
        Animate();
        if (!group.empty()) return ports.dropCollection && ports.dropCollection(paths, group);
        return ports.drop && ports.drop(paths, slot);
    }
    void Stop() {
        visible = false;
        hiddenByLaunchpad = warmingLaunchpadReturn = false;
        launchpadReturnOpacity = 0;
        launchpadReturnTint.Snap(0.f);
        paintPending=false;
        desktopLayer.Stop();
        dragged = pressed = hover = gapSlot = None;
        collectTarget = discardTarget = None; dropCollection.clear();
        recycleHover.clear();
        pendingRecycle = recycling = {};
        removing = false;
        ReleaseThumbnails();
        ReleaseSlots();
        HidePreview();
        if (preview) { auto old = preview; preview = nullptr; DestroyWindow(old); }
        if (ghost) { auto old = ghost; ghost = nullptr; DestroyWindow(old); }
        ghostSurface.Release();
        ghostCanvas.reset();
        clock.Pause();
        if (icons) RemovePropW(icons, lume::window_ids::FileDropProp);
        dropTarget.Detach();
        material.Detach();
        iconSurface.Release();
        barSurface.Release();
        if (icons) { auto old = icons; icons = nullptr; DestroyWindow(old); }
        if (bar) {
            auto old = bar;
            bar = nullptr;
            RemovePropW(old, lume::window_ids::DockHorizontalStageProp);
            RemovePropW(old, lume::window_ids::DockVerticalStageProp);
            DestroyWindow(old);
        }
        iconCanvas.reset();
        barCanvas.reset();
        motion.clear();
        layoutX.clear();
        order.clear();
    }
    static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, w, l);
        if (message == WM_NCHITTEST && self->hiddenByLaunchpad && (hwnd == self->icons || hwnd == self->bar))
            return HTTRANSPARENT;
        if (message == WM_NCDESTROY) { ForgetAcrylicWindow(hwnd); SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); return DefWindowProcW(hwnd, message, w, l); }
        if (message == WM_MOUSEACTIVATE) {
            // A click on the Dock moves on from a widget lifted over an application.
            if (hwnd == self->icons) desktop_level::Deselect();
            return MA_NOACTIVATE;
        }
        if (message == WM_WINDOWPOSCHANGING && (hwnd == self->icons || hwnd == self->bar))
            desktop_level::Changing(l);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) { PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint); return 0; }
        if (message == widget_corner::Message()) {
            if (hwnd == self->icons && self->visible) self->Paint();
            return 0;
        }
        if (message == desktop_level::Message()) {
            if (self->visible) self->RestackVisible();
            return 0;
        }
        if (message == LumeMaterialStatusChangedMessage && hwnd == self->bar) {
            self->CheckLaunchpadReturnMaterial();
            return 0;
        }
        if (hwnd == self->preview) {
            switch (message) {
            case WM_TIMER:
                if (w == PreviewCloseTimer) {
                    if (!self->closeChecks || !--self->closeChecks) KillTimer(hwnd, PreviewCloseTimer);
                    self->RefreshPreview();
                }
                return 0;
            case WM_MOUSEMOVE: {
                KillTimer(self->icons, PreviewLeaveTimer);
                self->previewLeaving = false;
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                self->PreviewHover(self->PreviewHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}));
                return 0;
            }
            case WM_MOUSELEAVE:
                self->previewPressed = {};
                self->PreviewHover({});
                if (self->previewIndex == None) return 0;
                self->previewLeaving = true;
                SetTimer(self->icons, PreviewLeaveTimer, 350, nullptr);
                return 0;
            case WM_LBUTTONDOWN: {
                const auto hit = self->PreviewHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                // A touch on a previously hidden close button must not close
                // an application. Reveal it first, then require a new press.
                if (hit.action == PreviewAction::Close && self->previewHot.window != hit.window) {
                    self->PreviewHover(hit);
                    return 0;
                }
                self->previewPressed = hit;
                if (hit.action != PreviewAction::None) SetCapture(hwnd);
                if (hit.action == PreviewAction::Close) self->DrawPreview();
                return 0;
            }
            case WM_CAPTURECHANGED:
            case WM_CANCELMODE:
                self->previewPressed = {};
                if (message == WM_CANCELMODE && GetCapture() == hwnd) ReleaseCapture();
                self->PreviewHover({});
                return 0;
            case WM_LBUTTONUP: {
                const auto hit = self->PreviewHit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                const auto down = std::exchange(self->previewPressed, PreviewTarget{});
                if (GetCapture() == hwnd) ReleaseCapture();
                self->PreviewHover(hit);
                if (hit.action != PreviewAction::None && hit == down) self->ActivatePreview(hit);
                return 0;
            }
            case WM_MOUSEWHEEL: {
                self->ChangePreviewPage(GET_WHEEL_DELTA_WPARAM(w) < 0);
                return 0;
            }
            }
            return DefWindowProcW(hwnd, message, w, l);
        }
        if (hwnd != self->icons) return DefWindowProcW(hwnd, message, w, l);
        if (message == DockDesktopLayer::Message || (message == WM_TIMER && w == DockDesktopLayer::FallbackTimer)) {
            self->desktopLayer.Consumed();
            if (self->visible) self->RestackVisible();
            return 0;
        }
        switch (message) {
        case WM_TIMER:
            if (w == PreviewTimer) {
                KillTimer(hwnd, PreviewTimer);
                const auto index = std::exchange(self->pendingPreview, None);
                if (index < self->items.size() && self->hover == index && self->hovering &&
                    self->dragged == None && self->visible) self->ShowPreview(index);
                return 0;
            }
            if (w == PreviewLeaveTimer) {
                KillTimer(hwnd, PreviewLeaveTimer);
                self->previewLeaving = false;
                POINT cursor{};
                if (!GetCursorPos(&cursor) || !self->ContainsPreviewPoint(cursor)) self->HidePreview();
                return 0;
            }
            break;
        case WM_CANCELMODE:
            self->CancelPress();
            self->HidePreview();self->HideGhost();self->hovering=false;self->hover=None;
            self->dropCollection.clear();self->gapSlot=None;self->RecycleHover({});
            self->RequestPaint();
            if (!self->recycling.started) self->clock.Pause();
            return 0;
        case FrameMessage: {
            self->clock.Consumed();
            if (!self->visible || self->hiddenByLaunchpad) { self->clock.Pause(); return 0; }
            // The bitmap path does a software draw, readback and layered-window
            // update. On high-refresh displays, skip surplus vblanks.
            if (AnimationSeconds() - self->lastFrame < MinFrameInterval) return 0;
            const bool tintMoving = self->launchpadReturnTint.Active(ui::MotionValue::Clock::now());
            const bool moving = self->Step();
            self->Paint();
            // An open drop gap only needs frames while it springs; DragHover
            // restarts the clock when the slot changes. Keeping it running
            // repainted the whole Dock at the display rate for as long as a
            // launchpad item hovered, on the thread that also moves that item.
            // Pointer messages restart the clock when a dragged icon moves.
            // Holding it still needs no software bitmap or vblank polling.
            if (self->previewSlideStart) self->PresentPreviewFrame();
            if (!moving && !self->previewSlideStart && !tintMoving) self->clock.Pause();
            return 0;
        }
        case PaintMessage:self->paintPending=false;if(self->visible)self->Paint();return 0;
        case WM_MOUSEMOVE: {
            const float x = self->Dip(l, false), y = self->Dip(l, true);
            if (self->pressed != None && Movable(self->items[self->pressed]) && (w & MK_LBUTTON)) {
                if (self->dragged == None && !self->WithinPress(l)) {
                    self->dragX = x;
                    self->dragY = y;
                    self->BeginDrag();
                }
                if (self->dragged != None) self->Drag(x, y);
            }
            self->Pointer(x, y);
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            TrackMouseEvent(&track);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->dragged == None) self->Leave();
            return 0;
        case WM_LBUTTONDOWN: {
            const auto hit = self->HitAt(self->Dip(l, false), self->Dip(l, true));
            self->pressScreen = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (!ClientToScreen(hwnd, &self->pressScreen)) return 0;
            // A small or crowded Dock must not shrink the user's drag threshold.
            const int tolerance = MulDiv(DragThreshold, static_cast<int>(std::max(self->dpi, self->monitorDpi)), 96);
            self->dragTolerance = {std::max(tolerance, GetSystemMetricsForDpi(SM_CXDRAG, self->monitorDpi)),
                                   std::max(tolerance, GetSystemMetricsForDpi(SM_CYDRAG, self->monitorDpi))};
            self->pressed = hit;
            const auto pressedAt = static_cast<DWORD>(GetMessageTime());
            self->minimizeCandidate = dock_sources::MinimizeCandidate(GetForegroundWindow(), pressedAt);
            if (self->animationTargets.OpenedSince(self->minimizeCandidate, pressedAt))
                self->minimizeCandidate = nullptr;
            self->HidePreview();
            if (hit != None) SetCapture(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            const bool wasDragging = self->dragged != None;
            const auto pressed = self->pressed;
            const auto candidate = self->minimizeCandidate;
            self->pressed = None;
            self->minimizeCandidate = nullptr;
            // End the drag before releasing capture, whose notification cancels drags.
            if (wasDragging) {
                POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ClientToScreen(hwnd, &screen);
                const auto item = self->items[self->dragged];
                const auto shelf = (item.kind == dock::Kind::Pinned || item.kind == dock::Kind::Running) && !item.path.empty()
                    ? OrganizerDropTarget::ShelfAt(screen) : nullptr;
                if (shelf) {
                    self->EndDrag(false);
                    if (GetCapture() == hwnd) ReleaseCapture();
                    OrganizerDropTarget::DropOnShelf(shelf, screen, {item.path});
                    return 0;
                }
                const float x = self->Dip(l, false), y = self->Dip(l, true);
                if (x != self->dragX || y != self->dragY) self->Drag(x, y);
                self->EndDrag(true);
                if (GetCapture() == hwnd) ReleaseCapture();
                return 0;
            }
            if (GetCapture() == hwnd) ReleaseCapture();
            // Magnification can move the icon away from a stationary pointer.
            // A longer movement still needs to end on the original item.
            if (pressed < self->items.size() && self->visible && self->ports.activate &&
                (self->WithinPress(l) || self->HitAt(self->Dip(l, false), self->Dip(l, true)) == pressed))
                self->ports.activate(pressed, candidate);
            return 0;
        }
        case WM_CAPTURECHANGED:
            self->pressed = None;
            self->minimizeCandidate = nullptr;
            if (self->dragged != None && reinterpret_cast<HWND>(l) != hwnd) self->EndDrag(false);
            return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE && self->pressed != None) { self->CancelPress(); return 0; }
            break;
        case WM_RBUTTONUP: {
            self->HidePreview();
            POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(hwnd, &point);
            // The wider drag targets include the bar's padding and icon gaps.
            // A context click there belongs to the Dock, not to the nearest icon.
            auto hit = None;
            for (const auto index : self->order) {
                if (self->items[index].kind == dock::Kind::Separator) continue;
                const auto bounds = self->ScreenRect(self->IconRect(index));
                if (PtInRect(&bounds, point)) { hit = index; break; }
            }
            if (self->ports.context) self->ports.context(hit, point);
            return 0;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            if (self->visible) {
                if (!self->Position()) {
                    self->visible = false;
                    return message == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, message, w, l);
                }
                self->Layout();
                if (self->Paint()) self->RestackVisible();
            }
            return message == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, message, w, l);
        case LumeAcrylicChangedMessage:
            if (self->look.acrylic && self->visible) self->Paint();
            return 0;
        case WM_SETTINGCHANGE:
            if (w == SPI_SETCLIENTAREAANIMATION) {
                BOOL animate = TRUE;
                if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) {
                    self->reducedMotion = !animate;
                    self->RequestPaint();
                }
            }
            if (w==SPI_SETDESKWALLPAPER && self->look.acrylic) InvalidateAcrylicWallpaper();
            if (w == SPI_SETWORKAREA && self->visible) {
                if (!self->Position()) { self->visible = false; break; }
                if (self->Paint()) self->RestackVisible();
            }
            break;
        }
        return DefWindowProcW(hwnd, message, w, l);
    }
};

DockWindow::DockWindow(HINSTANCE instance, DockWindowPorts ports) : impl_(std::make_unique<Impl>(instance, std::move(ports))) {}
DockWindow::~DockWindow() = default;
bool DockWindow::Show(std::vector<dock::Item> items, bool frosted) {
    DockAppearance look;
    look.frosted = frosted;
    return impl_->Show(std::move(items), look);
}
bool DockWindow::Show(std::vector<dock::Item> items, const DockAppearance& look) { return impl_->Show(std::move(items), look); }
void DockWindow::Stop() { impl_->Stop(); }
bool DockWindow::Paint() { return impl_->Paint(); }
void DockWindow::SetLaunchpadCover(bool hidden, bool closing) {
    auto& s = *impl_;
    if (hidden == s.hiddenByLaunchpad) {
        if (!hidden || closing == s.warmingLaunchpadReturn) return;
        s.warmingLaunchpadReturn = closing;
        if (closing) {
            // The owner stays hidden while the worker prepares its first frame.
            RemovePropW(s.bar, window_ids::DockLaunchpadCoverProp);
            if (s.visible && !s.look.transparent && !s.look.acrylic && !s.desktopLayer.Covered())
                s.PaintMaterial(s.Physical({s.barLeft, Headroom, s.barWidth, BarHeight}));
        } else {
            s.launchpadReturnOpacity = 0;
            s.launchpadReturnTint.Snap(0.f);
            SetPropW(s.bar, window_ids::DockLaunchpadCoverProp, LongToHandle(1));
            s.HideDockLayers();
            s.ResetMaterial();
        }
        return;
    }
    s.hiddenByLaunchpad = hidden;
    s.warmingLaunchpadReturn = false;
    s.launchpadReturnOpacity = 0;
    if (hidden) {
        s.launchpadReturnTint.Snap(0.f);
        SetPropW(s.bar, window_ids::DockLaunchpadCoverProp, LongToHandle(1));
        s.HidePreview();
        s.HideGhost();
        s.hovering = false;
        s.hover = None;
        s.clock.Pause();
        s.HideDockLayers();
        s.ResetMaterial();
        s.PublishSlots();
        return;
    }
    RemovePropW(s.bar, window_ids::DockLaunchpadCoverProp);
    if (!s.visible) return;
    // Present the completed foreground before making either HWND visible.
    // A cold or unavailable glass worker must never expose bare icons.
    s.launchpadReturnTint.Snap(!s.look.transparent && !s.look.acrylic ? .68f : 0.f);
    if (!s.Paint()) return;
    s.RestackVisible();
    if (!s.desktopLayer.Covered()) {
        s.SyncGlassVisibility();
        s.CheckLaunchpadReturnMaterial();
        s.Animate();
    }
}
void DockWindow::SetLaunchpadReturnOpacity(BYTE opacity) { impl_->PresentLaunchpadReturn(opacity); }
bool DockWindow::SummonTemporarily(bool allowFullscreen) {
    if (!impl_->visible || impl_->hiddenByLaunchpad || !impl_->icons || !impl_->bar) return false;
    // A fullscreen bypass can revive a suppressed glass surface.
    if (allowFullscreen && !impl_->desktopLayer.Summoned()) impl_->ResetMaterial();
    if (!impl_->desktopLayer.Summon(allowFullscreen)) {
        impl_->Paint();
        return false;
    }
    if (impl_->Paint()) return true;
    impl_->desktopLayer.Restore();
    return false;
}
bool DockWindow::IsTemporarilySummoned() const { return impl_->desktopLayer.Summoned(); }
bool DockWindow::OwnsInputWindow(HWND window) const {
    return window && (window == impl_->icons || window == impl_->bar || window == impl_->preview);
}
bool DockWindow::ContainsPreviewPoint(POINT screen) const { return impl_->ContainsPreviewPoint(screen); }
void DockWindow::RefreshPreview() { impl_->RefreshPreview(); }
const WidgetBitmap& DockWindow::PreviewBitmap() const { return impl_->previewBitmap; }
WidgetBitmap DockWindow::IconLayerBitmap() const {
    const auto& surface = impl_->iconSurface;
    WidgetBitmap frame{surface.Width(), surface.Height(), {}};
    if (const auto* pixels = surface.Pixels())
        frame.pixels.assign(pixels, pixels + static_cast<std::size_t>(frame.width) * frame.height);
    return frame;
}
void DockWindow::RestoreDesktopLayer() {
    const bool wasSummoned = impl_->desktopLayer.Summoned();
    const bool bypass = impl_->desktopLayer.FullscreenBypass();
    if (wasSummoned) {
        if (impl_->preview) {
            impl_->HidePreview();
            window_layer::SetFullscreenBypass(impl_->preview, false);
        }
    }
    impl_->desktopLayer.Restore(impl_->LayerOpacity() != 0);
    if (bypass || impl_->desktopLayer.Covered()) impl_->ResetMaterial();
    if (wasSummoned && !impl_->desktopLayer.Covered()) impl_->Paint();
}
void DockWindow::RequestPaint() {
    impl_->RequestPaint();
}
void DockWindow::RefreshLanguage() {
    impl_->RequestPaint();
    if (impl_->preview && IsWindowVisible(impl_->preview)) impl_->PaintPreview();
}
HWND DockWindow::Handle() const { return impl_->icons; }
HWND DockWindow::BarHandle() const { return impl_->bar; }
bool DockWindow::Visible() const { return impl_->visible; }
void DockWindow::RefreshDesktopLayer() { impl_->RestackVisible(); }
bool DockWindow::LayersVisible() const {
    // Hidden under a maximized window still counts: it returns by itself.
    return impl_->visible && impl_->icons && impl_->bar &&
           (impl_->hiddenByLaunchpad || impl_->desktopLayer.Covered() ||
            (IsWindowVisible(impl_->icons) && IsWindowVisible(impl_->bar)));
}
RECT DockWindow::ScreenBounds() const {
    RECT r{};
    if (impl_->bar) GetWindowRect(impl_->bar, &r);
    return r;
}
WidgetMaterialState DockWindow::MaterialState() const { return impl_->material.State(); }
bool DockWindow::Animating() const { return impl_->clock.Running(); }
float DockWindow::ScaleOf(std::size_t index) const {
    if (index >= impl_->items.size()) return 0;
    const auto found = impl_->motion.find(Key(impl_->items[index]));
    return found == impl_->motion.end() ? 0 : found->second.scale.value;
}
float DockWindow::GapOpen() const { return impl_->gap.value; }
bool DockWindow::Removing() const { return impl_->removing; }
std::optional<dock::Item> DockWindow::ItemAt(std::size_t index) const {
    return index < impl_->items.size() ? std::optional<dock::Item>{impl_->items[index]} : std::nullopt;
}
bool DockWindow::HasThumbnail(std::size_t index) const {
    if (index >= impl_->items.size() || !impl_->items[index].window) return false;
    const auto found = impl_->thumbnails.find(impl_->items[index].window);
    // A live DWM thumbnail, or the snapshot taken just before minimizing.
    return (found != impl_->thumbnails.end() && found->second.handle && found->second.visible) ||
           impl_->Snapshot(impl_->items[index].window, impl_->items[index].path) != nullptr;
}
std::wstring DockWindow::PreviewCaption(std::uint64_t window) const {
    for (const auto& card : impl_->previewCards)
        if (card.window == window) return card.caption;
    return {};
}
std::size_t DockWindow::CachedSnapshotCount() const { return impl_->snapshots.size(); }
bool DockWindow::HasCachedSnapshot(std::uint64_t window) const {
    const auto found = impl_->snapshots.find(window);
    return found != impl_->snapshots.end() && found->second.image != nullptr;
}
RECT DockWindow::IconBounds(std::size_t index) const {
    auto& s = *impl_;
    if (index >= s.items.size() || s.layoutX.size() != s.items.size()) return {};
    return s.ScreenRect(s.IconRect(index));
}
void DockWindow::RecordAppClick(std::size_t index, const std::string& program) {
    auto& s = *impl_;
    if (!s.look.animation || !s.visible || index >= s.items.size()) return;
    const auto& item = s.items[index];
    const auto window = item.kind == dock::Kind::Collection ? 0 :
        item.window ? item.window : item.animationWindows.empty() ? 0 : item.animationWindows.front();
    const auto key = window && !item.appId.empty() ? 0 : dock_slots::ProgramKey(OrganizerWide(program));
    if (item.kind != dock::Kind::Running && item.kind != dock::Kind::Window) {
        for (std::size_t i = 0; i < s.items.size(); ++i) {
            const auto& candidate = s.items[i];
            if (candidate.kind != dock::Kind::Running && candidate.kind != dock::Kind::Window) continue;
            if (!item.appId.empty() && item.appId != candidate.appId) continue;
            const auto& path = candidate.runningProgram.empty() ? candidate.path : candidate.runningProgram;
            const bool sameWindow = window && (candidate.window == window ||
                std::find(candidate.animationWindows.begin(), candidate.animationWindows.end(), window) != candidate.animationWindows.end());
            if ((sameWindow || (key && key == dock_slots::ProgramKey(OrganizerWide(path)))) &&
                s.animationTargets.RecordClick(key, window, s.AnimationRect(i))) return;
        }
    }
    s.animationTargets.RecordClick(key, window, s.AnimationRect(index));
}
bool DockWindow::DragHover(POINT screen) {
    auto& s = *impl_;
    if (!s.icons || !s.visible || s.hiddenByLaunchpad) return false;
    RECT bar{};
    GetWindowRect(s.bar, &bar);
    const int margin = static_cast<int>(s.Px(24));
    InflateRect(&bar, s.Vertical() ? margin : 0, s.Vertical() ? 0 : margin);
    if (!PtInRect(&bar, screen)) { DragLeave(); return false; }
    POINT client = screen;
    ScreenToClient(s.icons, &client);
    s.DragOver({OrganizerDropFeedback::Phase::Over, client, 1, true});
    return true;
}
void DockWindow::DragLeave() {
    auto& s = *impl_;
    if (s.gapSlot == None && s.dropCollection.empty()) return;
    s.DragOver({OrganizerDropFeedback::Phase::Leave, {}, 0, false});
}
std::size_t DockWindow::DragSlot() const { return impl_->gapSlot; }
std::string DockWindow::CollectionTarget() const { return impl_->dropCollection; }
bool DockWindow::DropPathsAt(const std::vector<std::string>& paths, POINT screen) {
    if (!impl_->visible || !impl_->icons || impl_->hiddenByLaunchpad) return false;
    ScreenToClient(impl_->icons, &screen);
    return impl_->DropPaths(paths, screen);
}
void DockWindow::CompleteRecycle(const std::string& targetPath, bool recycled) {
    impl_->CompleteRecycle(targetPath, recycled);
}
}  // namespace lume::platform::windows
