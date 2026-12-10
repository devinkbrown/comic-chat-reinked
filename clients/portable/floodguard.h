// SPDX-License-Identifier: MIT
#pragma once
// Flood protection shared by every client.
//
// Incoming: someone who floods with lines or text, repeats the same line,
// sends a burst of CTCP requests, or keeps changing nick or joining and
// leaving is ignored for a few minutes. People who are ignored are matched by
// host (*!*@host), so clones on one host are ignored together. Spam sent by
// several people at once (the same line from many senders) ignores each of
// them. When the whole room floods with lines (a clone or bot attack), lines
// from people who joined in the last minute are held back until it calms.
//
// Outgoing: lines are paced with the server's own penalty clock (RFC 1459
// section 8.10: two seconds a line, ten banked), so a long paste never gets
// you disconnected for "Excess Flood".
#include <chrono>
#include <cstddef>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace comic_flood {

using Clock = std::chrono::steady_clock;

// ctcp is a request that may be answered; ctcpReply is a notice answering one.
enum class Event { message, ctcp, nick, join, part, ctcpReply };

struct Settings {
    bool enabled = true;
    int lines = 7, lineSeconds = 6;          // lines from one host
    int bytes = 1600, byteSeconds = 6;       // text from one host
    int repeats = 3, repeatSeconds = 20;     // the same line again from one host
    int spam = 4, spamSeconds = 20;          // the same line from several people
    int ctcps = 3, ctcpSeconds = 15;         // CTCP requests from one host
    int ctcpTotal = 8;                       // CTCP requests from everyone, in ctcpSeconds
    int nicks = 3, nickSeconds = 30;         // nick changes
    int cycles = 4, cycleSeconds = 60;       // joins and leaves
    int roomLines = 30, roomSeconds = 6;     // lines from everyone in the room
    int newcomerSeconds = 60;                // held back while the room floods
    int ignoreMinutes = 3;
    bool pace = true;                        // pace outgoing lines
};

struct Verdict {
    bool drop = false;        // do not show this (or for joins, leaves and nick changes: do not announce it)
    bool ignoredNow = false;  // this line started an ignore; say so once
    std::string mask;         // the ignored mask
    std::string reason;       // what they flooded with, such as "repeated lines"
};

struct Ignore {
    std::string mask, reason;
    std::optional<Clock::time_point> until;   // none: until removed
};

// *!*@host from a nick and user@host; nick!*@* when the host is unknown.
std::string maskOf(const std::string& nick, const std::string& userhost);
// IRC wildcard match (* and ?, case-insensitive) of a mask against nick!user@host.
bool maskMatches(std::string_view mask, std::string_view nickUserHost);

class Guard {
public:
    explicit Guard(Settings settings = {});

    Settings& settings() { return settings_; }
    const Settings& settings() const { return settings_; }

    // An event from someone else. userhost is user@host from the prefix
    // (empty if the server did not send it). text is the line, for messages.
    Verdict incoming(Event event, const std::string& nick, const std::string& userhost,
                     std::string_view text = {}, Clock::time_point now = Clock::now());
    bool ignored(const std::string& nick, const std::string& userhost, Clock::time_point now = Clock::now()) const;

    // /ignore and /unignore. A nick is turned into its host mask when the
    // guard has seen it. minutes <= 0 ignores until removed.
    std::string ignore(const std::string& nickOrMask, int minutes, std::string reason = "by you",
                       Clock::time_point now = Clock::now());
    bool unignore(const std::string& nickOrMask);
    void clearIgnores();
    std::vector<Ignore> ignores(Clock::time_point now = Clock::now()) const;

    bool roomFlooded(Clock::time_point now = Clock::now()) const;
    // Forgets the rates (on disconnect or when joining another room); ignores stay.
    void reset();

    // Outgoing: how long a line of this many bytes must wait; zero to send now.
    std::chrono::milliseconds sendDelay(std::size_t bytes, Clock::time_point now = Clock::now()) const;
    void sent(std::size_t bytes, Clock::time_point now = Clock::now());
    // A full burst again, as after signing in: registration does not use it up.
    void restartPacing() { penalty_ = {}; }

private:
    struct Times {
        std::deque<Clock::time_point> at;
        int count(Clock::time_point now, int seconds);
        void add(Clock::time_point now) { at.push_back(now); }
    };
    struct Host {
        Times lines, ctcps, nicks, cycles;
        std::deque<std::pair<Clock::time_point, std::size_t>> bytes;
        std::deque<std::pair<Clock::time_point, std::string>> said;
        std::optional<Clock::time_point> joined;
        Clock::time_point last{};
    };
    Settings settings_;
    std::map<std::string, Host> hosts_;                   // by mask
    std::map<std::string, std::string> masks_;            // lower-case nick -> mask
    std::map<std::string, Ignore> ignores_;               // by lower-case mask
    std::deque<std::pair<Clock::time_point, std::string>> spam_;   // (when, line) from everyone
    std::map<std::string, std::vector<std::string>> spamMasks_;    // line -> masks that said it
    Times room_;
    Times ctcpAll_;  // requests let through, from every host
    std::optional<Clock::time_point> floodedUntil_;
    Clock::time_point sweptAt_{};  // when ignores and hosts were last swept
    Clock::time_point penalty_{};

    Verdict ignoreFor(const std::string& mask, const std::string& reason, Clock::time_point now);
    void prune(Clock::time_point now);
    void sweep(Clock::time_point now);
};

// The /flood, /ignore and /unignore commands, the same in every client.
bool isCommand(std::string_view name);
// Runs one; returns the lines to show the user (never sent to the room).
std::vector<std::string> command(Guard& guard, std::string_view name, std::string_view arguments,
                                 Clock::time_point now = Clock::now());
// One line describing the settings, for /flood.
std::string describe(const Guard& guard, Clock::time_point now = Clock::now());

// The settings as one line of name=value pairs, for each client's own
// settings store, and back. Unknown names are skipped and numbers are kept
// within sensible limits, so an old or hand-edited line still loads.
std::string save(const Settings& settings);
Settings load(std::string_view text);

} // namespace comic_flood
