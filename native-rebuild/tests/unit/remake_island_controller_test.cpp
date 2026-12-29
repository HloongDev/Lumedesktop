#include "apps/settings-shell/island/island_controller.h"
#include "apps/shell/dynamic_island_session.h"
#include "platform/windows/dynamic_island/island_preview.h"
#include "platform/windows/dynamic_island/island_tools_data.h"
#include "core/dynamic_island/expanded_widgets.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <objbase.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
namespace fs = std::filesystem;
using lume::remake::IslandController;
using lume::platform::windows::IslandSize;
using lume::platform::windows::IslandClockStyle;
namespace layer = lume::platform::windows::window_layer;

void Check(bool condition, const char* why) {
    if (!condition) throw std::runtime_error(why);
}

// Simulate another process holding the temporary file. The adapter's cleanup
// must not turn a failed write into a successful one by deleting the blocker.
struct BlockWrite {
    explicit BlockWrite(const fs::path& path) : file(CreateFileW(path.c_str(), GENERIC_WRITE,
        0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr)) {
        Check(file != INVALID_HANDLE_VALUE, "hold atomic write destination");
    }
    ~BlockWrite() { CloseHandle(file); }
    HANDLE file;
};

unsigned WindowCount() {
    unsigned count = 0;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND hwnd, LPARAM data) -> BOOL {
        wchar_t type[80]{};
        GetClassNameW(hwnd, type, 80);
        if (std::wstring_view(type) == L"LumeWindowsDynamicIsland")
            ++*reinterpret_cast<unsigned*>(data);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&count));
    return count;
}

template<class Predicate>
bool PumpUntil(Predicate done) {
    const auto deadline = GetTickCount64() + 2500;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (done()) return true;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    } while (GetTickCount64() < deadline);
    return false;
}

