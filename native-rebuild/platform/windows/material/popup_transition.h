#pragma once

#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/material/material_api.h"
#include "core/dock/dock_model.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lume::platform::windows {

enum class PopupMotionPreset {
    StartMenu,
    ControlCenter,
    TrayOverflow,
};

struct PopupMotionConfig {
    float dropletX = 0.56f;
    float dropletY = 0.76f;
    float riseDip = 12.f;
    float spreadOmega = 17.5f;
    float spreadZeta = 0.96f;
    float fadeOmega = 17.32f;
    float fadeZeta = 0.98f;
    float closeSpread = 0.92f;
    float closeOmega = 30.f;
    float closeZeta = 0.90f;
};

inline constexpr PopupMotionConfig PopupMotionConfigFor(PopupMotionPreset preset) noexcept {
    switch (preset) {
    case PopupMotionPreset::ControlCenter:
        return {0.78f, 0.84f, 10.f, 21.f, 0.95f, 20.f, 0.96f, 0.93f, 32.f, 0.90f};
    case PopupMotionPreset::TrayOverflow:
        return {0.76f, 0.80f, 8.f, 24.f, 0.94f, 22.f, 0.96f, 0.92f, 34.f, 0.90f};
    case PopupMotionPreset::StartMenu:
    default:
        return {0.56f, 0.76f, 12.f, 17.5f, 0.96f, 17.32f, 0.98f, 0.92f, 30.f, 0.90f};
    }
}

struct PopupTransitionSample {
    float spreadX = 1.f;
    float spreadY = 1.f;
    float scale = 1.f;
    float opacity = 1.f;
    float contentOpacity = 1.f;
    float offsetX = 0.f;
    float offsetY = 0.f;
    bool finished = true;
};

// Shared damped-spring + GPU timeline transition for Dock popups (Start Menu,
// Control Center, Tray Overflow), matching Launchpad's fluid glass open/close.
class PopupTransition {
public:
    static constexpr float kStepMs = 2.0f;
    static constexpr float kMaxSpread = 1.04f;

    static bool SystemReducedMotion() noexcept {
        BOOL animate = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
        return !animate;
    }

    void BeginOpen(PopupMotionPreset preset, dock::Edge edge, float widthDip, float heightDip,
                   float cornerRadius, bool reducedMotion) {
        config_ = PopupMotionConfigFor(preset);
        edge_ = edge;
        widthDip_ = std::max(1.f, widthDip);
        heightDip_ = std::max(1.f, heightDip);
        cornerRadius_ = std::max(0.f, cornerRadius);
        reducedMotion_ = reducedMotion;
        closing_ = false;
        active_ = !reducedMotion;

        if (reducedMotion_) {
            spreadX_ = {1.f, 0.f};
            spreadY_ = {1.f, 0.f};
            fade_ = {1.f, 0.f};
            timeline_.clear();
            springFrames_.clear();
            return;
        }

        spreadX_ = {config_.dropletX, 0.f};
        spreadY_ = {config_.dropletY, 0.f};
        fade_ = {0.f, 0.f};
        offsetSpreadFrom_ = config_.dropletX;
        offsetSpreadTo_ = 1.f;
        offsetFrom_ = config_.riseDip;
        offsetTo_ = 0.f;
        BuildTimeline(false);
    }

    void BeginClose(PopupMotionPreset preset, dock::Edge edge, float widthDip, float heightDip,
                    float cornerRadius, bool reducedMotion) {
        config_ = PopupMotionConfigFor(preset);
        edge_ = edge;
        widthDip_ = std::max(1.f, widthDip);
        heightDip_ = std::max(1.f, heightDip);
        cornerRadius_ = std::max(0.f, cornerRadius);
        reducedMotion_ = reducedMotion;

        // Capture live spring state if closing mid-open so reversal never snaps.
        if (active_ && !springFrames_.empty()) {
            SampleSpringsAtNow(spreadX_, spreadY_, fade_);
        } else {
            spreadX_ = {1.f, 0.f};
            spreadY_ = {1.f, 0.f};
            fade_ = {1.f, 0.f};
        }

        closing_ = true;
        if (reducedMotion_) {
            active_ = false;
            fade_ = {0.f, 0.f};
            timeline_.clear();
            springFrames_.clear();
            return;
        }

        active_ = true;
        closeTargetSpread_ = std::min(config_.closeSpread, std::min(spreadX_.value, spreadY_.value) - 0.03f);
        spreadX_.velocity = std::min(spreadX_.velocity, 0.f);
        spreadY_.velocity = std::min(spreadY_.velocity, 0.f);
        offsetFrom_ = CurrentOffset(spreadX_.value);
        offsetSpreadFrom_ = spreadX_.value;
        offsetSpreadTo_ = closeTargetSpread_;
        offsetTo_ = config_.riseDip;
        BuildTimeline(true);
    }

    void Reset() noexcept {
        active_ = false;
        closing_ = false;
        timeline_.clear();
        springFrames_.clear();
        timelineStart_ = 0;
        spreadX_ = {1.f, 0.f};
        spreadY_ = {1.f, 0.f};
        fade_ = {1.f, 0.f};
    }

