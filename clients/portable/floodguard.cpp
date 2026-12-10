// SPDX-License-Identifier: MIT
#include "floodguard.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace comic_flood {
namespace {

std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

// The text that counts when comparing lines: no colours or styles, no Comic
// Chat pose annotation, folded case and spacing.
std::string normalized(std::string_view text) {
    if (text.size() > 2 && text[0] == '(' && text[1] == '#') {
        const auto close = text.find(") ");
        if (close != std::string_view::npos && close < 48) text.remove_prefix(close + 2);
    }
    std::string out;
    bool space = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 3) {   // colour: \x03 then up to two digits, optionally ,two digits
            std::size_t digits = 0;
            while (digits < 2 && i + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[i + 1]))) { ++i; ++digits; }
            if (digits && i + 2 < text.size() && text[i + 1] == ',' && std::isdigit(static_cast<unsigned char>(text[i + 2]))) {
                i += 2;
                if (i + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[i + 1]))) ++i;
            }
            continue;
        }
        if (c < 32) continue;
        if (std::isspace(c)) { space = !out.empty(); continue; }
        if (space) out += ' ';
        space = false;
        out += char(std::tolower(c));
    }
    return out;
}

std::string reasonFor(Event event) {
    switch (event) {
    case Event::ctcp:
    case Event::ctcpReply: return "CTCP requests";
    case Event::nick: return "nick changes";
    case Event::join:
    case Event::part: return "joining and leaving";
    default: return "lines";
    }
}

bool looksLikeMask(std::string_view text) {
    return text.find_first_of("!@*?") != std::string_view::npos;
}

} // namespace

std::string maskOf(const std::string& nick, const std::string& userhost) {
    const auto at = userhost.rfind('@');
    if (at != std::string::npos && at + 1 < userhost.size()) return "*!*@" + lower(userhost.substr(at + 1));
    return lower(nick) + "!*@*";
}

bool maskMatches(std::string_view mask, std::string_view nickUserHost) {
    // Iterative wildcard match with backtracking to the last star.
    std::size_t m = 0, s = 0, star = std::string_view::npos, mark = 0;
    auto same = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    while (s < nickUserHost.size()) {
        if (m < mask.size() && (mask[m] == '?' || same(mask[m], nickUserHost[s]))) { ++m; ++s; }
        else if (m < mask.size() && mask[m] == '*') { star = m++; mark = s; }
        else if (star != std::string_view::npos) { m = star + 1; s = ++mark; }
        else return false;
    }
    while (m < mask.size() && mask[m] == '*') ++m;
    return m == mask.size();
}

int Guard::Times::count(Clock::time_point now, int seconds) {
    const auto since = now - std::chrono::seconds(seconds);
    while (!at.empty() && at.front() < since) at.pop_front();
    return int(at.size());
}

Guard::Guard(Settings settings) : settings_(settings) {}

Verdict Guard::ignoreFor(const std::string& mask, const std::string& reason, Clock::time_point now) {
    Verdict verdict;
    verdict.drop = true;
    verdict.mask = mask;
    verdict.reason = reason;
    auto& entry = ignores_[lower(mask)];
    verdict.ignoredNow = entry.mask.empty() || (entry.until && *entry.until <= now);
    entry.mask = mask;
    entry.reason = reason;
    entry.until = now + std::chrono::minutes(std::max(1, settings_.ignoreMinutes));
    return verdict;
}

void Guard::prune(Clock::time_point now) {
    // Sweeping every host is the costly part in a big room, and expired
    // entries do no harm for a moment, so it happens once a second.
    if (now - sweptAt_ >= std::chrono::seconds(1) || now < sweptAt_) {
        sweptAt_ = now;
        sweep(now);
    }
    const auto since = now - std::chrono::seconds(settings_.spamSeconds);
    while (!spam_.empty() && spam_.front().first < since) {
        auto found = spamMasks_.find(spam_.front().second);
        if (found != spamMasks_.end() && !found->second.empty()) {
            found->second.erase(found->second.begin());
            if (found->second.empty()) spamMasks_.erase(found);
        }
        spam_.pop_front();
    }
    if (floodedUntil_ && *floodedUntil_ <= now) floodedUntil_.reset();
}

void Guard::sweep(Clock::time_point now) {
    for (auto it = ignores_.begin(); it != ignores_.end();)
        it = it->second.until && *it->second.until <= now ? ignores_.erase(it) : std::next(it);
    const auto stale = now - std::chrono::minutes(10);
    for (auto host = hosts_.begin(); host != hosts_.end();)
        host = host->second.last < stale ? hosts_.erase(host) : std::next(host);
}