void CheckMedia(const fs::path& root) {
    using namespace lume;
    using W = dynamic_island::ExpandedWidget;
    dynamic_island::Media media{7, "first", {}, L"Song", L"Artist", true, false, 35, 180};
    media.app = "fixture";
    media.canSeek = media.positionKnown = true;
    shell::DynamicIslandSessionOptions options;
    options.preferencesPath = (root / "media.json").u8string();
    options.toolsDefaults.clipboardEnabled = options.toolsDefaults.stashEnabled = false;
    options.displayDefaults.topmost = options.displayDefaults.compactCanvas = true;
    options.displayDefaults.hideFullscreen = options.displayDefaults.autoHide = false;
    int controls = 0, seeks = 0;
    double target = 0;
    int reads = 0;
    bool playerClosed = false;
    shell::DynamicIslandSession* nested = nullptr;
    options.externalMedia = [&]() -> std::optional<dynamic_island::Media> {
        ++reads;
        if (auto* active = nested) {
            nested = nullptr;
            active->RefreshExternalMedia();
        }
        if (playerClosed) return {};
        return media;
    };
    options.externalControl = [&](auto, const auto&) { ++controls; };
    options.externalSeek = [&](std::uint64_t session, std::string_view id, double seconds) {
        Check(session == media.session && id == media.id, "seek binds the external session and track");
        ++seeks;
        target = seconds;
        return true;
    };
    shell::DynamicIslandSession island(GetModuleHandleW(nullptr), options);
    island.UpdateExternal(media);
    island.Open();
    const auto hwnd = island.Handle();
    Check(hwnd != nullptr, "start media island");
    RECT client{};
    const auto settle = [&] {
        const auto start = GetTickCount64();
        Check(PumpUntil([&] {
            return GetTickCount64()-start >= 850 && GetClientRect(hwnd, &client) && client.bottom > 0;
        }), "wait for the expanded music layout");
    };
    settle();
    const auto at = [&](int x, int y = 109) {
        return MAKELPARAM(MulDiv(x, client.right, 372), MulDiv(y, client.bottom, 182));
    };
    const auto click = [&](LPARAM point) {
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, point);
    };
    click(at(186));
    Check(seeks == 1 && std::abs(target-90) < 1.5, "timeline click seeks halfway through the track");
    // The visible thumb extends past the left edge at the start of a track.
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(59));
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, at(250));
    media.position = 38;
    media.duration = 180.38;
    island.UpdateExternal(media);
    Check(GetCapture() == hwnd && seeks == 1, "a fractional duration update preserves the drag from the thumb edge");
    SendMessageW(hwnd, WM_LBUTTONUP, 0, at(186,140));
    Check(seeks == 2 && std::abs(target-90) < 1.5 && !controls, "releasing over play commits only a seek");
    media.duration = 180;
    island.UpdateExternal(media);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(100));
    SendMessageW(hwnd, WM_LBUTTONUP, 0, at(340));
    Check(seeks == 3 && target == 180 && GetCapture() != hwnd, "drag clamps to the track end");
    const auto cancel = [&](auto interrupt) {
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(100));
        Check(GetCapture() == hwnd, "seek captures the pointer");
        interrupt();
        Check(GetCapture() != hwnd, "cancel or media invalidation immediately releases capture");
        SendMessageW(hwnd, WM_LBUTTONUP, 0, at(186,140));
        Check(seeks == 3 && !controls, "cancelled gestures cannot affect playback");
    };
    cancel([] { ReleaseCapture(); });
    cancel([&] { SendMessageW(hwnd, WM_CANCELMODE, 0, 0); });
    cancel([&] { SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0); });
    cancel([&] {
        auto longer = media;
        longer.duration += 25;
        island.UpdateExternal(longer);
        island.UpdateExternal(media);
    });
    cancel([&] {
        auto other = media;
        other.id = "second";
        island.UpdateExternal(other);
        island.UpdateExternal(media);
    });
    cancel([&] { ++media.session; island.UpdateExternal(media); });
    cancel([&] { media.canSeek = false; island.UpdateExternal(media); });
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, at(313));
    Check(GetCapture() != hwnd, "a read-only endpoint is not the expand/collapse surface");
    SendMessageW(hwnd, WM_LBUTTONUP, 0, at(186,140));
    click(at(186));
    media.canSeek = true;
    media.positionKnown = media.canToggle = media.canNext = media.canPrevious = false;
    island.UpdateExternal(media);
    click(at(186));
    for (int x : {114,186,258}) click(at(x,140));
    media.positionKnown = media.canNext = true;
    island.UpdateExternal(media);
    click(at(258,140));
    Check(seeks == 3 && controls == 1, "disabled controls and unknown timeline are inert until capabilities change");
    auto display = island.Display();
    display.expandedWidgets = {W::Clock, W::Music};
    Check(island.SetDisplay(display), "show music in the second card");
    settle();
    const float scale = static_cast<float>(client.right) / 486.f;
    click(MAKELPARAM(std::lround(352*scale), client.bottom-std::lround(71.5f*scale)));
    Check(seeks == 4 && std::abs(target-90) < 2.5 && controls == 1, "workspace seek follows card placement and scale");
    media.duration = 100;
    media.playbackRate = 0;
    island.UpdateExternal(media);
    const auto center = MAKELPARAM(std::lround(352*scale), client.bottom-std::lround(71.5f*scale));
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, center);
    Check(GetCapture() == hwnd, "a 100-second track is initially seekable");
    media.percentage = true;
    island.UpdateExternal(media);
    Check(GetCapture() != hwnd, "changing units alone refreshes the island and cancels the drag");
    SendMessageW(hwnd, WM_LBUTTONUP, 0, center);
    click(center);
    Check(seeks == 5 && std::abs(target-50) < 1.5 && controls == 1,
          "the next drag uses the percentage and does not send the stale time");
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, center);
    Check(GetCapture() == hwnd, "the active percentage drag owns capture");
    const int before = reads;
    nested = &island;
    media.id = "new-song";
    island.RefreshExternalMedia();
    Check(reads == before + 1 && GetCapture() != hwnd, "a track event applies immediately without nested refresh");
    SendMessageW(hwnd, WM_LBUTTONUP, 0, center);
    click(center);
    Check(seeks == 6, "the very next click targets the new track");
    playerClosed = true;
    island.RefreshExternalMedia();
    click(center);
    Check(seeks == 6 && reads == before + 2, "an empty event clears the old player before another click");
    playerClosed = false;
    media.percentage = false;
    media.canPrevious = media.canNext = media.canToggle = true;
    island.UpdateExternal(media);
    display.expandedWidgets = {W::Music};
    for (const auto style : {platform::windows::IslandMusicStyle::Vinyl, platform::windows::IslandMusicStyle::WideVinyl}) {
        display.musicStyle = style;
        Check(island.SetDisplay(display), "select an interactive vinyl layout");
        island.Open();
        settle();
        const bool square = style == platform::windows::IslandMusicStyle::Vinyl;
        const float k = 144.f/190.f, width = 36 + k*(square?190.f:400.f);
        const auto point = [&](float x,float y) {
            return MAKELPARAM(std::lround((18+x*k)*client.right/width),
                std::lround((30+y*k)*client.bottom/188.f));
        };
        const int previousControls = controls, previousSeeks = seeks;
        for (float x : square ? std::array{65.f,95.f,125.f} : std::array{211.f,268.f,325.f}) {
            const auto button = point(x,square?95.f:149.f);
            SendMessageW(hwnd, WM_MOUSEMOVE, 0, button);
            click(button);
        }
        click(point(square?95.f:284.f,square?21.5f:112.5f));
        if(controls!=previousControls+3||seeks!=previousSeeks+1||std::abs(target-50)>=2)
            std::cerr<<"vinyl "<<(square?"square":"wide")<<" "<<client.right<<"x"<<client.bottom
                     <<" controls: "<<controls-previousControls<<" seeks: "<<seeks-previousSeeks<<" target: "<<target<<'\n';
        Check(controls == previousControls+3 && seeks == previousSeeks+1 && std::abs(target-50) < 2,
              "both vinyl layouts route three transport buttons and their own timeline");
    }
    const int finalReads=reads;
    island.Shutdown();
    island.RefreshExternalMedia();
    Check(reads == finalReads, "a queued event after shutdown is inert");
    dynamic_island::Model model;
    media.percentage = true;
    media.playbackRate = 1;
    media.lyrics = std::make_shared<const std::vector<dynamic_island::LyricCue>>();
    model.Update(media);
    Check(model.Playback().playbackRate == 0 && !model.Playback().lyrics,
          "percentage progress cannot drive a clock or timed lyrics");
    media.position = 101;
    model.Update(media);
    Check(!model.Playback().positionKnown && !model.Playback().canSeek, "reject invalid player percentages");
}

