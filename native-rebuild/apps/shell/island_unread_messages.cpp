#include "apps/shell/island_unread_messages.h"
#include "vendor/nlohmann/json.hpp"
#include <algorithm>

namespace lume::shell {
namespace {
constexpr std::int64_t MaxReceivedAt = 32535215999LL;
std::string BoundedMessageId(std::string_view id) {
    return id.size() <= 128 && id.find('\0') == std::string_view::npos ? std::string(id) : std::string{};
}
}

IslandUnreadMessages::IslandUnreadMessages(settings::IFileStore& store, std::string path)
    : files(store), preferencesPath(std::move(path)) {}

bool IslandUnreadMessages::KnownSource(std::string_view source) {
    return source == "qq" || source == "wechat";
}

std::string IslandUnreadMessages::Path() const {
    if (preferencesPath.empty()) return {};
    const auto suffix = preferencesPath.rfind(".json");
    return suffix != std::string::npos && suffix + 5 == preferencesPath.size()
        ? preferencesPath.substr(0, suffix) + "-unread-messages.json"
        : preferencesPath + ".unread-messages.json";
}

void IslandUnreadMessages::Load() {
    entries.clear();
    nextId = 0;
    const auto path = Path();
    std::string bytes;
    if (path.empty() || !files.ReadBounded(path, MaxBytes, bytes)) return;
    const auto document = nlohmann::json::parse(bytes, nullptr, false);
    if (!document.is_object() || document.value("version", nlohmann::json{}) != 1) return;
    const auto rows = document.find("entries");
    if (rows == document.end() || !rows->is_array()) return;
    bool rewrite = false;
    for (const auto& row : *rows) {
        if (!row.is_object() || !row.contains("source") || !row["source"].is_string() ||
            !row.contains("receivedAt") || !row["receivedAt"].is_number_integer()) {
            rewrite = true;
            continue;
        }
        const auto source = row["source"].get<std::string>();
        const auto receivedAt = row["receivedAt"].get<std::int64_t>();
        if (!KnownSource(source) || receivedAt <= 0 || receivedAt > MaxReceivedAt) {
            rewrite = true;
            continue;
        }
        // 旧版本可能落盘过标题或正文，读入时直接丢弃并重写文件。
        if (row.contains("title") || row.contains("body")) rewrite = true;
        if (entries.size() == MaxEntries) {
            rewrite = true;
            break;
        }
        std::string messageId;
        if (const auto value = row.find("id"); value != row.end() && value->is_string())
            messageId = BoundedMessageId(value->get_ref<const std::string&>());
        entries.push_back({source, receivedAt, std::move(messageId), ++nextId});
    }
    if (rewrite) Save();
}

bool IslandUnreadMessages::Save() const {
    const auto path = Path();
    if (path.empty()) return false;
    auto rows = nlohmann::json::array();
    for (const auto& row : entries) {
        nlohmann::json value{{"source", row.source}, {"receivedAt", row.receivedAt}};
        if (!row.messageId.empty()) value["id"] = row.messageId;
        rows.push_back(std::move(value));
    }
    const auto bytes = nlohmann::json{{"version", 1}, {"entries", std::move(rows)}}.dump();
    const auto temporary = path + ".tmp";
    if (bytes.size() <= MaxBytes && files.Write(temporary, bytes) && files.Rename(temporary, path)) return true;
    files.Remove(temporary);
    return false;
}

std::uint64_t IslandUnreadMessages::Record(std::string_view source, std::string_view messageId, std::int64_t receivedAt) {
    if (!KnownSource(source) || receivedAt <= 0 || receivedAt > MaxReceivedAt) return 0;
    const auto id = BoundedMessageId(messageId);
    if (!id.empty()) {
        entries.erase(std::remove_if(entries.begin(), entries.end(),
            [&](const auto& row) { return row.source == source && row.messageId == id; }), entries.end());
    }
    entries.push_front({std::string(source), receivedAt, id, ++nextId});
    while (entries.size() > MaxEntries) entries.pop_back();
    Save();
    return entries.front().id;
}

bool IslandUnreadMessages::MarkRead(std::uint64_t id) {
    if (!id) return false;
    const auto found = std::find_if(entries.begin(), entries.end(), [id](const auto& row) { return row.id == id; });
    if (found == entries.end()) return false;
    const auto index = found - entries.begin();
    auto row = std::move(*found);
    entries.erase(found);
    if (!Save()) {
        entries.insert(entries.begin() + index, std::move(row));
        return false;
    }
    return true;
}

bool IslandUnreadMessages::Clear() {
    if (entries.empty()) return true;
    auto previous = std::move(entries);
    entries.clear();
    if (!Save()) {
        entries = std::move(previous);
        return false;
    }
    return true;
}
}