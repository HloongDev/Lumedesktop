#pragma once
#include "core/settings/file_store.h"
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace lume::shell {
// 未读消息只保留来源、接收时间和去重用的消息编号，不保存标题和正文。
class IslandUnreadMessages final {
public:
    struct Entry {
        std::string source;
        std::int64_t receivedAt = 0;
        std::string messageId;
        std::uint64_t id = 0;
    };
    static constexpr std::size_t MaxEntries = 50;
    static constexpr std::size_t MaxBytes = 1024 * 1024;
    IslandUnreadMessages(settings::IFileStore& files, std::string preferencesPath);
    static bool KnownSource(std::string_view source);
    void Load();
    // 返回新条目的编号；同一来源的相同消息编号会先移除旧条目，未知来源返回 0。
    std::uint64_t Record(std::string_view source, std::string_view messageId, std::int64_t receivedAt);
    bool MarkRead(std::uint64_t id);
    bool Clear();
    std::size_t Size() const { return entries.size(); }
    const std::deque<Entry>& Entries() const { return entries; }
    std::string Path() const;
private:
    bool Save() const;
    settings::IFileStore& files;
    std::string preferencesPath;
    std::deque<Entry> entries;
    std::uint64_t nextId = 0;
};
}