void CheckAddedStyles(const fs::path& root) {
    using namespace lume;
    using namespace platform::windows;
    using W=dynamic_island::ExpandedWidget;
    IslandWindow preview(GetModuleHandleW(nullptr),{});
    dynamic_island::Weather weather;
    weather.available=true;weather.temperature=8;weather.condition=L"阴";
    preview.SetWeather(weather);
    IslandDisplay display;
    display.expandedWidgets={W::Clock};
    const auto save=[&](const char* id){
        const auto frame=preview.Preview(display,true,0,IslandPreviewMode::Snapshot);
        Check(frame.width>0&&frame.height>0&&std::count_if(frame.pixels.pixels.begin(),frame.pixels.pixels.end(),
            [](auto pixel){return (pixel&0x00cccccc)>0x00262626;})>100,"the selected island style draws a visible foreground");
        Check(IslandPreviewRenderer::WritePng(frame.pixels,(root/(std::string(id)+".png")).wstring()),"save style evidence");
        return frame.width;
    };
    const auto firstClock=static_cast<std::size_t>(IslandClockStyle::AnalogClassic);
    unsigned squareWidth=0;
    for(std::size_t i=firstClock;i<IslandClockStyleIds.size();++i){
        display.clockStyle=static_cast<IslandClockStyle>(i);
        const auto width=save(IslandClockStyleIds[i]);
        if(i==firstClock)squareWidth=width;
        Check(display.clockStyle==IslandClockStyle::Gradient?width>squareWidth:width==squareWidth,
            "square time cards and the wide light clock keep their aspect ratios");
    }
    display.expandedWidgets={W::CalendarWeather};
    for(std::size_t i=static_cast<std::size_t>(IslandCalendarStyle::Tile);i<IslandCalendarStyleIds.size();++i){
        display.calendarStyle=static_cast<IslandCalendarStyle>(i);
        Check(save(IslandCalendarStyleIds[i])==squareWidth,"calendar styles occupy a square");
    }
    display.expandedWidgets={W::Music};
    display.musicStyle=IslandMusicStyle::Vinyl;
    Check(save("vinyl")==squareWidth,"square vinyl replaces the standard music player");
    display.musicStyle=IslandMusicStyle::WideVinyl;
    Check(save("wide-vinyl")>squareWidth,"wide vinyl fits its own row");

    IslandController controller;
    const auto file=(root/"styles.json").u8string();
    const auto open=[&]{return controller.Initialize(GetModuleHandleW(nullptr),file,{}, {},false);};
    Check(open(),"start isolated island settings");
    auto choice=controller.Display();
    for (const auto style : {IslandClockStyle::DayProgress, IslandClockStyle::Gradient}) {
        auto blocked = choice;
        blocked.clockStyle = style;
        Check(!controller.SetDisplay(blocked) && controller.Display() == choice,
              "a guest cannot enable a member clock");
    }
    for (const auto style : {IslandMusicStyle::Vinyl, IslandMusicStyle::WideVinyl}) {
        auto blocked = choice;
        blocked.musicStyle = style;
        Check(!controller.SetDisplay(blocked) && controller.Display() == choice,
              "a guest cannot enable a member record player");
    }
    controller.SetMembership(true);
    choice.expandedWidgets={W::Clock,W::CalendarWeather,W::Music};
    choice.clockStyle=IslandClockStyle::Gradient;choice.calendarStyle=IslandCalendarStyle::Progress;
    choice.musicStyle=IslandMusicStyle::WideVinyl;
    Check(controller.SetDisplay(choice)&&controller.NeedsWeather(),"new styles save with light clock weather demand");
    {
        BlockWrite lock(root/"styles-display.json.tmp");
        auto changed=choice;changed.musicStyle=IslandMusicStyle::Vinyl;
        Check(!controller.SetDisplay(changed)&&controller.Display()==choice,"failed vinyl style save keeps the selected styles");
    }
    auto fallback = choice;
    fallback.clockStyle = IslandClockStyle::Progress;
    fallback.musicStyle = IslandMusicStyle::Standard;
    {
        BlockWrite lock(root/"styles-display.json.tmp");
        controller.SetMembership(false);
        Check(controller.Running() && controller.PreviewDisplay() == fallback && !controller.NeedsWeather() &&
              controller.Display() == choice, "expiry reprojects free styles without a file write");
    }
    choice.hoverExpand = !choice.hoverExpand;
    fallback.hoverExpand = choice.hoverExpand;
    Check(controller.SetDisplay(choice), "a guest can still change hover behavior");
    controller.Shutdown();
    Check(open() && controller.Display() == choice && controller.PreviewDisplay() == fallback &&
          !controller.NeedsWeather(), "a guest restart hides member styles without losing the saved selection");
    controller.SetMembership(true);
    Check(controller.PreviewDisplay() == choice && controller.NeedsWeather(),
          "membership restores the selected clock, calendar and vinyl with their weather requirement");
    choice.clockStyle = IslandClockStyle::DayProgress;
    choice.musicStyle = IslandMusicStyle::Vinyl;
    Check(controller.SetDisplay(choice) && controller.PreviewDisplay() == choice, "enable the other member styles");
    controller.SetMembership(false);
    Check(controller.PreviewDisplay() == fallback, "day progress and square vinyl also fall back");
    choice.clockStyle=IslandClockStyle::Orbit;
    choice.musicStyle=IslandMusicStyle::Standard;
    Check(controller.SetDisplay(choice)&&!controller.NeedsWeather(),"square calendar and clock do not request weather");
    controller.SetMembership(true);
    Check(controller.PreviewDisplay() == choice, "an explicit free choice replaces the dormant member preference");
    controller.Shutdown();
    {
        std::ofstream out(root/"styles-display.json", std::ios::binary | std::ios::trunc);
        out << R"({"version":1,"calendarStyle":"chinese-almanac","musicStyle":"vinyl"})";
        Check(out.good(), "write legacy almanac settings");
    }
    Check(open() && controller.PreviewDisplay().calendarStyle == IslandCalendarStyle::Default &&
          controller.PreviewDisplay().musicStyle == IslandMusicStyle::Vinyl,
          "an old almanac falls back to the default calendar even for members");
    auto migrated = controller.Display();
    migrated.hoverExpand = !migrated.hoverExpand;
    Check(controller.SetDisplay(migrated) && controller.Display().calendarStyle == IslandCalendarStyle::Default,
          "the next edit retires the obsolete calendar style in storage");
    controller.Shutdown();
}

