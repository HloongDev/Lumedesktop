#pragma once
#include "platform/windows/dynamic_island/notification_receiver.h"

namespace lume::platform::windows {
namespace notification_text {
inline bool IsSpace(wchar_t c) {
    return c <= L' ' || c == 0x7f || c == 0xa0 || (c >= 0x2000 && c <= 0x200b) ||
           c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x3000 || c == 0xfeff;
}

inline bool IsAppName(std::string_view source, std::wstring_view text) {
    const auto matches = [text](std::wstring_view name) {
        return text.size() == name.size() &&
            CompareStringOrdinal(text.data(), static_cast<int>(text.size()),
                                 name.data(), static_cast<int>(name.size()), TRUE) == CSTR_EQUAL;
    };
    return source == "qq" ? matches(L"QQ") || matches(L"腾讯QQ") || matches(L"腾讯 QQ") :
        source == "wechat" ? matches(L"微信") || matches(L"WeChat") || matches(L"Weixin") :
        source == "mail" && (matches(L"网易邮箱大师") || matches(L"邮箱大师") ||
            matches(L"MailMaster") || matches(L"NetEase MailMaster"));
}

// Limit UTF-16 code units without splitting a surrogate pair, including when
// the upstream WinRT field was already cut in the middle of a pair.
inline std::wstring Clean(std::wstring_view input, std::size_t limit) {
    std::wstring result;
    bool space = false;
    for (std::size_t i = 0; i < input.size() && result.size() < limit; ++i) {
        const auto ch = input[i];
        if (IsSpace(ch)) { space = !result.empty(); continue; }
        if (ch >= 0xdc00 && ch <= 0xdfff) continue;
        const bool pair = ch >= 0xd800 && ch <= 0xdbff;
        if (pair && (i + 1 == input.size() || input[i + 1] < 0xdc00 || input[i + 1] > 0xdfff)) continue;
        if (result.size() + (space ? 1u : 0u) + (pair ? 2u : 1u) > limit) break;
        if (space) result.push_back(L' ');
        space = false;
        result.push_back(ch);
        if (pair) result.push_back(input[++i]);
    }
    return result;
}
}

// The caller has verified the notification source and preview permission.
// Keep field positions: an explicit empty body after a sender is not a message.
inline bool SetNotificationPreview(ReceivedIslandNotification& notice,
                                   const std::vector<std::wstring>& elements) {
    using namespace notification_text;
    notice.title.clear();
    notice.body.clear();
    if (elements.empty()) return false;
    constexpr std::size_t titleLimit = 120, bodyLimit = 240;
    std::wstring_view first = elements.front();
    while (!first.empty() && IsSpace(first.front())) first.remove_prefix(1);
    const auto split = first.find_first_of(L"\r\n\u2028\u2029");
    const auto rest = split == std::wstring_view::npos ? std::wstring_view{} : first.substr(split);
    notice.body = Clean(rest, bodyLimit);
    if (elements.size() == 1 && notice.body.empty()) {
        // A one-line toast has no separate title field.
        notice.body = Clean(first, bodyLimit);
    } else {
        notice.title = Clean(first.substr(0, split), titleLimit);
        for (std::size_t i = 1; i < elements.size() && i < 8; ++i) {
            const auto separator = notice.body.empty() ? 0u : 1u;
            if (notice.body.size() + separator >= bodyLimit) break;
            const auto part = Clean(elements[i], bodyLimit - notice.body.size() - separator);
            if (part.empty()) continue;
            if (separator) notice.body.push_back(L' ');
            notice.body += part;
        }
    }
    if ((notice.title.empty() || IsAppName(notice.source, notice.title)) &&
        IsAppName(notice.source, notice.body)) notice.body.clear();
    return !notice.body.empty();
}
}