bool Guard::ignored(const std::string& nick, const std::string& userhost, Clock::time_point now) const {
    const std::string full = nick + "!" + (userhost.empty() ? std::string("*@*") : userhost);
    for (const auto& [key, entry] : ignores_) {
        if (entry.until && *entry.until <= now) continue;
        if (maskMatches(entry.mask, full)) return true;
    }
    return false;
}

Verdict Guard::incoming(Event event, const std::string& nick, const std::string& userhost, std::string_view text,
                        Clock::time_point now) {
    prune(now);
    const std::string mask = maskOf(nick, userhost);
    masks_[lower(nick)] = mask;
    if (event == Event::nick && !text.empty()) masks_[lower(text)] = mask;

    Verdict verdict;
    if (ignored(nick, userhost, now)) {
        verdict.drop = true;
        verdict.mask = mask;
        return verdict;
    }
    if (!settings_.enabled) return verdict;

    Host& host = hosts_[mask];
    host.last = now;
    switch (event) {
    case Event::ctcp:
    case Event::ctcpReply:
        host.ctcps.add(now);
        if (host.ctcps.count(now, settings_.ctcpSeconds) > settings_.ctcps) return ignoreFor(mask, reasonFor(event), now);
        if (event == Event::ctcpReply) return verdict;
        // Many hosts at once: leave the rest unanswered, ignoring nobody.
        if (ctcpAll_.count(now, settings_.ctcpSeconds) >= settings_.ctcpTotal) {
            verdict.drop = true;
            verdict.mask = mask;
            verdict.reason = "CTCP flood";
        } else {
            ctcpAll_.add(now);
        }
        return verdict;
    case Event::nick:
        host.nicks.add(now);
        if (host.nicks.count(now, settings_.nickSeconds) > settings_.nicks) return ignoreFor(mask, reasonFor(event), now);
        return verdict;
    case Event::join:
    case Event::part:
        if (event == Event::join) host.joined = now;
        host.cycles.add(now);
        if (host.cycles.count(now, settings_.cycleSeconds) > settings_.cycles) return ignoreFor(mask, reasonFor(event), now);
        return verdict;
    case Event::message:
        break;
    }

    // A message: per-host lines, volume and repeats.
    host.lines.add(now);
    if (host.lines.count(now, settings_.lineSeconds) > settings_.lines) return ignoreFor(mask, "lines", now);
    host.bytes.emplace_back(now, text.size());
    const auto byteSince = now - std::chrono::seconds(settings_.byteSeconds);
    while (!host.bytes.empty() && host.bytes.front().first < byteSince) host.bytes.pop_front();
    std::size_t total = 0;
    for (const auto& sized : host.bytes) total += sized.second;
    if (total > std::size_t(std::max(1, settings_.bytes))) return ignoreFor(mask, "too much text", now);

    const std::string line = normalized(text);
    if (!line.empty()) {
        const auto saidSince = now - std::chrono::seconds(settings_.repeatSeconds);
        while (!host.said.empty() && host.said.front().first < saidSince) host.said.pop_front();
        int same = 1;
        for (const auto& earlier : host.said) same += earlier.second == line;
        host.said.emplace_back(now, line);
        if (same > settings_.repeats) return ignoreFor(mask, "repeated lines", now);
    }

    // The same line from several people at once: spam, so ignore each of them.
    if (line.size() >= 8) {
        spam_.emplace_back(now, line);
        auto& senders = spamMasks_[line];
        senders.push_back(mask);
        std::set<std::string> distinct(senders.begin(), senders.end());
        if (int(distinct.size()) >= settings_.spam) {
            for (const auto& other : distinct)
                if (other != mask) ignoreFor(other, "spam", now);
            return ignoreFor(mask, "spam", now);
        }
    }

    // The whole room flooding: hold back people who only just arrived.
    room_.add(now);
    if (room_.count(now, settings_.roomSeconds) > settings_.roomLines)
        floodedUntil_ = now + std::chrono::seconds(settings_.roomSeconds * 2);
    if (floodedUntil_ && host.joined && now - *host.joined < std::chrono::seconds(settings_.newcomerSeconds)) {
        verdict.drop = true;
        verdict.mask = mask;
        verdict.reason = "room flood";
    }
    return verdict;
}

