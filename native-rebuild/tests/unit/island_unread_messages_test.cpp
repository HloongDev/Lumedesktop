#include "apps/shell/island_unread_messages.h"
#include "vendor/nlohmann/json.hpp"
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

namespace {
using namespace lume;
using Json = nlohmann::json;
using shell::IslandUnreadMessages;

void Check(bool value, const char* reason) {
    if (!value) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}

struct Files final : settings::IFileStore {
    std::map<std::string, std::string> values;
    bool fail = false;
    bool Read(const std::string& path, std::string& out) const override {
        const auto found = values.find(path);
        if (found == values.end()) return false;
        out = found->second;
        return true;
    }
    bool ReadBounded(const std::string& path, std::size_t limit, std::string& out) const override {
        const auto found = values.find(path);
        if (found == values.end() || found->second.size() > limit) return false;
        out = found->second;
        return true;
    }
    bool Exists(const std::string& path) const override { return values.count(path) != 0; }
    bool Write(const std::string& path, const std::string& value) override {
        if (fail) return false;
        values[path] = value;
        return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        if (fail || !Exists(from)) return false;
        values[to] = values[from];
        values.erase(from);
        return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
};

const char* Path = "state/island-unread-messages.json";

void CheckPaths() {
    Files files;
    Check(IslandUnreadMessages(files, "state/island.json").Path() == Path,
          "a preferences file keeps its name with the unread suffix");
    Check(IslandUnreadMessages(files, "state/island").Path() == "state/island.unread-messages.json",
          "other preference names append the unread suffix");
    Check(IslandUnreadMessages(files, "").Path().empty(), "an empty preferences path has no unread file");
}

void CheckRecordAndReload() {
    Files files;
    std::uint64_t first = 0;
    {
        IslandUnreadMessages unread(files, "state/island.json");
        Check(unread.Record("mail", "m0", 1000) == 0 && unread.Size() == 0,
              "sources outside QQ and WeChat never enter the unread list");
        first = unread.Record("qq", "m1", 1000);
        const auto second = unread.Record("wechat", "m2", 2000);
        Check(first > 0 && second > first && unread.Size() == 2, "received QQ and WeChat messages are recorded");
        const auto stored = Json::parse(files.values.at(Path));
        Check(stored["version"] == 1 && stored["entries"].size() == 2 &&
              stored["entries"][0]["source"] == "wechat" && stored["entries"][0]["receivedAt"] == 2000 &&
              stored["entries"][0]["id"] == "m2" && stored["entries"][1]["source"] == "qq" &&
              stored["entries"][1]["receivedAt"] == 1000, "the unread file stores newest first with source and time");
        Check(!stored["entries"][0].contains("title") && !stored["entries"][0].contains("body"),
              "the unread file never stores message titles or bodies");
    }
    IslandUnreadMessages reloaded(files, "state/island.json");
    reloaded.Load();
    const auto& rows = reloaded.Entries();
    Check(rows.size() == 2 && rows[0].source == "wechat" && rows[0].receivedAt == 2000 && rows[0].messageId == "m2" &&
          rows[1].source == "qq" && rows[1].receivedAt == 1000 && rows[1].messageId == "m1",
          "reopening the island restores the persisted unread list in order");
    const auto readId = rows[0].id;
    Check(reloaded.MarkRead(readId) && reloaded.Size() == 1 && reloaded.Entries()[0].messageId == "m1",
          "marking an unread entry read removes just that entry");
    Check(Json::parse(files.values.at(Path))["entries"].size() == 1,
          "marking read is saved immediately");
    Check(!reloaded.MarkRead(readId) && reloaded.Size() == 1, "a removed entry cannot be marked read twice");
}

void CheckDeduplication() {
    Files files;
    IslandUnreadMessages unread(files, "state/island.json");
    unread.Record("qq", "same", 100);
    unread.Record("wechat", "other", 200);
    unread.Record("qq", "same", 300);
    Check(unread.Size() == 2 && unread.Entries()[0].source == "qq" && unread.Entries()[0].receivedAt == 300 &&
          unread.Entries()[1].source == "wechat", "a repeated message identity replaces the older entry at the top");
    unread.Record("wechat", "same", 400);
    Check(unread.Size() == 3, "the same identity from another app is a separate message");
    unread.Record("qq", "", 500);
    unread.Record("qq", "", 600);
    Check(unread.Size() == 5, "messages without a stable identity are never deduplicated");
    unread.Record("qq", std::string(200, 'x'), 700);
    const auto stored = Json::parse(files.values.at(Path))["entries"];
    Check(unread.Size() == 6 && !stored[0].contains("id"), "an oversized message identity is dropped");
}

void CheckCapacity() {
    Files files;
    IslandUnreadMessages unread(files, "state/island.json");
    for (int i = 1; i <= 55; ++i) unread.Record(i % 2 ? "qq" : "wechat", "m" + std::to_string(i), 1000 + i);
    Check(unread.Size() == IslandUnreadMessages::MaxEntries, "the unread list keeps at most fifty entries");
    Check(unread.Entries().front().receivedAt == 1055 && unread.Entries().back().receivedAt == 1006,
          "the newest fifty entries survive and the oldest are evicted");
    Check(Json::parse(files.values.at(Path))["entries"].size() == 50, "the persisted list is capped as well");
    IslandUnreadMessages reloaded(files, "state/island.json");
    reloaded.Load();
    Check(reloaded.Size() == 50 && reloaded.Entries().front().messageId == "m55" &&
          reloaded.Entries().back().messageId == "m6", "reloading keeps the same capped order");
}

void CheckLegacyContentCleanup() {
    Files files;
    files.values[Path] = Json{{"version", 1}, {"entries", Json::array({
        Json{{"source", "qq"}, {"receivedAt", 3000}, {"id", "m3"}, {"title", "秘密"}, {"body", "正文预览"}},
        Json{{"source", "mail"}, {"receivedAt", 2900}},
        Json{{"source", "wechat"}, {"receivedAt", 0}},
        Json{{"source", "wechat"}, {"receivedAt", 2800}, {"id", "m2"}},
        Json{{"source", "qq"}, {"receivedAt", "bad"}}
    })}}.dump();
    IslandUnreadMessages unread(files, "state/island.json");
    unread.Load();
    Check(unread.Size() == 2 && unread.Entries()[0].source == "qq" && unread.Entries()[0].receivedAt == 3000 &&
          unread.Entries()[1].source == "wechat" && unread.Entries()[1].receivedAt == 2800,
          "loading keeps valid entries and skips unknown sources and invalid times");
    const auto stored = Json::parse(files.values.at(Path));
    Check(stored["entries"].size() == 2 && !stored["entries"][0].contains("title") &&
          !stored["entries"][0].contains("body") && stored.dump().find("秘密") == std::string::npos,
          "legacy titles and bodies are dropped and the file is rewritten without them");
}

void CheckInvalidDocuments() {
    Files files;
    const std::string garbage = "{not json";
    files.values[Path] = garbage;
    IslandUnreadMessages unread(files, "state/island.json");
    unread.Load();
    Check(unread.Size() == 0 && files.values.at(Path) == garbage, "an unreadable file is ignored without rewriting");
    files.values[Path] = Json{{"version", 2}, {"entries", Json::array()}}.dump();
    unread.Load();
    Check(unread.Size() == 0, "an unknown unread file version loads nothing");
    files.values[Path] = std::string(IslandUnreadMessages::MaxBytes + 1, ' ');
    unread.Load();
    Check(unread.Size() == 0, "an oversized unread file is rejected before parsing");
    files.values[Path] = Json{{"version", 1}, {"entries", Json::array()}}.dump();
    unread.Load();
    Check(unread.Size() == 0, "an empty unread list loads cleanly");
}

void CheckOversizedLoad() {
    Files files;
    auto rows = Json::array();
    for (int i = 60; i >= 1; --i)
        rows.push_back(Json{{"source", "qq"}, {"receivedAt", 1000 + i}, {"id", "m" + std::to_string(i)}});
    files.values[Path] = Json{{"version", 1}, {"entries", rows}}.dump();
    IslandUnreadMessages unread(files, "state/island.json");
    unread.Load();
    Check(unread.Size() == 50 && unread.Entries()[0].messageId == "m60" && unread.Entries()[49].messageId == "m11",
          "an oversized saved list keeps the newest fifty entries");
    Check(Json::parse(files.values.at(Path))["entries"].size() == 50, "the trimmed list is written back");
}

void CheckFailureRollback() {
    Files files;
    IslandUnreadMessages unread(files, "state/island.json");
    const auto first = unread.Record("qq", "m1", 1000);
    unread.Record("wechat", "m2", 2000);
    const auto saved = files.values.at(Path);
    files.fail = true;
    Check(!unread.MarkRead(first) && unread.Size() == 2 && unread.Entries()[1].id == first &&
          files.values.at(Path) == saved, "a failed save restores the marked entry and leaves the file untouched");
    Check(!unread.Clear() && unread.Size() == 2 && files.values.at(Path) == saved,
          "a failed clear keeps every unread entry and leaves the file untouched");
    files.fail = false;
    Check(unread.Clear() && unread.Size() == 0, "clearing removes the whole unread list");
    Check(Json::parse(files.values.at(Path))["entries"].empty(), "clearing persists an empty list");
    Check(unread.Clear() && unread.Size() == 0, "clearing an empty list is a no-op");
}
}

int main() {
    CheckPaths();
    CheckRecordAndReload();
    CheckDeduplication();
    CheckCapacity();
    CheckLegacyContentCleanup();
    CheckInvalidDocuments();
    CheckOversizedLoad();
    CheckFailureRollback();
    std::cout << "ISLAND_UNREAD_MESSAGES_PASS: persistence, deduplication, cap, cleanup and rollback\n";
    return 0;
}