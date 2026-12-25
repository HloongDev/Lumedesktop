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

    bool operator==(const CustomWidgetItem& other) const {
        return label == other.label && text == other.text && level == other.level;
    }
    bool operator!=(const CustomWidgetItem& other) const { return !(*this == other); }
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