std::string Guard::ignore(const std::string& nickOrMask, int minutes, std::string reason, Clock::time_point now) {
    std::string mask = std::string(trim(nickOrMask));
    if (mask.empty()) return {};
    if (!looksLikeMask(mask)) {
        const auto known = masks_.find(lower(mask));
        mask = known != masks_.end() ? known->second : lower(mask) + "!*@*";
    }
    auto& entry = ignores_[lower(mask)];
    entry.mask = mask;
    entry.reason = std::move(reason);
    if (minutes > 0) entry.until = now + std::chrono::minutes(minutes);
    else entry.until.reset();
    return mask;
}

bool Guard::unignore(const std::string& nickOrMask) {
    std::string key = lower(trim(nickOrMask));
    if (!looksLikeMask(key)) {
        const auto known = masks_.find(key);
        bool removed = false;
        if (known != masks_.end()) removed = ignores_.erase(known->second) > 0;
        return ignores_.erase(key + "!*@*") > 0 || removed;
    }
    return ignores_.erase(key) > 0;
}

void Guard::clearIgnores() { ignores_.clear(); }

std::vector<Ignore> Guard::ignores(Clock::time_point now) const {
    std::vector<Ignore> out;
    for (const auto& [key, entry] : ignores_)
        if (!entry.until || *entry.until > now) out.push_back(entry);
    return out;
}

bool Guard::roomFlooded(Clock::time_point now) const { return floodedUntil_ && *floodedUntil_ > now; }

void Guard::reset() {
    hosts_.clear();
    spam_.clear();
    spamMasks_.clear();
    room_.at.clear();
    ctcpAll_.at.clear();
    floodedUntil_.reset();
}

namespace {
// Each line costs two seconds plus two milliseconds a byte; up to ten
// seconds may be banked, as servers allow before "Excess Flood".
constexpr auto kBank = std::chrono::milliseconds(10000);
std::chrono::milliseconds costOf(std::size_t bytes) { return std::chrono::milliseconds(2000 + 2 * std::int64_t(bytes)); }
} // namespace

std::chrono::milliseconds Guard::sendDelay(std::size_t bytes, Clock::time_point now) const {
    if (!settings_.enabled || !settings_.pace) return std::chrono::milliseconds(0);
    const auto start = std::max(penalty_, now);
    const auto over = start + costOf(bytes) - now - kBank;
    if (over <= Clock::duration::zero()) return std::chrono::milliseconds(0);
    return std::chrono::ceil<std::chrono::milliseconds>(over);
}

void Guard::sent(std::size_t bytes, Clock::time_point now) { penalty_ = std::max(penalty_, now) + costOf(bytes); }

bool isCommand(std::string_view name) {
    const std::string n = lower(name);
    return n == "flood" || n == "ignore" || n == "unignore";
}

std::string describe(const Guard& guard, Clock::time_point now) {
    const Settings& s = guard.settings();
    std::string text;
    if (!s.enabled) {
        text = "Flood protection is off; your own lines are sent as fast as you type.";
    } else {
        text = "Flood protection is on. Someone is ignored for " + std::to_string(s.ignoreMinutes) +
               " minutes after more than " + std::to_string(s.lines) + " lines in " + std::to_string(s.lineSeconds) +
               " s, " + std::to_string(s.repeats) + " repeats in " + std::to_string(s.repeatSeconds) + " s, " +
               std::to_string(s.ctcps) + " CTCP requests in " + std::to_string(s.ctcpSeconds) + " s, " +
               std::to_string(s.nicks) + " nick changes in " + std::to_string(s.nickSeconds) + " s or " +
               std::to_string(s.cycles) + " joins and leaves in " + std::to_string(s.cycleSeconds) +
               " s; the same line from " + std::to_string(s.spam) + " people is spam. At most " + std::to_string(s.ctcpTotal) +
               " CTCP requests from everyone are answered in " + std::to_string(s.ctcpSeconds) + " s. " +
               (s.pace ? "Your own lines are paced so the server does not disconnect you." : "");
    }
    const auto count = guard.ignores(now).size();
    if (count) text += " Ignoring " + std::to_string(count) + (count == 1 ? " mask" : " masks") + " (/ignore lists them).";
    return text;
}

