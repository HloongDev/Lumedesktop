#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace lume::dynamic_island {

enum class CustomWidgetLevel { Ok, Warn, Alert };

struct CustomWidgetItem {
    std::string label;
    std::string text;
    CustomWidgetLevel level = CustomWidgetLevel::Ok;
    // Optional ring mode. When either percentage is present the item is drawn
    // as a concentric progress ring instead of plain text.
    bool hasPercent = false;
    float percent = 0.f;
    bool hasPercent2 = false;
    float percent2 = 0.f;
    std::string subtext;

    bool operator==(const CustomWidgetItem& other) const {
        return label == other.label && text == other.text && level == other.level &&
            hasPercent == other.hasPercent && percent == other.percent &&
            hasPercent2 == other.hasPercent2 && percent2 == other.percent2 &&
            subtext == other.subtext;
    }
    bool operator!=(const CustomWidgetItem& other) const { return !(*this == other); }
    bool Ring() const { return hasPercent || hasPercent2; }
};

struct CustomWidgetState {
    std::vector<CustomWidgetItem> items;
    bool alwaysVisible = true;
    unsigned pollMs = 2000;

    bool Empty() const { return items.empty(); }
    bool operator==(const CustomWidgetState& other) const {
        return items == other.items && alwaysVisible == other.alwaysVisible && pollMs == other.pollMs;
    }
    bool operator!=(const CustomWidgetState& other) const { return !(*this == other); }
};

// Parses a UTF-8 JSON document (at most 64 KiB) describing compact status items.
// Never throws; returns an empty state on any missing, oversized, or invalid input.
CustomWidgetState ParseCustomWidgetJson(std::string_view utf8Json);

}  // namespace lume::dynamic_island