    // Rebases timelineStart to QPC_NOW (e.g. the exact moment cold LumeGlass
    // reports frameReady) so the full opening animation plays from frame 0.
    void RebaseStartNow() noexcept {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        timelineStart_ = now.QuadPart;
    }

    // Holds the glass invisible at keyframe 0 while cold LumeGlass initializes
    // its first capture frame, preventing flash or skipped opening animation.
    void ApplyHoldStartToMaterial(LumeMaterialParameters& params) const noexcept {
        params.opacityEnabled = 1;
        params.opacity = 0.f;
        params.lensOverride = 0;
        params.timeline = nullptr;
        params.timelineCount = 0;
        params.timelineStepMs = 0.f;
        params.timelineStart = 0;
    }

    int64_t TimelineStart() const noexcept { return timelineStart_; }

    bool Active() const noexcept { return active_; }
    bool Closing() const noexcept { return closing_; }

    PopupTransitionSample SampleNow() {
        PopupTransitionSample out{};
        if (!active_ || springFrames_.empty()) {
            out.spreadX = 1.f;
            out.spreadY = 1.f;
            out.scale = 1.f;
            out.opacity = closing_ ? 0.f : 1.f;
            out.contentOpacity = out.opacity;
            out.finished = true;
            active_ = false;
            return out;
        }

        const double elapsedMs = ElapsedMs();
        const double maxMs = static_cast<double>(springFrames_.size() - 1) * kStepMs;
        DockSpring sx{}, sy{}, f{};
        SampleSpringsAtMs(elapsedMs, sx, sy, f);

        out.spreadX = std::clamp(sx.value, 0.05f, kMaxSpread);
        out.spreadY = std::clamp(sy.value, 0.05f, kMaxSpread);
        out.scale = std::max(0.05f, std::min(out.spreadX, out.spreadY));
        out.opacity = std::clamp(f.value * 1.6f, 0.f, 1.f);
        const float c = std::clamp((f.value - 0.30f) / 0.60f, 0.f, 1.f);
        out.contentOpacity = c * c * (3.f - 2.f * c);
        DirectionalOffset(CurrentOffset(sx.value), out.offsetX, out.offsetY);
        out.finished = elapsedMs >= maxMs;
        if (out.finished) {
            active_ = false;
            if (!closing_) {
                out.spreadX = 1.f;
                out.spreadY = 1.f;
                out.scale = 1.f;
                out.opacity = 1.f;
                out.contentOpacity = 1.f;
                out.offsetX = 0.f;
                out.offsetY = 0.f;
            }
        }
        return out;
    }

    // Populates V7 lens + timeline parameters for LumeGlass.dll when animating.
    void ApplyToMaterial(LumeMaterialParameters& params) const noexcept {
        params.opacityEnabled = 1;
        if (!active_ || timeline_.empty()) {
            params.opacity = closing_ ? 0.f : 1.f;
            params.lensOverride = 0;
            params.timeline = nullptr;
            params.timelineCount = 0;
            params.timelineStepMs = 0.f;
            params.timelineStart = 0;
            return;
        }
        const auto& first = timeline_.front();
        params.opacity = first.opacity;
        params.lensOverride = 2;
        params.lensX = first.lensX;
        params.lensY = first.lensY;
        params.lensWidth = first.lensWidth;
        params.lensHeight = first.lensHeight;
        params.contentX = first.contentX;
        params.contentY = first.contentY;
        params.contentWidth = first.contentWidth;
        params.contentHeight = first.contentHeight;
        params.timeline = timeline_.data();
        params.timelineCount = static_cast<uint32_t>(timeline_.size());
        params.timelineStepMs = kStepMs;
        params.timelineStart = timelineStart_;
    }

    const std::vector<LumeMaterialKeyframe>& Timeline() const noexcept { return timeline_; }

private:
    struct SpringTriple {
        DockSpring x;
        DockSpring y;
        DockSpring fade;
    };

    float CurrentOffset(float spread) const noexcept {
        const float span = offsetSpreadTo_ - offsetSpreadFrom_;
        const float t = std::abs(span) < 0.001f ? 1.f : std::clamp((spread - offsetSpreadFrom_) / span, 0.f, 1.f);
        return offsetFrom_ + (offsetTo_ - offsetFrom_) * t;
    }

    void DirectionalOffset(float magnitude, float& dx, float& dy) const noexcept {
        dx = 0.f;
        dy = 0.f;
        switch (edge_) {
        case dock::Edge::Top:
            dy = -magnitude;
            break;
        case dock::Edge::Left:
            dx = -magnitude;
            break;
        case dock::Edge::Right:
            dx = magnitude;
            break;
        case dock::Edge::Bottom:
        default:
            dy = magnitude;
            break;
        }
    }