std::vector<std::string> command(Guard& guard, std::string_view name, std::string_view arguments, Clock::time_point now) {
    const std::string verb = lower(name);
    std::string args(trim(arguments));
    std::string first = args.substr(0, args.find(' '));
    std::string rest = first.size() < args.size() ? std::string(trim(std::string_view(args).substr(first.size()))) : std::string();
    const std::string word = lower(first);

    auto list = [&] {
        std::vector<std::string> out;
        const auto entries = guard.ignores(now);
        if (entries.empty()) return std::vector<std::string>{"Nobody is ignored."};
        for (const auto& entry : entries) {
            std::string line = "Ignoring " + entry.mask + " (" + entry.reason;
            if (entry.until) {
                const auto left = std::chrono::duration_cast<std::chrono::seconds>(*entry.until - now).count();
                line += ", " + (left >= 60 ? std::to_string((left + 59) / 60) + " min" : std::to_string(left) + " s") + " left";
            }
            out.push_back(line + ")");
        }
        return out;
    };

    if (verb == "flood") {
        if (word == "on" || word == "off") {
            guard.settings().enabled = word == "on";
            if (!guard.settings().enabled) guard.reset();
            return {describe(guard, now)};
        }
        if (word == "list") return list();
        if (word == "clear") { guard.clearIgnores(); return {"Cleared every ignore."}; }
        if (word.empty()) return {describe(guard, now)};
        return {"Usage: /flood [on|off|list|clear]"};
    }
    if (verb == "ignore") {
        if (first.empty()) return list();
        int minutes = 0;
        if (!rest.empty()) {
            try { minutes = std::stoi(rest); } catch (...) { return {"Usage: /ignore nick-or-mask [minutes]"}; }
        }
        const std::string mask = guard.ignore(first, minutes, "by you", now);
        return {"Ignoring " + mask + (minutes > 0 ? " for " + std::to_string(minutes) + " min." : " until /unignore.")};
    }
    if (verb == "unignore") {
        if (word == "all" || word == "*") { guard.clearIgnores(); return {"Cleared every ignore."}; }
        if (first.empty()) return {"Usage: /unignore nick-or-mask | all"};
        return {guard.unignore(first) ? "No longer ignoring " + first + "." : first + " was not ignored."};
    }
    return {};
}

namespace {
struct Field { const char* name; int Settings::*value; int low, high; };
constexpr Field kFields[] = {
    {"lines", &Settings::lines, 2, 1000}, {"lineSeconds", &Settings::lineSeconds, 1, 3600},
    {"bytes", &Settings::bytes, 100, 100000}, {"byteSeconds", &Settings::byteSeconds, 1, 3600},
    {"repeats", &Settings::repeats, 2, 1000}, {"repeatSeconds", &Settings::repeatSeconds, 1, 3600},
    {"spam", &Settings::spam, 2, 1000}, {"spamSeconds", &Settings::spamSeconds, 1, 3600},
    {"ctcps", &Settings::ctcps, 1, 1000}, {"ctcpTotal", &Settings::ctcpTotal, 1, 1000},
    {"ctcpSeconds", &Settings::ctcpSeconds, 1, 3600},
    {"nicks", &Settings::nicks, 1, 1000}, {"nickSeconds", &Settings::nickSeconds, 1, 3600},
    {"cycles", &Settings::cycles, 1, 1000}, {"cycleSeconds", &Settings::cycleSeconds, 1, 3600},
    {"roomLines", &Settings::roomLines, 2, 10000}, {"roomSeconds", &Settings::roomSeconds, 1, 3600},
    {"newcomerSeconds", &Settings::newcomerSeconds, 0, 3600}, {"ignoreMinutes", &Settings::ignoreMinutes, 0, 10080},
};
} // namespace

std::string save(const Settings& settings) {
    std::string out = std::string("enabled=") + (settings.enabled ? "1" : "0") + " pace=" + (settings.pace ? "1" : "0");
    for (const auto& field : kFields) out += std::string(" ") + field.name + "=" + std::to_string(settings.*field.value);
    return out;
}

Settings load(std::string_view text) {
    Settings settings;
    while (!text.empty()) {
        const size_t space = text.find(' ');
        const std::string_view pair = text.substr(0, space);
        text = space == std::string_view::npos ? std::string_view() : text.substr(space + 1);
        const size_t equals = pair.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view name = pair.substr(0, equals), value = pair.substr(equals + 1);
        if (value.empty() || value.size() > 9 || value.find_first_not_of("0123456789") != std::string_view::npos) continue;
        const int number = std::stoi(std::string(value));
        if (name == "enabled") { settings.enabled = number != 0; continue; }
        if (name == "pace") { settings.pace = number != 0; continue; }
        for (const auto& field : kFields)
            if (name == field.name) settings.*field.value = std::clamp(number, field.low, field.high);
    }
    return settings;
}

} // namespace comic_flood
