#include "platform/windows/dynamic_island/custom_widget_source.h"
#include "platform/windows/text_util.h"
#include "platform/windows/widget_ui/text_fit.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace lume::platform::windows {
namespace {

constexpr DWORD kMaxCustomWidgetBytes = 65536;
constexpr float kFontSize = 11.f;
constexpr float kDotSize = 6.f;
constexpr float kDotGap = 5.f;
constexpr float kLabelGap = 4.f;
constexpr float kDividerSideGap = 8.f;
constexpr float kDividerWidth = 1.f;
constexpr float kDividerStep = kDividerSideGap * 2.f + kDividerWidth;
constexpr float kRingDiameter = 30.f;
constexpr float kRingGap = 6.f;
constexpr float kRingOuterRadius = kRingDiameter * .5f;
constexpr float kRingOuterThickness = 3.6f;
constexpr float kRingGapBetween = 2.6f;
constexpr float kRingInnerThickness = 2.8f;
constexpr float kRingLabelFont = 9.5f;
constexpr float kRingValueFont = 11.f;
constexpr float kRingSubFont = 8.f;
constexpr float kRingSubGap = 6.f;

struct ItemColors {
    std::uint32_t dot;
    std::uint32_t label;
    std::uint32_t text;
};

ItemColors ColorsFor(dynamic_island::CustomWidgetLevel level) {
    switch (level) {
    case dynamic_island::CustomWidgetLevel::Warn:
        return {0xffc845, 0xffe08a, 0xffc845};
    case dynamic_island::CustomWidgetLevel::Alert:
        return {0xff5c5c, 0xff9b9b, 0xff5c5c};
    case dynamic_island::CustomWidgetLevel::Ok:
    default:
        return {0x35c978, 0xb8c2d0, 0xf4f7fb};
    }
}

// Ring colour by remaining percentage: >20 green, 10-20 amber, <10 red.
std::uint32_t RingColor(float percent) {
    if (percent > 20.f) return 0x35c978;
    if (percent >= 10.f) return 0xffc845;
    return 0xff5c5c;
}

std::wstring PercentText(float percent) {
    const auto rounded = static_cast<long>(std::lround(std::clamp(percent, 0.f, 100.f)));
    return std::to_wstring(rounded) + L"%";
}

float EstimateUtf8TextWidth(std::string_view text) {
    float width = 0.f;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char b = static_cast<unsigned char>(text[i]);
        if (b < 0x80) {
            width += (b == ' ' || b == '.' || b == ':' || b == '|') ? 3.5f : 6.5f;
            ++i;
        } else if ((b & 0xE0) == 0xC0) {
            width += 7.5f;
            i += 2;
        } else if ((b & 0xF0) == 0xE0) {
            width += 11.5f;
            i += 3;
        } else {
            width += 12.f;
            i += 4;
        }
    }
    return width;
}

bool ReadBoundedFile(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart <= 0 ||
        fileSize.QuadPart > static_cast<LONGLONG>(kMaxCustomWidgetBytes)) {
        CloseHandle(file);
        return false;
    }
    out.resize(static_cast<std::size_t>(fileSize.QuadPart));
    DWORD totalRead = 0;
    while (totalRead < out.size()) {
        DWORD chunk = 0;
        const DWORD remaining = static_cast<DWORD>(out.size() - totalRead);
        if (!ReadFile(file, out.data() + totalRead, remaining, &chunk, nullptr)) {
            CloseHandle(file);
            out.clear();
            return false;
        }
        if (chunk == 0) break;
        totalRead += chunk;
    }
    CloseHandle(file);
    out.resize(totalRead);
    return !out.empty();
}

std::wstring RingValueText(const dynamic_island::CustomWidgetItem& item, std::wstring& separator) {
    separator.clear();
    if (item.hasPercent && item.hasPercent2) {
        separator = L" / ";
        return PercentText(item.percent) + separator + PercentText(item.percent2);
    }
    if (item.hasPercent) return PercentText(item.percent);
    if (item.hasPercent2) return PercentText(item.percent2);
    return {};
}

