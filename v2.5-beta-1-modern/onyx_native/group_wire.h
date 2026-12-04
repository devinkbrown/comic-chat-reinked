// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "../../portable-client/ircv3.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
namespace classic_onyx {
inline int digit(char c) {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    return c == '-' ? 62 : c == '_' ? 63 : -1;
}
inline bool base64url(std::string_view wire, std::string &out) {
    if (wire.empty() || wire.size() > 4086 || wire.size() % 4 == 1)
        return false;
    unsigned bits = 0, carry = 0;
    out.clear();
    out.reserve(wire.size() * 3 / 4);
    for (char ch : wire) {
        const int part = digit(ch);
        if (part < 0)
            return false;
        carry = (carry << 6) | unsigned(part);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(char(carry >> bits));
            carry &= (1u << bits) - 1;
        }
    }
    return carry == 0; // Reject non-canonical residual bits.
}
inline bool deviceId(std::string_view id) {
    return id.size() == 27 && id.starts_with("ogc1-") &&
           std::all_of(id.begin() + 5, id.end(), [](char c) { return digit(c) >= 0; });
}
inline bool protectedFrame(const ircv3::Message &m, std::string_view exactRoom) {
    const auto &p = m.parameters;
    if (exactRoom.empty() || exactRoom.find_first_of(" ,:\r\n") != exactRoom.npos ||
        (exactRoom.front() != '#' && exactRoom.front() != '&') || !m.prefix.empty() || p.empty() ||
        p[0] != exactRoom)
        return false;
    std::string body;
    if (m.command == "PRIVMSG") {
        if (p.size() != 2 || m.tags.size() != 1 || !m.tags.contains("+onyx/e2ee") ||
            m.tags.at("+onyx/e2ee") != "mls" || !p[1].starts_with("ONYXROOM1 "))
            return false;
        if (!base64url(std::string_view(p[1]).substr(10), body) || body.size() < 34 || body.size() > 3064 ||
            body[0] != 1)
            return false;
        return (body[1] | body[2] | body[3] | body[4]) != 0;
    }
    if (m.command != "E2EEGROUP" || !m.tags.empty() || p.size() < 4 || !deviceId(p[2]))
        return false;
    const bool commit = p[1] == "commit" && p.size() == 4;
    const bool welcome =
        p[1] == "welcome" && p.size() == 6 && !p[3].empty() && p[3].size() <= 64 && deviceId(p[4]);
    if ((!commit && !welcome) || !base64url(p.back(), body))
        return false;
    const size_t length = commit ? 151 : 207;
    return body.size() == 108 + length && body.starts_with("OGC1") && body[4] == 2 &&
           body[5] == (commit ? 3 : 2) && (body[6] | body[7] | body[8] | body[9]) != 0 && body[10] == 0 &&
           static_cast<unsigned char>(body[11]) == length &&
           std::string_view(body).substr(12).starts_with(commit ? "OGCMT2" : "OGW1");
}
} // namespace classic_onyx
