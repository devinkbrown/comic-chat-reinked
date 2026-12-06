#pragma once

#include <afxstr.h>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace classic_irc {
inline CString ping_request(std::int64_t sent) {
    CString request;
    request.Format("\x01PING %lld\x01", static_cast<long long>(sent));
    return request;
}

inline std::optional<std::int64_t> ping_elapsed(std::string_view reply, std::int64_t now) {
    const auto begin = reply.find_first_not_of(" \t");
    if (begin == reply.npos || now < 0) return std::nullopt;
    reply.remove_prefix(begin);
    if (!reply.empty() && reply.back() == '\x01') reply.remove_suffix(1);
    while (!reply.empty() && (reply.back() == ' ' || reply.back() == '\t')) reply.remove_suffix(1);
    if (!reply.empty() && reply.front() == '+') reply.remove_prefix(1);
    std::int64_t sent = 0;
    const auto end = reply.data() + reply.size();
    const auto parsed = std::from_chars(reply.data(), end, sent);
    if (parsed.ec != std::errc{} || parsed.ptr != end || sent < 0) return std::nullopt;
    return now - sent;
}
}