float EstimateItemTextWidth(const dynamic_island::CustomWidgetItem& item) {
    if (!item.Ring()) {
        float width = 0.f;
        if (!item.label.empty()) width += EstimateUtf8TextWidth(item.label);
        if (!item.label.empty() && !item.text.empty()) width += kLabelGap;
        if (!item.text.empty()) width += EstimateUtf8TextWidth(item.text);
        return width;
    }
    std::wstring separator;
    const std::wstring value = RingValueText(item, separator);
    const float labelWidth = EstimateUtf8TextWidth(item.label);
    const float valueWidth = EstimateUtf8TextWidth(text::Utf8(value));
    const float subtextWidth = EstimateUtf8TextWidth(item.subtext);
    return std::max({labelWidth, valueWidth, subtextWidth});
}

}  // namespace

void CustomWidgetSource::SetPath(std::wstring path) {
    if (path_ == path) return;
    path_ = std::move(path);
    hasPolled_ = false;
    hasStat_ = false;
    lastWriteLow_ = 0;
    lastWriteHigh_ = 0;
    lastSizeLow_ = 0;
    lastSizeHigh_ = 0;
    state_ = {};
}

bool CustomWidgetSource::Poll(bool force) {
    const ULONGLONG now = GetTickCount64();
    if (!force && hasPolled_ && now - lastPollTick_ < state_.pollMs) return false;
    hasPolled_ = true;
    lastPollTick_ = now;

    if (path_.empty()) {
        const bool changed = !state_.Empty();
        state_ = {};
        hasStat_ = false;
        return changed;
    }

    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &attrs)) {
        const DWORD error = GetLastError();
        // Only a genuinely absent path hides the widget. Any other failure
        // (sharing violation while an editor rewrites the file, a transient
        // access/IO hiccup) is retried on the next poll and keeps the last
        // good state instead of clearing the widget or consuming the stat.
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
            const bool changed = !state_.Empty();
            state_ = {};
            hasStat_ = false;
            return changed;
        }
        return false;
    }
    if ((attrs.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        const bool changed = !state_.Empty();
        state_ = {};
        hasStat_ = false;
        return changed;
    }

    const bool sameStat = hasStat_ &&
        attrs.ftLastWriteTime.dwLowDateTime == lastWriteLow_ &&
        attrs.ftLastWriteTime.dwHighDateTime == lastWriteHigh_ &&
        attrs.nFileSizeLow == lastSizeLow_ &&
        attrs.nFileSizeHigh == lastSizeHigh_;
    if (sameStat && !force) return false;

    dynamic_island::CustomWidgetState next;
    if (attrs.nFileSizeHigh == 0 && attrs.nFileSizeLow > 0 && attrs.nFileSizeLow <= kMaxCustomWidgetBytes) {
        std::string bytes;
        // A failed read (e.g. a sharing violation mid-rewrite) is transient: keep
        // the previous state and retry next poll, leaving the stat unconsumed.
        if (!ReadBoundedFile(path_, bytes)) return false;
        next = dynamic_island::ParseCustomWidgetJson(bytes);
    }

    hasStat_ = true;
    lastWriteLow_ = attrs.ftLastWriteTime.dwLowDateTime;
    lastWriteHigh_ = attrs.ftLastWriteTime.dwHighDateTime;
    lastSizeLow_ = attrs.nFileSizeLow;
    lastSizeHigh_ = attrs.nFileSizeHigh;

    if (next == state_) return false;
    state_ = std::move(next);
    return true;
}

float EstimateCustomWidgetWidth(const dynamic_island::CustomWidgetState& state) {
    if (state.Empty()) return 0.f;
    float total = 0.f;
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        if (i > 0) total += kDividerStep;
        const auto& item = state.items[i];
        if (item.Ring()) {
            total += kRingDiameter + kRingGap + EstimateItemTextWidth(item);
        } else {
            total += kDotSize + kDotGap + EstimateItemTextWidth(item);
        }
    }
    return total;
}