    LumeMaterialKeyframe MakeKeyframe(float x, float y, float fade) const noexcept {
        const float sx = std::clamp(x, 0.05f, kMaxSpread);
        const float sy = std::clamp(y, 0.05f, kMaxSpread);
        const float s = std::max(0.05f, std::min(sx, sy));
        const float frameW = widthDip_ * sx;
        const float frameH = heightDip_ * sy;
        const float contentW = widthDip_ * s;
        const float contentH = heightDip_ * s;
        float dx = 0.f, dy = 0.f;
        DirectionalOffset(CurrentOffset(x), dx, dy);

        LumeMaterialKeyframe k{};
        k.lensX = (widthDip_ - frameW) * 0.5f + dx;
        k.lensY = (heightDip_ - frameH) * 0.5f + dy;
        k.lensWidth = frameW;
        k.lensHeight = frameH;
        k.contentX = (frameW - contentW) * 0.5f;
        k.contentY = (frameH - contentH) * 0.5f;
        k.contentWidth = contentW;
        k.contentHeight = contentH;
        k.opacity = std::clamp(fade * 1.6f, 0.f, 1.f);
        const float c = std::clamp((fade - 0.30f) / 0.60f, 0.f, 1.f);
        k.contentOpacity = c * c * (3.f - 2.f * c);
        k.cornerRadius = cornerRadius_ * std::min(s, 1.f);
        return k;
    }

    void BuildTimeline(bool closingMotion) {
        timeline_.clear();
        springFrames_.clear();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        timelineStart_ = now.QuadPart;

        DockSpring sx = spreadX_;
        DockSpring sy = spreadY_;
        DockSpring f = fade_;
        constexpr float dt = kStepMs / 1000.f;
        timeline_.push_back(MakeKeyframe(sx.value, sy.value, f.value));
        springFrames_.push_back({sx, sy, f});

        for (int i = 0; i < 450; ++i) {
            bool moving = false;
            if (closingMotion) {
                sx.Step(closeTargetSpread_, dt, config_.closeOmega, config_.closeZeta, 0.002f, false);
                sy.Step(closeTargetSpread_, dt, config_.closeOmega, config_.closeZeta, 0.002f, false);
                moving = f.Step(0.f, dt, config_.closeOmega, config_.closeZeta, 0.002f, false) && f.value >= 0.02f;
            } else {
                const bool mx = sx.Step(1.f, dt, config_.spreadOmega, config_.spreadZeta, 0.001f, false);
                const bool my = sy.Step(1.f, dt, config_.spreadOmega, config_.spreadZeta, 0.001f, false);
                const bool mf = f.Step(1.f, dt, config_.fadeOmega, config_.fadeZeta, 0.002f, false);
                moving = mx || my || mf;
            }
            timeline_.push_back(MakeKeyframe(sx.value, sy.value, f.value));
            springFrames_.push_back({sx, sy, f});
            if (!moving) break;
        }
    }

    double ElapsedMs() const noexcept {
        LARGE_INTEGER now{}, freq{};
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&freq);
        if (freq.QuadPart <= 0) return 0.0;
        return std::max(0.0, static_cast<double>(now.QuadPart - timelineStart_) * 1000.0 /
                                 static_cast<double>(freq.QuadPart));
    }

    void SampleSpringsAtMs(double elapsedMs, DockSpring& sx, DockSpring& sy, DockSpring& f) const noexcept {
        if (springFrames_.empty()) return;
        const double pos = std::clamp(elapsedMs / static_cast<double>(kStepMs), 0.0,
                                      static_cast<double>(springFrames_.size() - 1));
        const auto idx = static_cast<std::size_t>(pos);
        const auto nextIdx = std::min(idx + 1, springFrames_.size() - 1);
        const float frac = static_cast<float>(pos - static_cast<double>(idx));
        const auto mix = [frac](const DockSpring& a, const DockSpring& b) -> DockSpring {
            return {a.value + (b.value - a.value) * frac, a.velocity + (b.velocity - a.velocity) * frac};
        };
        sx = mix(springFrames_[idx].x, springFrames_[nextIdx].x);
        sy = mix(springFrames_[idx].y, springFrames_[nextIdx].y);
        f = mix(springFrames_[idx].fade, springFrames_[nextIdx].fade);
    }

    void SampleSpringsAtNow(DockSpring& sx, DockSpring& sy, DockSpring& f) const noexcept {
        SampleSpringsAtMs(ElapsedMs(), sx, sy, f);
    }

    PopupMotionConfig config_{};
    dock::Edge edge_ = dock::Edge::Bottom;
    float widthDip_ = 1.f;
    float heightDip_ = 1.f;
    float cornerRadius_ = 20.f;
    bool reducedMotion_ = false;
    bool active_ = false;
    bool closing_ = false;
    float closeTargetSpread_ = 0.92f;
    float offsetSpreadFrom_ = 0.56f;
    float offsetSpreadTo_ = 1.f;
    float offsetFrom_ = 12.f;
    float offsetTo_ = 0.f;
    DockSpring spreadX_{1.f, 0.f};
    DockSpring spreadY_{1.f, 0.f};
    DockSpring fade_{1.f, 0.f};
    std::vector<LumeMaterialKeyframe> timeline_;
    std::vector<SpringTriple> springFrames_;
    int64_t timelineStart_ = 0;
};

}  // namespace lume::platform::windows