void CheckPreviews(IslandController& island, const unsigned& changes, const fs::path& root) {
    using Compact = lume::dynamic_island::CompactWidget;
    using Expanded = lume::dynamic_island::ExpandedWidget;
    const auto original = island.Display();
    auto chosen = original;
    chosen.shape = lume::platform::windows::IslandShape::Capsule;
    chosen.leftWidget = Compact::None;
    chosen.rightWidget = Compact::None;
    chosen.expandedWidgets = {Expanded::Clock};
    Check(island.SetDisplay(chosen), "apply a clock layout with empty compact slots");
    const auto visible = island.PreviewDisplay();
    Check(visible.leftWidget == Compact::None && visible.rightWidget == Compact::None &&
          visible.expandedWidgets == std::vector{Expanded::Clock}, "preview follows the live component filter");

    const auto owner = island.Handle();
    const auto previous = changes;
    const auto compact = island.Preview(false);
    const auto& pixels = compact.pixels.pixels;
    Check(compact.width && compact.height && !compact.animating &&
          pixels.size() == static_cast<std::size_t>(compact.width) * compact.height &&
          pixels.front() == 0 && pixels[(compact.height / 2) * compact.width + compact.width / 2] == 0xff000000u &&
          std::none_of(pixels.begin(), pixels.end(), [](auto px) { return (px & 0x00ffffffu) > 0x303030u; }),
          "empty compact preview has transparent corners and no sample artwork or bars");
    const auto clock = island.Preview(true);
    Check(!clock.animating && clock.height > compact.height && !clock.pixels.pixels.empty() &&
          island.Preview(false).pixels.pixels == pixels, "expanded content does not bleed into compact snapshots");
    Check(changes == previous && island.Handle() == owner && WindowCount() == 1 && island.Display() == chosen,
          "snapshot preserves the running island, settings and saved choices");

    auto glass = chosen;
    using lume::platform::windows::IslandMaterial;
    for (const auto shape : {lume::platform::windows::IslandShape::Capsule, lume::platform::windows::IslandShape::Standard}) {
        glass.shape = shape;
        for (const auto material : {IslandMaterial::Liquid, IslandMaterial::Frosted}) {
            glass.material = material;
            Check(island.SetDisplay(glass), "apply glass for the native preview");
            const auto frame = island.Preview(false);
            Check(frame.width && frame.height && !frame.pixels.pixels.empty(), "glass preview available");
            const auto center = [&](unsigned y) { return frame.pixels.pixels[y * frame.width + frame.width / 2]; };
            const auto middle = center(frame.height / 2);
            Check((center(1) >> 24) > 220 && (middle >> 24) > 155 && (middle >> 24) < 210 &&
                (middle & 0x00ffffffu) == 0 && (center(frame.height - 2) >> 24) < 55 &&
                frame.pixels.pixels[(frame.height - 2) * frame.width] == 0,
                "black glass shade fades to clear and respects the island silhouette");
        }
    }
    Check(island.SetDisplay(chosen), "restore ordinary material");
    chosen.expandedWidgets.push_back(Expanded::Todos);
    Check(island.SetDisplay(chosen) && island.Preview(true).width > clock.width,
          "adding a visible component widens the expanded preview");
    chosen.expandedWidgets.clear();
    Check(island.SetDisplay(chosen) && island.PreviewDisplay().expandedWidgets.empty(),
          "an explicitly empty layout stays empty without a sample music component");

    const auto bounds = [](const lume::platform::windows::IslandPreviewFrame& frame) {
        std::pair<unsigned, unsigned> result{frame.width, 0};
        for (unsigned y = 0; y < frame.height; ++y)
            for (unsigned x = 0; x < frame.width; ++x) {
                const auto pixel = frame.pixels.pixels[static_cast<std::size_t>(y) * frame.width + x];
                if ((pixel & 0x00ffffffu) > 0x303030u) {
                    result.first = std::min(result.first, x);
                    result.second = std::max(result.second, x);
                }
            }
        return result;
    };
    const auto centered = [&](const auto& frame) {
        const auto [left, right] = bounds(frame);
        return left < right && std::abs(static_cast<int>(left + right + 1) -
            static_cast<int>(frame.width)) <= 4;
    };
    chosen.leftWidget = Compact::Date;
    Check(island.SetDisplay(chosen) && island.PreviewDisplay().leftWidget == Compact::Date,
          "the native host exposes selected compact readouts");
    const auto single = island.Preview(false);
    Check(centered(single), "a single left-slot readout is centered");
    chosen.leftWidget = Compact::None;
    chosen.rightWidget = Compact::Date;
    Check(island.SetDisplay(chosen) && island.Preview(false).pixels.pixels == single.pixels.pixels,
          "a legacy right-only slot renders at the same center");
    chosen.leftWidget = Compact::Weekday;
    Check(island.SetDisplay(chosen), "two distinct compact slots apply");
    const auto pair = island.Preview(false);
    const auto [left, right] = bounds(pair);
    Check(left < pair.width / 3 && right > pair.width * 2 / 3,
          "two compact readouts occupy the left and right lanes");
    const auto pairedPixels = pair.pixels.pixels;
    std::swap(chosen.leftWidget, chosen.rightWidget);
    Check(island.SetDisplay(chosen) && island.Preview(false).pixels.pixels != pairedPixels,
          "swapping slots changes their rendered order");
    const auto saved = island.Display();
    auto rejected = saved;
    for (const auto invalid : {Compact::Files, Compact::Count, static_cast<Compact>(-1),
                               static_cast<Compact>(99), saved.rightWidget}) {
        rejected.leftWidget = invalid;
        Check(!island.SetDisplay(rejected) && island.Display() == saved,
              "retired, unknown and duplicate compact choices are rejected");
    }
    rejected = saved;
    rejected.leftWidget = Compact::Clock;
    const auto savedPreview = island.Preview(false).pixels.pixels;
    {
        BlockWrite lock(root / "dynamic-island-display.json.tmp");
        Check(!island.SetDisplay(rejected) && island.Display() == saved &&
              island.Preview(false).pixels.pixels == savedPreview,
              "a failed compact save restores the confirmed slots and preview");
    }
    const auto& catalog = IslandController::AvailableCompactWidgets();
    Check(catalog.size() == 29, "the compact catalog excludes the retired file widget");
    const auto snapshotChanges = changes;
    for (const auto widget : catalog) {
        const auto frame = island.PreviewCompactWidget(widget);
        Check(lume::dynamic_island::SelectableCompactWidget(widget) && frame.width && frame.height &&
              !frame.animating && frame.pixels.pixels.size() == static_cast<std::size_t>(frame.width) * frame.height,
              "each available compact widget has an isolated native snapshot");
    }
    Check(island.PreviewCompactWidget(Compact::Files).pixels.pixels.empty() &&
          island.PreviewCompactWidget(Compact::None).pixels.pixels.empty() &&
          island.Display() == saved && changes == snapshotChanges && island.Handle() == owner,
          "catalog previews preserve slots, callbacks and the live HWND");
    Check(island.SetDisplay(original), "restore display configuration after previews");
}