float MeasureCustomWidgetWidth(WidgetCanvas& canvas, const dynamic_island::CustomWidgetState& state) {
    if (state.Empty()) return 0.f;
    float total = 0.f;
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        if (i > 0) total += kDividerStep;
        const auto& item = state.items[i];
        if (item.Ring()) {
            std::wstring separator;
            const std::wstring value = RingValueText(item, separator);
            const float labelWidth = item.label.empty() ? 0.f : canvas.MeasureText(text::Wide(item.label), kRingLabelFont, WidgetTextWeight::Semibold);
            const float valueWidth = value.empty() ? 0.f : canvas.MeasureText(value, kRingValueFont, WidgetTextWeight::Medium);
            const float subtextWidth = item.subtext.empty() ? 0.f : canvas.MeasureText(text::Wide(item.subtext), kRingSubFont, WidgetTextWeight::Normal);
            total += kRingDiameter + kRingGap + std::max({labelWidth, valueWidth, subtextWidth});
        } else {
            const std::wstring label = text::Wide(item.label);
            const std::wstring body = text::Wide(item.text);
            total += kDotSize + kDotGap;
            if (!label.empty()) total += canvas.MeasureText(label, kFontSize, WidgetTextWeight::Semibold);
            if (!label.empty() && !body.empty()) total += kLabelGap;
            if (!body.empty()) total += canvas.MeasureText(body, kFontSize, WidgetTextWeight::Medium);
        }
    }
    return total;
}

