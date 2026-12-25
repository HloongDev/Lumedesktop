#include "core/dynamic_island/custom_widget.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>

namespace lume::dynamic_island {
namespace {

constexpr std::size_t kMaxPayloadBytes = 65536;
constexpr std::size_t kMaxItems = 6;
constexpr std::size_t kMaxLabelBytes = 64;
constexpr std::size_t kMaxTextBytes = 160;
constexpr std::size_t kMaxSubtextBytes = 48;
constexpr std::int64_t kMinPollMs = 500;
constexpr std::int64_t kMaxPollMs = 60000;

bool IsAsciiSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string TruncateUtf8(std::string_view input, std::size_t maxBytes) {
    if (input.size() <= maxBytes) return std::string(input);
    // Back up off any UTF-8 continuation bytes so the cut lands on a character
    // boundary. input[end] is always in range here because size() > maxBytes.
    std::size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(input[end]) & 0xC0) == 0x80) --end;
    return std::string(input.substr(0, end));
}

std::string SanitizeField(std::string_view raw, std::size_t maxBytes) {
    std::string cleaned;
    cleaned.reserve(std::min(raw.size(), maxBytes));
    bool lastWasSpace = true;
    for (const char ch : raw) {
        if (ch == '\0') break;
        const char mapped = (ch == '\r' || ch == '\n' || ch == '\t') ? ' ' : ch;
        if (IsAsciiSpace(mapped)) {
            if (!lastWasSpace) {
                cleaned.push_back(' ');
                lastWasSpace = true;
            }
        } else {
            cleaned.push_back(mapped);
            lastWasSpace = false;
        }
        if (cleaned.size() >= maxBytes + 4) break;
    }
    while (!cleaned.empty() && IsAsciiSpace(cleaned.back())) cleaned.pop_back();
    return TruncateUtf8(cleaned, maxBytes);
}

bool ParsePercent(const nlohmann::json& value, float& out) {
    double number = 0.0;
    if (value.is_number_unsigned()) {
        number = static_cast<double>(value.get<std::uint64_t>());
    } else if (value.is_number_integer()) {
        number = static_cast<double>(value.get<std::int64_t>());
    } else if (value.is_number_float()) {
        number = value.get<double>();
    } else {
        return false;
    }
    if (!std::isfinite(number)) return false;
    out = static_cast<float>(std::clamp(number, 0.0, 100.0));
    return true;
}

CustomWidgetLevel ParseLevel(std::string_view raw) {
    std::string lower;
    lower.reserve(raw.size());
    for (const char ch : raw)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    if (lower == "alert" || lower == "error" || lower == "critical") return CustomWidgetLevel::Alert;
    if (lower == "warn" || lower == "warning") return CustomWidgetLevel::Warn;
    return CustomWidgetLevel::Ok;
}

}  // namespace

CustomWidgetState ParseCustomWidgetJson(std::string_view utf8Json) {
    if (utf8Json.empty() || utf8Json.size() > kMaxPayloadBytes) return {};
    const auto root = nlohmann::json::parse(utf8Json.begin(), utf8Json.end(), nullptr, false);
    if (!root.is_object()) return {};

    const auto itemsIt = root.find("items");
    if (itemsIt == root.end() || !itemsIt->is_array()) return {};

    CustomWidgetState state;
    if (const auto visibleIt = root.find("alwaysVisible"); visibleIt != root.end() && visibleIt->is_boolean())
        state.alwaysVisible = visibleIt->get<bool>();
    if (const auto pollIt = root.find("pollMs"); pollIt != root.end() && pollIt->is_number_integer()) {
        const auto rawPoll = pollIt->is_number_unsigned()
            ? static_cast<std::int64_t>(std::min<std::uint64_t>(pollIt->get<std::uint64_t>(), static_cast<std::uint64_t>(kMaxPollMs)))
            : pollIt->get<std::int64_t>();
        state.pollMs = static_cast<unsigned>(std::clamp(rawPoll, kMinPollMs, kMaxPollMs));
    }

    for (const auto& entry : *itemsIt) {
        if (state.items.size() >= kMaxItems) break;
        if (!entry.is_object()) continue;
        CustomWidgetItem item;
        if (const auto labelIt = entry.find("label"); labelIt != entry.end() && labelIt->is_string())
            item.label = SanitizeField(labelIt->get_ref<const std::string&>(), kMaxLabelBytes);
        if (const auto textIt = entry.find("text"); textIt != entry.end() && textIt->is_string())
            item.text = SanitizeField(textIt->get_ref<const std::string&>(), kMaxTextBytes);
        if (const auto subtextIt = entry.find("subtext"); subtextIt != entry.end() && subtextIt->is_string())
            item.subtext = SanitizeField(subtextIt->get_ref<const std::string&>(), kMaxSubtextBytes);
        if (const auto percentIt = entry.find("percent"); percentIt != entry.end())
            item.hasPercent = ParsePercent(*percentIt, item.percent);
        if (const auto percent2It = entry.find("percent2"); percent2It != entry.end())
            item.hasPercent2 = ParsePercent(*percent2It, item.percent2);
        if (item.label.empty() && item.text.empty() && item.subtext.empty() && !item.Ring()) continue;
        if (const auto levelIt = entry.find("level"); levelIt != entry.end() && levelIt->is_string())
            item.level = ParseLevel(levelIt->get_ref<const std::string&>());
        state.items.push_back(std::move(item));
    }

    if (state.items.empty()) return {};
    return state;
}

}  // namespace lume::dynamic_island
