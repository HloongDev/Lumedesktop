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
        total += kDotSize + kDotGap;
        if (!item.label.empty()) total += EstimateUtf8TextWidth(item.label);
        if (!item.label.empty() && !item.text.empty()) total += kLabelGap;
        if (!item.text.empty()) total += EstimateUtf8TextWidth(item.text);
    }
    return total;
}

float MeasureCustomWidgetWidth(WidgetCanvas& canvas, const dynamic_island::CustomWidgetState& state) {
    if (state.Empty()) return 0.f;
    float total = 0.f;
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        if (i > 0) total += kDividerStep;
        const auto& item = state.items[i];
        const std::wstring label = text::Wide(item.label);
        const std::wstring body = text::Wide(item.text);
        total += kDotSize + kDotGap;
        if (!label.empty()) total += canvas.MeasureText(label, kFontSize, WidgetTextWeight::Semibold);
        if (!label.empty() && !body.empty()) total += kLabelGap;
        if (!body.empty()) total += canvas.MeasureText(body, kFontSize, WidgetTextWeight::Medium);
    }
    return total;
}

void DrawCustomWidget(WidgetCanvas& canvas, WidgetRect rect, const dynamic_island::CustomWidgetState& state, float alpha) {
    if (state.Empty() || alpha <= .01f || rect.width <= 12.f) return;

    struct MeasuredItem {
        std::wstring label;
        std::wstring text;
        float labelWidth = 0.f;
        float textWidth = 0.f;
        float fixedWidth = 0.f;
        ItemColors colors{};
    };

    std::vector<MeasuredItem> measured;
    measured.reserve(state.items.size());
    float totalNatural = 0.f;
    float totalFixed = 0.f;
    float totalFlexible = 0.f;
    for (std::size_t i = 0; i < state.items.size(); ++i) {
        if (i > 0) totalFixed += kDividerStep;
        const auto& item = state.items[i];
        MeasuredItem entry;
        entry.label = text::Wide(item.label);
        entry.text = text::Wide(item.text);
        entry.colors = ColorsFor(item.level);
        entry.fixedWidth = kDotSize + kDotGap;
        if (!entry.label.empty()) {
            entry.labelWidth = canvas.MeasureText(entry.label, kFontSize, WidgetTextWeight::Semibold);
            entry.fixedWidth += entry.labelWidth;
        }
        if (!entry.label.empty() && !entry.text.empty()) entry.fixedWidth += kLabelGap;
        if (!entry.text.empty()) entry.textWidth = canvas.MeasureText(entry.text, kFontSize, WidgetTextWeight::Medium);
        totalFixed += entry.fixedWidth;
        totalFlexible += entry.textWidth;
        measured.push_back(std::move(entry));
    }
    totalNatural = totalFixed + totalFlexible;

    float textScale = 1.f;
    float labelBudgetScale = 1.f;
    if (totalNatural > rect.width) {
        const float remainingForText = rect.width - totalFixed;
        if (totalFlexible > 0.f && remainingForText >= 0.f) {
            textScale = remainingForText / totalFlexible;
        } else {
            textScale = 0.f;
            const float fixedOverhead = static_cast<float>(measured.size() - 1) * kDividerStep +
                static_cast<float>(measured.size()) * (kDotSize + kDotGap);
            const float totalLabels = std::max(0.f, totalFixed - fixedOverhead);
            const float availableLabels = std::max(0.f, rect.width - fixedOverhead);
            labelBudgetScale = totalLabels > 0.f ? std::min(1.f, availableLabels / totalLabels) : 0.f;
        }
    }

    float drawTotal = 0.f;
    std::vector<float> drawnLabelWidths(measured.size(), 0.f);
    std::vector<float> drawnTextWidths(measured.size(), 0.f);
    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (i > 0) drawTotal += kDividerStep;
        drawnLabelWidths[i] = measured[i].labelWidth * labelBudgetScale;
        drawnTextWidths[i] = measured[i].textWidth * textScale;
        drawTotal += kDotSize + kDotGap + drawnLabelWidths[i] +
            (!measured[i].label.empty() && !measured[i].text.empty() ? kLabelGap : 0.f) +
            drawnTextWidths[i];
    }

    const float cy = rect.y + rect.height * .5f;
    const float textTop = cy - 9.f;
    float x = rect.x + (drawTotal < rect.width ? (rect.width - drawTotal) * .5f : 0.f);

    canvas.PushClip(rect);
    for (std::size_t i = 0; i < measured.size(); ++i) {
        if (i > 0) {
            canvas.Rounded({x + kDividerSideGap, cy - 6.f, kDividerWidth, 12.f}, .5f, 0xffffff, .18f * alpha);
            x += kDividerStep;
        }
        const auto& item = measured[i];
        canvas.Rounded({x, cy - kDotSize * .5f, kDotSize, kDotSize}, kDotSize * .5f, item.colors.dot, alpha);
        x += kDotSize + kDotGap;
        if (!item.label.empty() && drawnLabelWidths[i] > 1.f) {
            const std::wstring fitted = FitWeightedText(canvas, item.label, drawnLabelWidths[i], kFontSize, WidgetTextWeight::Semibold);
            canvas.Text(fitted, {x, textTop, drawnLabelWidths[i] + 1.f, 18.f}, kFontSize, item.colors.label, alpha, WidgetTextWeight::Semibold);
            x += drawnLabelWidths[i];
        }
        if (!item.label.empty() && !item.text.empty()) x += kLabelGap;
        if (!item.text.empty() && drawnTextWidths[i] > 1.f) {
            const std::wstring fitted = FitWeightedText(canvas, item.text, drawnTextWidths[i], kFontSize, WidgetTextWeight::Medium);
            canvas.Text(fitted, {x, textTop, drawnTextWidths[i] + 1.f, 18.f}, kFontSize, item.colors.text, alpha, WidgetTextWeight::Medium);
            x += drawnTextWidths[i];
        }
    }
    canvas.PopClip();
}

}  // namespace lume::platform::windows
