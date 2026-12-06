// SPDX-License-Identifier: MIT
// The original Comic Chat's room data messages for backdrops and profiles
// (protsupp.cpp and ircproto.h in the 2.5 source), shared by every client.
#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace comic_data {

// ID_DEFAULT_PROFILE in the original's string table.
inline constexpr std::string_view default_profile = "This person is too lazy to create a profile entry.";
inline constexpr std::size_t max_profile = 400;  // bytes, so the reply fits one IRC line

inline constexpr std::string_view get_info = "# GetInfo", heres_info = "# HeresInfo: ",
                                  backdrop_new = "# BDrop2: ", backdrop_old = "# BDrop: ";

// A profile as it goes on the wire: one line of printable text, at most
// max_profile bytes (never splitting a UTF-8 character), or the default.
inline std::string clean_profile(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto u = static_cast<unsigned char>(c);
        if (u == '\r' || u == '\n' || u == '\t') { if (!out.empty() && out.back() != ' ') out += ' '; }
        else if (u >= 0x20 && u != 0x7f) out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
    if (out.size() > max_profile) {
        std::size_t end = max_profile;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out.resize(end);
    }
    return out.empty() ? std::string(default_profile) : out;
}

// The private reply to "# GetInfo".
inline std::string profile_reply(std::string_view profile) { return std::string(heres_info) + clean_profile(profile); }

// The profile in a "# HeresInfo: " reply, or nothing when it is not one.
inline std::optional<std::string> profile_of(std::string_view text) {
    if (!text.starts_with(heres_info)) return std::nullopt;
    return clean_profile(text.substr(heres_info.size()));
}

inline bool is_backdrop(std::string_view text) {
    return text.starts_with(backdrop_new) || text.starts_with(backdrop_old);
}

// A backdrop name from the wire: the file name without its folder or
// extension, lower case ("Field.BGB" -> "field"). Empty when unusable.
inline std::string backdrop_key(std::string_view name) {
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.remove_prefix(1);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.remove_suffix(1);
    if (const auto slash = name.find_last_of("/\\"); slash != std::string_view::npos) name.remove_prefix(slash + 1);
    if (const auto dot = name.find('.'); dot != std::string_view::npos) name = name.substr(0, dot);
    std::string out;
    for (const char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok || out.size() >= 64) return {};
        out += (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
    }
    return out;
}

// The backdrop a room message sets: "# BDrop2: name.bgb,url" or the older
// "# BDrop: name". Nothing when it is not one, empty when it names nothing
// usable. Only a room operator's counts (the caller checks).
inline std::optional<std::string> backdrop_of(std::string_view text) {
    if (text.starts_with(backdrop_new)) {
        auto rest = text.substr(backdrop_new.size());
        return backdrop_key(rest.substr(0, rest.find(',')));
    }
    if (text.starts_with(backdrop_old)) return backdrop_key(text.substr(backdrop_old.size()));
    return std::nullopt;
}

// The room property "bk" ("name,url") the original also sets.
inline std::string backdrop_of_property(std::string_view value) { return backdrop_key(value.substr(0, value.find(','))); }

// A backdrop as people read it: "field" -> "Field", "my_den" -> "My den".
inline std::string backdrop_title(std::string_view key) {
    std::string out(key);
    for (char& c : out) if (c == '_' || c == '-') c = ' ';
    if (!out.empty() && out.front() >= 'a' && out.front() <= 'z') out.front() = char(out.front() - 'a' + 'A');
    return out;
}

// The original sends each backdrop twice, "# BDrop2:" and then "# BDrop:" for
// older clients. Newer clients act on the first: this says whether a room
// backdrop line is new, and not the older copy of the one just before it.
class BackdropPairs {
public:
    bool fresh(std::string_view folded_sender, std::string_view text, std::string_view key) {
        const bool older = text.starts_with(backdrop_old);
        const bool copy = older && !sender_.empty() && sender_ == folded_sender && key_ == key;
        if (older) sender_.clear(), key_.clear();
        else sender_ = folded_sender, key_ = key;
        return !copy;
    }
    void reset() { sender_.clear(); key_.clear(); }

private:
    std::string sender_, key_;
};

// What an operator sends to give the room a backdrop, newest form first, as
// ChatSyncBackDrop does: newer clients take the first and ignore the second.
inline std::vector<std::string> backdrop_messages(std::string_view key) {
    const std::string name(key);
    return {std::string(backdrop_new) + name + ".bgb,", std::string(backdrop_old) + " " + name};
}

} // namespace comic_data