void Scenario(const fs::path& root) {
    const auto prefs = root / "dynamic-island.json";
    IslandController island;
    unsigned changes = 0, weatherRequests = 0;
    const auto initialize = [&] {
        const bool initialized = island.Initialize(GetModuleHandleW(nullptr), prefs.u8string(), [&] { ++changes; }, {}, false);
        island.SetWeatherRequestHandler([&] { ++weatherRequests; });
        return initialized;
    };
    const auto stopped = [&] {
        return !island.Enabled() && !island.Running() && !island.Handle() && !island.NeedsWeather() &&
               island.Monitors().empty() && WindowCount() == 0;
    };
    const auto blocked = root / "dynamic-island.json.tmp";
    {
        BlockWrite lock(blocked);
        Check(!initialize() && stopped() && !fs::exists(prefs), "failed first-start save rolls back the HWND");
    }
    Check(initialize() && fs::exists(prefs), "fresh startup enables the island without a settings click");
    const auto first = island.Handle();
    Check(IsWindow(first) && GetWindowThreadProcessId(first, nullptr) == GetCurrentThreadId() &&
          island.Enabled() && island.Running() && !island.Monitors().empty() &&
          (GetWindowLongPtrW(first, GWL_EXSTYLE) & WS_EX_NOACTIVATE) != 0, "active non-activating UI thread island");
    Check(island.SetEnabled(true) && island.Handle() == first && WindowCount() == 1, "idempotent enable");
    RECT before{};
    Check(PumpUntil([&] {
        return IsWindowVisible(first) && GetWindowRect(first, &before) && before.right - before.left > 1;
    }), "island composes a visible frame");

    const auto initial = island.Features();
    Check(!initial.toolsLoadFailed && !initial.tools.clipboardEnabled && !initial.tools.stashEnabled &&
          initial.tools.clipboardLimit == 100 && !(GetWindowLongPtrW(first, GWL_EXSTYLE) & WS_EX_ACCEPTFILES),
          "fresh remake keeps history and file drops off until explicitly enabled");
    const auto& initialNotices = initial.notices;
    Check(initialNotices.updateEnabled && initialNotices.messagesQQ && initialNotices.messagesWeChat &&
          initialNotices.messagesMail && initialNotices.messagePreview && !initialNotices.waterEnabled &&
          !initialNotices.weatherRain,
          "fresh remake enables the message options independently of scheduled reminders");
    auto display = island.Display();
    using Expanded = lume::dynamic_island::ExpandedWidget;
    using Compact = lume::dynamic_island::CompactWidget;
    using lume::platform::windows::IslandShape;
    Check(display.screen == -1 && display.screenIdentity.empty() && display.shape == IslandShape::Standard &&
          display.material == lume::platform::windows::IslandMaterial::None && display.scalePercent == 100 &&
          display.size == IslandSize::Standard && display.expandedSize == IslandSize::Standard &&
          display.topmost && !display.hoverExpand && display.hoverDelayMs == 700 && display.autoHide &&
          display.autoPopupEnabled && display.hideFullscreen && display.compactCanvas && display.compactWidgetsOnly &&
          display.compactPlayback && display.leftWidget == Compact::Clock && display.rightWidget == Compact::Date &&
          display.clockStyle == IslandClockStyle::Progress &&
          display.expandedWidgets == std::vector{Expanded::Clock, Expanded::Music, Expanded::CalendarWeather} &&
          island.NeedsWeather() && weatherRequests == 0, "standalone defaults load without a location prompt");
    auto custom = display;
    custom.hoverExpand = true;
    custom.hoverDelayMs = 250;
    custom.autoHide = custom.hideFullscreen = custom.autoPopupEnabled = false;
    custom.shape = IslandShape::Capsule;
    custom.scalePercent = 125;
    custom.size = IslandSize::Small;
    custom.expandedSize = IslandSize::Large;
    custom.topOffsetDip = 30;
    custom.expandedWidgets = {Expanded::Clock};
    Check(island.SetDisplay(custom) && island.ResetAppearance() && island.ResetAnimation() && island.ResetGeneral(),
          "reset each display group");
    display.expandedWidgets = {Expanded::Clock};
    Check(island.Display() == display && !island.NeedsWeather(), "display resets preserve the chosen layout");
    // Keep the fixture out of idle hiding while checking the position and weather transitions.
    display.autoHide = false;
    display.leftWidget = display.rightWidget = Compact::None;
    display.expandedWidgets.clear();
    Check(island.SetDisplay(display) && weatherRequests == 0, "clearing default components is not a weather request");
    const auto displayFile = root / "dynamic-island-display.json";
    const auto readDisplayFile = [&] {
        std::ifstream input(displayFile, std::ios::binary);
        std::string text;
        if (input) std::getline(input, text, '\0');
        return text;
    };
    display.clockStyle = IslandClockStyle::Pixel;
    Check(island.SetDisplay(display), "prepare a saved clock style before exercising all choices");
    for (const auto style : {IslandClockStyle::Simple, IslandClockStyle::Progress,
                             IslandClockStyle::Digital, IslandClockStyle::Date,
                             IslandClockStyle::Flip, IslandClockStyle::Pixel}) {
        const auto savedDisplay = display;
        const auto beforeFile = readDisplayFile();
        auto failed = savedDisplay;
        failed.clockStyle = style;
        {
            BlockWrite lock(root / "dynamic-island-display.json.tmp");
            Check(!island.SetDisplay(failed) && island.Display() == savedDisplay &&
                  readDisplayFile() == beforeFile,
                  "failed clock-style save rolls back the live display and file");
        }
        auto saved = savedDisplay;
        saved.clockStyle = style;
        Check(island.SetDisplay(saved) && island.Display() == saved,
              "clock style applies to the running remake island");
        display = saved;
        const auto persisted = readDisplayFile();
        Check(persisted.find(std::string("\"clockStyle\":\"") +
                  lume::platform::windows::IslandStyleId(style,lume::platform::windows::IslandClockStyleIds) + "\"") !=
                  std::string::npos,
              "clock style persists in the remake display file");
    }
    const auto rejectLayout = [&](const lume::platform::windows::IslandDisplay& candidate,
                                  const char* why) {
        const auto confirmed = island.Display();
        const auto confirmedFile = readDisplayFile();
        Check(!island.SetDisplay(candidate) && island.Display() == confirmed &&
              readDisplayFile() == confirmedFile && island.Running(), why);
    };
    const std::vector<Expanded> available{
        Expanded::Music, Expanded::CalendarWeather, Expanded::Todos, Expanded::Clock, Expanded::System};
    Check(IslandController::AvailableWidgetCount() == available.size() &&
          IslandController::AvailableWidgets() == available, "remake offers five widgets in category order");
    auto countdown = display;
    countdown.expandedWidgets = {Expanded::Countdown};
    rejectLayout(countdown, "a new countdown selection is unavailable even with room in the layout");
    auto fiveWidgets = display;
    fiveWidgets.expandedWidgets = available;
    Check(island.SetDisplay(fiveWidgets) && island.Display() == fiveWidgets,
          "the five-widget limit accepts a distinct released layout");
    display = fiveWidgets;
    auto sixWidgets = display;
    sixWidgets.expandedWidgets.push_back(Expanded::Countdown);
    rejectLayout(sixWidgets, "the sixth widget is rejected without changing the running display or file");
    auto duplicateWidget = display;
    duplicateWidget.expandedWidgets = {
        lume::dynamic_island::ExpandedWidget::Clock,
        lume::dynamic_island::ExpandedWidget::Clock};
    rejectLayout(duplicateWidget, "duplicate widgets are rejected without changing saved state");
    auto retiredWidget = display;
    retiredWidget.expandedWidgets = {lume::dynamic_island::ExpandedWidget::Focus};
    rejectLayout(retiredWidget, "a newly selected retired widget is rejected without changing saved state");
    auto invalidWidget = display;
    invalidWidget.expandedWidgets = {
        static_cast<lume::dynamic_island::ExpandedWidget>(99)};
    rejectLayout(invalidWidget, "unknown widget values are rejected without changing saved state");
    auto replacedRetiredWidget = display;
    replacedRetiredWidget.expandedWidgets = {
        lume::dynamic_island::ExpandedWidget::Clock,
        lume::dynamic_island::ExpandedWidget::Music,
        lume::dynamic_island::ExpandedWidget::CalendarWeather,
        lume::dynamic_island::ExpandedWidget::Todos,
        lume::dynamic_island::ExpandedWidget::Focus};
    rejectLayout(replacedRetiredWidget, "a changed five-widget layout cannot retain a retired entry");
    auto unsavedLayout = display;
    unsavedLayout.expandedWidgets.pop_back();
    const auto savedBeforeFailedLayout = readDisplayFile();
    {
        BlockWrite lock(root / "dynamic-island-display.json.tmp");
        Check(!island.SetDisplay(unsavedLayout) && island.Display() == display &&
              readDisplayFile() == savedBeforeFailedLayout && island.Running(),
              "a failed valid layout save restores the confirmed display and leaves its file intact");
    }
    display.expandedWidgets.clear();
    Check(island.SetDisplay(display), "restore the saved empty layout after boundary checks");
    Check(!island.NeedsWeather() && weatherRequests == 1, "adding a weather calendar signaled once, removing it released demand");
    CheckPreviews(island, changes, root);
    Check(!island.NeedsWeather() && weatherRequests == 1, "catalog previews never request location");

    auto compact = display;
    compact.rightWidget = Compact::Temperature;
    {
        BlockWrite lock(root / "dynamic-island-display.json.tmp");
        Check(!island.SetDisplay(compact) && !island.NeedsWeather() && weatherRequests == 1,
              "rejected weather edits do not request a city or consume data");
    }
    Check(island.SetDisplay(compact) && island.NeedsWeather() && weatherRequests == 2,
          "right-only compact weather is a consumer");
    const auto unavailable = island.Preview(false).pixels.pixels;
    const auto beforeWeather = changes;
    lume::dynamic_island::Weather reading;
    reading.enabled = reading.available = true;
    reading.temperature = 23;
    island.SetWeather(reading);
    Check(island.Preview(false).pixels.pixels != unavailable && changes == beforeWeather && weatherRequests == 2,
          "live compact previews receive host weather without initiating another settings request");
    island.SetWeather({});
    Check(island.Preview(false).pixels.pixels == unavailable, "clearing the city removes the previous reading");
    compact.leftWidget = Compact::Humidity;
    Check(island.SetDisplay(compact) && weatherRequests == 3, "adding another weather readout is an explicit request");
    std::swap(compact.leftWidget, compact.rightWidget);
    Check(island.SetDisplay(compact) && weatherRequests == 3, "sorting readouts does not request location");
    compact.leftWidget = Compact::WindSpeed;
    Check(island.SetDisplay(compact) && weatherRequests == 4, "replacing a weather readout requests location once");
    Check(island.SetDisplay(display) && !island.NeedsWeather() && weatherRequests == 4,
          "clearing all weather readouts stops consumption");

    display.expandedWidgets = {Expanded::Clock, Expanded::CalendarWeather};
    Check(island.SetDisplay(display) && island.NeedsWeather() && weatherRequests == 5, "show clock and calendar together");
    auto retired = display;
    retired.calendarStyle = lume::platform::windows::IslandCalendarStyle::ChineseAlmanac;
    Check(!island.SetDisplay(retired) && island.Display() == display && island.NeedsWeather() && weatherRequests == 5,
          "the retired almanac cannot replace the default calendar or request location");

    if (island.Monitors().size() > 1) {
        auto all = display;
        all.screen = 0;
        Check(island.SetDisplay(all) && WindowCount() == island.Monitors().size(), "one mirror per screen");
        auto specific = display;
        specific.screen = 2;
        Check(island.SetDisplay(specific) && WindowCount() == 1 &&
              island.Display().screenIdentity == lume::platform::windows::DisplayMonitorIdentity(island.Monitors()[1]),
              "select by stable monitor identity and retire unused mirrors");
        Check(island.SetDisplay(display) && WindowCount() == 1, "return to primary screen");
    }
    display.hoverExpand = false;
    display.lightOutline = true;
    display.expandedSize = IslandSize::Large;
    display.topOffsetDip = 40;
    Check(island.SetDisplay(display), "change island layout");
    const int offset = MulDiv(40, static_cast<int>(GetDpiForWindow(first)), 96);
    Check(PumpUntil([&] {
        RECT after{};
        return GetWindowRect(first, &after) && std::abs(after.top - before.top - offset) <= 1;
    }), "top offset changes the actual window position at this DPI");
    display.scalePercent = 125;
    display.leftWidget = lume::dynamic_island::CompactWidget::Clock;
    display.rightWidget = lume::dynamic_island::CompactWidget::Date;
    Check(island.SetDisplay(display) && island.Display() == display, "apply independent scale and panel sizes");
    auto rejected = display;
    rejected.scalePercent = 80;
    {
        BlockWrite lock(root / "dynamic-island-display.json.tmp");
        Check(!island.SetDisplay(rejected) && island.Display() == display && island.Running(),
              "display save failure restores live options");
    }
    rejected.scalePercent = 151;
    Check(!island.SetDisplay(rejected) && island.Display() == display, "reject invalid scale");
    {
        BlockWrite lock(root / "dynamic-island-notifications.json.tmp");
        Check(island.UpdateNoticesEnabled() && !island.SetUpdateNoticesEnabled(false) &&
              island.UpdateNoticesEnabled(), "reject unsaved notification change");
    }
    Check(island.SetUpdateNoticesEnabled(false) && !island.UpdateNoticesEnabled(), "turn off update notices");
    auto features=island.Features();
    Check(features.notices.messagesQQ && features.notices.messagesWeChat &&
          features.notices.messagesMail && features.notices.messagePreview,
          "changing update notifications preserves message settings");
    features.notices.messagesQQ=false;
    features.notices.messagesWeChat=false;
    features.notices.messagesMail=false;
    features.notices.messagePreview=false;
    features.notices.sleepTime="25:01";
    Check(!island.SaveNotifications(features.notices), "invalid bedtime rejected");
    features.notices.sleepTime="22:25";features.notices.waterEnabled=true;
    features.tools.history.days=30;features.tools.history.images=false;
    Check(island.SaveNotifications(features.notices)&&island.SaveTools(features.tools),"save native feature controls");
    display.compactPlayback=false;
    display.clockStyle=IslandClockStyle::Simple;
    Check(island.SetDisplay(display),"turn off compact playback without changing widgets");
    island.Shutdown();
    Check(!IsWindow(first) && stopped(), "shutdown closes all windows");
    Check(initialize() && island.Running() && island.Display() == display && !island.UpdateNoticesEnabled(),
          "restart restores compact order, expanded order, styles, appearance and notification choices");
    const auto restoredFeatures=island.Features();
    Check(!restoredFeatures.notices.messagesQQ && !restoredFeatures.notices.messagesWeChat &&
          !restoredFeatures.notices.messagesMail && !restoredFeatures.notices.messagePreview,
          "saved notification opt-outs override first-run defaults");
    Check(restoredFeatures.notices.waterEnabled && restoredFeatures.notices.sleepTime=="22:25" &&
          !restoredFeatures.tools.history.images && restoredFeatures.tools.history.days==30 && !island.Display().compactPlayback,
          "feature preferences survive a restart");
    Check(island.NeedsWeather() && weatherRequests == 5,
          "screen changes, unrelated edits and startup recovery do not prompt for location");
    {
        BlockWrite lock(blocked);
        Check(!island.SetEnabled(false) && island.Enabled() && island.Running() &&
              WindowCount() == 1, "failed disable restores one window");
    }
    Check(island.SetUpdateNoticesEnabled(true), "re-enable notifications");
    const auto previousChanges = changes;
    SendMessageW(island.Handle(), WM_CLOSE, 0, 0);
    Check(changes > previousChanges && !island.Running(), "island close notifies the settings shell");
    island.RefreshScreens();
    Check(stopped() && initialize() && stopped(), "native close releases the session and survives restart");
    Check(island.Preview(false).pixels.pixels.empty() && island.Preview(true).pixels.pixels.empty() &&
          stopped(), "preview never starts an explicitly disabled island");
    for (int n = 0; n < 2; ++n) {
        const auto requests = weatherRequests;
        Check(island.SetEnabled(true) && WindowCount() == 1 && island.Display() == display &&
              island.UpdateNoticesEnabled(), "re-enable with saved preferences");
        Check(island.NeedsWeather() && island.SetEnabled(true) && weatherRequests == requests + 1,
              "user enabling a saved weather preset requests location only once");
        Check(island.SetEnabled(false) && stopped(), "disable destroys each island window");
    }
    Check(initialize() && stopped(), "settings switch stays off after restart");
    Check(island.SetEnabled(true), "enable the island for saved-layout restoration checks");
    const auto reopenLegacy = [&](const std::vector<Expanded>& layout) {
        island.Shutdown();
        {
            std::ofstream output(displayFile, std::ios::binary | std::ios::trunc);
            output << R"({"version":1,"expandedLayout":)" << lume::dynamic_island::EncodeExpandedLayout(layout)
                   << R"(,"countdownStyle":"violet","countdownTitle":"Anniversary","countdownDate":24000)"
                   << R"(,"leftWidget":"none","rightWidget":"date"})";
            Check(output.good(), "write a prior-version layout with saved countdown preferences");
        }
        Check(initialize() && island.Running() && island.Display().expandedWidgets == layout,
              "a prior-version layout still loads without dropping hidden widgets");
    };
    reopenLegacy({Expanded::Countdown});
    Check(island.PreviewDisplay().expandedWidgets.empty(),
          "a countdown-only layout stays empty instead of showing a music placeholder");
    Check(island.Display().rightWidget == lume::dynamic_island::CompactWidget::Date &&
          island.PreviewDisplay().rightWidget == lume::dynamic_island::CompactWidget::Date,
          "a prior-version right-only compact slot remains selected");
    reopenLegacy({Expanded::Focus, Expanded::Clock, Expanded::Countdown, Expanded::Music});
    const std::vector<Expanded> visible{Expanded::Clock, Expanded::Music};
    Check(island.PreviewDisplay().expandedWidgets == visible,
          "the runtime layout hides unavailable widgets without changing the visible order");
    auto legacyLayout = island.Display();
    legacyLayout.scalePercent = legacyLayout.scalePercent == 125 ? 100 : 125;
    Check(island.SetDisplay(legacyLayout), "save an unrelated display edit");
    island.Shutdown();
    Check(initialize() && island.Display() == legacyLayout &&
          island.PreviewDisplay().expandedWidgets == visible,
          "unrelated display edits preserve the hidden layout across restarts");
    auto newlyRetired = legacyLayout;
    newlyRetired.expandedWidgets = {
        lume::dynamic_island::ExpandedWidget::Clock,
        lume::dynamic_island::ExpandedWidget::Focus};
    rejectLayout(newlyRetired, "a changed legacy layout cannot introduce or retain retired widgets");
    auto migratedLayout = legacyLayout;
    migratedLayout.expandedWidgets = {lume::dynamic_island::ExpandedWidget::Clock};
    Check(island.SetDisplay(migratedLayout) &&
          island.Display().expandedWidgets == migratedLayout.expandedWidgets,
          "replacing a retired component with a released widget is accepted");
    auto savedLayout = island.Display();
    savedLayout.expandedWidgets = {lume::dynamic_island::ExpandedWidget::Music};
    Check(island.SetDisplay(savedLayout), "save an explicitly selected music component");
    island.Shutdown();
    Check(initialize() && island.Display().expandedWidgets ==
              std::vector{Expanded::Music} && island.Display().countdownTitle == "Anniversary" &&
          island.Display().countdownDate == 24000 &&
          island.Display().countdownStyle == lume::platform::windows::IslandCountdownStyle::Violet,
          "an explicit music layout survives restart without erasing independent countdown settings");
    savedLayout = island.Display();
    savedLayout.expandedWidgets.clear();
    Check(island.SetDisplay(savedLayout), "save an explicitly empty component layout");
    island.Shutdown();
    Check(initialize() && island.Display().expandedWidgets.empty(),
          "an explicitly saved empty layout remains empty after restart");
    auto settings=island.Features().tools;
    settings.stashEnabled=true;
    settings.history.clearOnExit=true;
    Check(island.SaveTools(settings),"opt in to file stash and save clear-on-exit");
    Check(island.SetEnabled(false) && stopped(), "saved-layout checks leave the island disabled");
    const auto file=root / "dynamic-island.json.tools";
    using namespace lume::platform::windows;
    {
        IslandToolsData model(file);
        IslandClip clip;clip.text=L"exit fixture";
        model.files.push_back(prefs.wstring());
        Check(model.Remember(clip),"seed private history");model.Flush();
    }
    Check(island.SetEnabled(true) && island.Features().historyCount==1,"restore history before exit");
    const auto restored = island.Features().tools;
    Check(!restored.clipboardEnabled && restored.stashEnabled &&
          (GetWindowLongPtrW(island.Handle(), GWL_EXSTYLE) & WS_EX_ACCEPTFILES),
          "saved file stash opt-in restores file drops without enabling clipboard history");
    Check(island.SetEnabled(false) && IslandToolsData(file).history.size()==1,"toggling off is not exit");
    island.Shutdown();
    {
        IslandToolsData model(file);
        Check(model.history.empty() && model.files.size()==1,"exit while disabled clears only clipboard history");
        IslandClip clip;clip.text=L"another fixture";model.Remember(clip);model.Flush();
    }
    Check(initialize() && island.SetEnabled(true) && island.Features().historyCount==1,"restore for enabled exit");
    island.Shutdown();
    Check(IslandToolsData(file).history.empty(),"enabled exit clears history");
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LumedesktopIslandTest-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    const auto root = fs::absolute(argv[1]) / name;
    if (!fs::create_directories(root)) return 1;
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 1;
    std::string failure;
    std::thread ui([&] {
        if (!SetThreadDesktop(desktop) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
            failure = "initialize isolated UI thread";
            return;
        }
        layer::contextReader = [] { return layer::Context{}; };
        try {
            Scenario(root);
            fs::create_directories(root / "styles");
            CheckAddedStyles(root / "styles");
            fs::create_directories(root / "media");
            CheckMedia(root / "media");
        }
        catch (const std::exception& error) { failure = error.what(); }
        layer::contextReader = {};
        CoUninitialize();
    });
    ui.join();
    if (!CloseDesktop(desktop) && failure.empty()) failure = "release isolated desktop";
    if (!failure.empty()) {
        std::cerr << "FAIL: " << failure << '\n';
        return 1;
    }
    std::cout << "Lumedesktop island lifecycle, display, notifications and rollback passed\n";
}