void DrawCustomWidget(WidgetCanvas& canvas, WidgetRect rect, const dynamic_island::CustomWidgetState& state, float alpha) {
    if (state.Empty() || alpha <= .01f || rect.width <= 12.f) return;

    struct MeasuredItem {
        bool ring = false;
        std::wstring label;
        std::wstring text;
        std::wstring subtext;
        std::wstring outerValue;
        std::wstring innerValue;
        std::wstring separator;
        float labelWidth = 0.f;
        float textWidth = 0.f;
        float subtextWidth = 0.f;
        float outerValueWidth = 0.f;
        float innerValueWidth = 0.f;
        float separatorWidth = 0.f;
        float valueWidth = 0.f;
        float fixedWidth = 0.f;
        float flexibleWidth = 0.f;
        ItemColors colors{};
        std::uint32_t outerColor = 0x35c978;
        std::uint32_t innerColor = 0x35c978;
        float percent = 0.f;
        float percent2 = 0.f;
        bool hasPercent = false;
        bool hasPercent2 = false;
    };

    std::vector<MeasuredItem> measured;
    measured.reserve(state.items.size());
    float totalFixed = 0.f;
    float totalFlexible = 0.f;
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        if (i > 0) totalFixed += kDividerStep;
        const auto& item = state.items[i];
        MeasuredItem entry;
        entry.ring = item.Ring();
        entry.colors = ColorsFor(item.level);
        entry.hasPercent = item.hasPercent;
        entry.hasPercent2 = item.hasPercent2;
        entry.percent = item.percent;
        entry.percent2 = item.percent2;
        entry.outerColor = RingColor(item.percent);
        entry.innerColor = RingColor(item.percent2);

        if (entry.ring) {
            entry.label = text::Wide(item.label);
            entry.subtext = text::Wide(item.subtext);
            entry.outerValue = item.hasPercent ? PercentText(item.percent) : std::wstring();
            entry.innerValue = item.hasPercent2 ? PercentText(item.percent2) : std::wstring();
            entry.separator = (item.hasPercent && item.hasPercent2) ? L" / " : std::wstring();
            entry.labelWidth = entry.label.empty() ? 0.f : canvas.MeasureText(entry.label, kRingLabelFont, WidgetTextWeight::Semibold);
            entry.subtextWidth = entry.subtext.empty() ? 0.f : canvas.MeasureText(entry.subtext, kRingSubFont, WidgetTextWeight::Normal);
            entry.outerValueWidth = entry.outerValue.empty() ? 0.f : canvas.MeasureText(entry.outerValue, kRingValueFont, WidgetTextWeight::Medium);
            entry.innerValueWidth = entry.innerValue.empty() ? 0.f : canvas.MeasureText(entry.innerValue, kRingValueFont, WidgetTextWeight::Medium);
            entry.separatorWidth = entry.separator.empty() ? 0.f : canvas.MeasureText(entry.separator, kRingValueFont, WidgetTextWeight::Medium);
            entry.valueWidth = entry.outerValueWidth + entry.separatorWidth + entry.innerValueWidth;
            entry.fixedWidth = kRingDiameter + kRingGap;
            const float rowWidth = entry.valueWidth + (entry.subtextWidth > 0.f ? kRingSubGap + entry.subtextWidth : 0.f);
            entry.flexibleWidth = std::max(entry.labelWidth, rowWidth);
        } else {
            entry.label = text::Wide(item.label);
            entry.text = text::Wide(item.text);
            entry.labelWidth = entry.label.empty() ? 0.f : canvas.MeasureText(entry.label, kFontSize, WidgetTextWeight::Semibold);
            entry.textWidth = entry.text.empty() ? 0.f : canvas.MeasureText(entry.text, kFontSize, WidgetTextWeight::Medium);
            entry.fixedWidth = kDotSize + kDotGap + (entry.label.empty() ? 0.f : entry.labelWidth) +
                (!entry.label.empty() && !entry.text.empty() ? kLabelGap : 0.f);
            entry.flexibleWidth = entry.textWidth;
        }
        totalFixed += entry.fixedWidth;
        totalFlexible += entry.flexibleWidth;
        measured.push_back(std::move(entry));
    }

    float flexibleScale = 1.f;
    if (totalFixed + totalFlexible > rect.width) {
        const float available = rect.width - totalFixed;
        flexibleScale = totalFlexible > 0.f ? std::max(0.f, available / totalFlexible) : 0.f;
    }

    float drawTotal = 0.f;
    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (i > 0) drawTotal += kDividerStep;
        drawTotal += measured[i].fixedWidth + measured[i].flexibleWidth * flexibleScale;
    }

    const float cy = rect.y + rect.height * .5f;
    float x = rect.x + (drawTotal < rect.width ? (rect.width - drawTotal) * .5f : 0.f);
    canvas.PushClip(rect);

    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (i > 0) {
            canvas.Rounded({x + kDividerSideGap, cy - 6.f, kDividerWidth, 12.f}, .5f, 0xffffff, .18f * alpha);
            x += kDividerStep;
        }
        auto& item = measured[i];
        if (item.ring) {
            const float centerX = x + kRingOuterRadius;
            const float outerInner = kRingOuterRadius - kRingOuterThickness;
            const float innerOuter = outerInner - kRingGapBetween;
            const float innerInner = std::max(1.5f, innerOuter - kRingInnerThickness);
            canvas.AnnularSector(centerX, cy, outerInner, kRingOuterRadius, 0.f, 360.f, 0xffffff, .12f * alpha);
            canvas.AnnularSector(centerX, cy, innerInner, innerOuter, 0.f, 360.f, 0xffffff, .12f * alpha);
            if (item.hasPercent && item.percent > 0.f) {
                canvas.AnnularSector(centerX, cy, outerInner, kRingOuterRadius, 0.f,
                    std::min(360.f, item.percent * 3.6f), item.outerColor, .95f * alpha);
            }
            if (item.hasPercent2 && item.percent2 > 0.f) {
                canvas.AnnularSector(centerX, cy, innerInner, innerOuter, 0.f,
                    std::min(360.f, item.percent2 * 3.6f), item.innerColor, .95f * alpha);
            }

            const float textX = x + kRingDiameter + kRingGap;
            const float columnWidth = std::max(1.f, item.flexibleWidth * flexibleScale);
            const float labelY = cy - 11.f;
            const float valueY = cy + 1.f;
            const float rowScale = (item.valueWidth + (item.subtextWidth > 0.f ? kRingSubGap + item.subtextWidth : 0.f)) > 0.f
                ? std::min(1.f, columnWidth / (item.valueWidth + (item.subtextWidth > 0.f ? kRingSubGap + item.subtextWidth : 0.f)))
                : 1.f;

            if (!item.label.empty() && item.labelWidth > 0.f) {
                const std::wstring fitted = FitWeightedText(canvas, item.label, columnWidth, kRingLabelFont, WidgetTextWeight::Semibold);
                canvas.Text(fitted, {textX, labelY, columnWidth + 1.f, 10.f}, kRingLabelFont, 0xb8c2d0, alpha, WidgetTextWeight::Semibold);
            }
            float valueX = textX;
            const float scale = rowScale;
            if (item.hasPercent && item.outerValueWidth > 0.f) {
                const float width = item.outerValueWidth * scale;
                if (width > 1.f) {
                    const std::wstring fitted = FitWeightedText(canvas, item.outerValue, width, kRingValueFont, WidgetTextWeight::Medium);
                    canvas.Text(fitted, {valueX, valueY, width + 1.f, 12.f}, kRingValueFont, item.outerColor, alpha, WidgetTextWeight::Medium);
                    valueX += width;
                }
            }
            if (!item.separator.empty() && item.separatorWidth > 0.f) {
                const float width = item.separatorWidth * scale;
                if (width > 1.f) {
                    canvas.Text(item.separator, {valueX, valueY, width + 1.f, 12.f}, kRingValueFont, 0x8a94a6, alpha, WidgetTextWeight::Medium);
                    valueX += width;
                }
            }
            if (item.hasPercent2 && item.innerValueWidth > 0.f) {
                const float width = item.innerValueWidth * scale;
                if (width > 1.f) {
                    const std::wstring fitted = FitWeightedText(canvas, item.innerValue, width, kRingValueFont, WidgetTextWeight::Medium);
                    canvas.Text(fitted, {valueX, valueY, width + 1.f, 12.f}, kRingValueFont, item.innerColor, alpha, WidgetTextWeight::Medium);
                    valueX += width;
                }
            }
            if (!item.subtext.empty() && item.subtextWidth > 0.f) {
                const float width = item.subtextWidth * rowScale;
                if (width > 1.f) {
                    const float subtextX = valueX + kRingSubGap;
                    const std::wstring fitted = FitWeightedText(canvas, item.subtext, width, kRingSubFont, WidgetTextWeight::Normal);
                    canvas.Text(fitted, {subtextX, valueY + 1.f, width + 1.f, 11.f}, kRingSubFont, 0x8a94a6, .9f * alpha, WidgetTextWeight::Normal);
                }
            }
            x += item.fixedWidth + item.flexibleWidth * flexibleScale;
            continue;
        }

        canvas.Rounded({x, cy - kDotSize * .5f, kDotSize, kDotSize}, kDotSize * .5f, item.colors.dot, alpha);
        x += kDotSize + kDotGap;
        if (!item.label.empty() && item.labelWidth > 0.f) {
            const std::wstring fitted = FitWeightedText(canvas, item.label, item.labelWidth, kFontSize, WidgetTextWeight::Semibold);
            canvas.Text(fitted, {x, cy - 9.f, item.labelWidth + 1.f, 18.f}, kFontSize, item.colors.label, alpha, WidgetTextWeight::Semibold);
            x += item.labelWidth;
        }
        if (!item.label.empty() && !item.text.empty()) x += kLabelGap;
        if (!item.text.empty()) {
            const float width = std::max(0.f, item.textWidth * flexibleScale);
            if (width > 1.f) {
                const std::wstring fitted = FitWeightedText(canvas, item.text, width, kFontSize, WidgetTextWeight::Medium);
                canvas.Text(fitted, {x, cy - 9.f, width + 1.f, 18.f}, kFontSize, item.colors.text, alpha, WidgetTextWeight::Medium);
                x += width;
            }
        }
    }
    canvas.PopClip();
}

}  // namespace lume::platform::windows
