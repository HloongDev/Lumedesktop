#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace lume::taskbar {
enum class HideBehavior { AutoHide, FullyHidden };
struct Style {
    std::string accent = "inherit";
    std::string color = "#000000";
    unsigned opacity = 0, blurRadius = 9;
    bool showPeek = false, showLine = false;
};
inline bool operator==(const Style& a, const Style& b) {
    return a.accent == b.accent && a.color == b.color && a.opacity == b.opacity &&
           a.blurRadius == b.blurRadius && a.showPeek == b.showPeek && a.showLine == b.showLine;
}
struct Styles {
    bool enabled = false;
    Style desktop{"clear"}, visible, maximized{"acrylic", "#202020", 50}, fullscreen{"acrylic", "#202020", 50};
    Style start, search, taskView, battery;
};
inline bool operator==(const Styles& a, const Styles& b) {
    return a.enabled == b.enabled && a.desktop == b.desktop && a.visible == b.visible &&
           a.maximized == b.maximized && a.fullscreen == b.fullscreen && a.start == b.start &&
           a.search == b.search && a.taskView == b.taskView && a.battery == b.battery;
}
struct Preferences {
    bool enabled = false;
    bool transparentTaskbar = true;
    bool autoHideTaskbar = false;
    HideBehavior hideBehavior = HideBehavior::AutoHide;
    Styles styles;
};
inline bool operator==(const Preferences& a, const Preferences& b) {
    return a.enabled == b.enabled && a.transparentTaskbar == b.transparentTaskbar &&
           a.autoHideTaskbar == b.autoHideTaskbar && a.hideBehavior == b.hideBehavior && a.styles == b.styles;
}
enum class Mode { Unknown, Classic, Windows11X64, Windows11Arm64 };
enum class Error {
    None, Load, Save, Busy, Unsupported, MissingPayload, PayloadIntegrity, Conflict,
    Discover, ReadAppearance, ApplyAppearance, ReadAutoHide, ApplyAutoHide,
    CoreStart, CoreExited, CoreStop, Cancelled, Recovery, Watch, SystemEffectsDisabled,
    ReadVisibility, ApplyVisibility, FrameworkInstall, CoreAccessDenied,
    CoreRestartRequired, CoreAttachTimeout, CoreEffectUnconfirmed, CoreFailure
};
inline bool RequiresExplicitRetry(Error error) {
    return error == Error::FrameworkInstall || error == Error::CoreAccessDenied ||
           error == Error::CoreRestartRequired || error == Error::CoreAttachTimeout ||
           error == Error::CoreFailure;
}
const char* ErrorName(Error);
const char* ModeName(Mode);
struct Appearance {
    std::uint64_t window = 0;
    std::uint32_t process = 0;
    std::uint64_t processCreated = 0;
    std::uint32_t accent = 0, flags = 0, color = 0, animation = 0;
};
inline bool SameTarget(const Appearance& a, const Appearance& b) {
    return a.window == b.window && a.process == b.process && a.processCreated == b.processCreated;
}
struct Visibility : Appearance {
    std::uint32_t extendedStyle = 0, colorKey = 0, layeredFlags = 0;
    std::uint8_t alpha = 255;
    bool visible = true;
};
// The recovery journal is committed before every first system mutation. Clearing
// ownership is committed only after restoration succeeds, so replay is idempotent.
struct Record {
    Preferences preferences;
    bool ownsAutoHide = false;
    bool originalAutoHide = false;
    bool ownsCore = false;
    std::vector<Appearance> appearances;
    std::vector<Visibility> hiddenTaskbars;
};
inline bool HasRecovery(const Record& record) {
    return record.ownsAutoHide || record.ownsCore || !record.appearances.empty() || !record.hiddenTaskbars.empty();
}
// A live core is not evidence that Explorer's XAML background was found or
// changed. This evidence comes from the verified, current core's status channel.
struct TransparencyStatus {
    std::string effectStatus = "inactive";
    std::string taskbarType = "unknown";
    std::string stage;
    std::int32_t hresult = 0;
    std::uint32_t registeredTaskbars = 0, backgrounds = 0, appliedTaskbars = 0;
};
struct Status {
    Preferences preferences;
    Mode mode = Mode::Unknown;
    Error error = Error::None;
    bool running = false;
    bool pendingRecovery = false;
    std::size_t taskbars = 0;
    // True while user preferences or an auto-hide demand need the worker.
    bool active = false;
    // Hiding is applied independently of transparency, including Dock demand.
    bool hideApplied = false, effectiveAutoHide = false, fullyHidden = false, autoHideDemand = false;
};
}  // namespace lume::taskbar
