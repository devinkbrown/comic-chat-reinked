// SPDX-License-Identifier: MIT
// Flood protection: who gets ignored, for what, and how outgoing lines are paced.
#include "../floodguard.h"

#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(condition)                                                                    \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                                     \
        }                                                                                   \
    } while (0)

using namespace comic_flood;
using std::chrono::milliseconds;
using std::chrono::seconds;

int main() {
    const Clock::time_point t0 = Clock::now();

    // Masks and wildcards.
    CHECK(maskOf("Bob", "bob@host.example") == "*!*@host.example");
    CHECK(maskOf("Bob", "") == "bob!*@*");
    CHECK(maskMatches("*!*@host.example", "bob!b@HOST.example"));
    CHECK(maskMatches("bo?!*@*", "Bob!x@y"));
    CHECK(!maskMatches("*!*@host.example", "bob!b@other.example"));
    CHECK(maskMatches("*", "anything!at@all"));

    {   // Normal conversation is never touched.
        Guard guard;
        for (int i = 0; i < 6; ++i) {
            const auto v = guard.incoming(Event::message, "alice", "a@one", "line " + std::to_string(i), t0 + seconds(i * 2));
            CHECK(!v.drop);
        }
        CHECK(guard.ignores(t0).empty());
    }
    {   // Too many lines from one host: ignored, once, then dropped silently.
        Guard guard;
        Verdict last;
        int started = 0;
        for (int i = 0; i < 9; ++i) {
            last = guard.incoming(Event::message, "flood", "f@bad", "x" + std::to_string(i), t0 + milliseconds(i * 200));
            started += last.ignoredNow;
        }
        CHECK(last.drop);
        CHECK(started == 1);
        CHECK(guard.ignored("flood", "f@bad", t0 + seconds(2)));
        // A clone on the same host is ignored too; another host is not.
        CHECK(guard.incoming(Event::message, "clone", "c@bad", "hello", t0 + seconds(3)).drop);
        CHECK(!guard.incoming(Event::message, "fine", "f@good", "hello", t0 + seconds(3)).drop);
        // The ignore lasts the set minutes, then lifts.
        CHECK(!guard.ignored("flood", "f@bad", t0 + std::chrono::minutes(4)));
    }
    {   // Repeating the same line, even with colours and a pose annotation.
        Guard guard;
        Verdict v;
        const char* lines[] = {"buy now", "\x03" "4BUY now", "(#G1E2RM0T0) buy   NOW", "buy now"};
        for (int i = 0; i < 4; ++i) v = guard.incoming(Event::message, "spam", "s@x", lines[i], t0 + seconds(i * 2));
        CHECK(v.drop && v.ignoredNow && v.reason == "repeated lines");
    }
    {   // The same line from several people: each is ignored.
        Guard guard;
        Verdict v;
        for (int i = 0; i < 4; ++i)
            v = guard.incoming(Event::message, "bot" + std::to_string(i), "b@host" + std::to_string(i),
                               "visit my great website today", t0 + seconds(i));
        CHECK(v.drop && v.reason == "spam");
        CHECK(guard.ignored("bot0", "b@host0", t0 + seconds(5)));
        CHECK(guard.ignored("bot3", "b@host3", t0 + seconds(5)));
        // Short lines like "hi" from many people are not spam.
        Guard other;
        for (int i = 0; i < 6; ++i)
            CHECK(!other.incoming(Event::message, "p" + std::to_string(i), "p@" + std::to_string(i), "hi", t0 + seconds(i)).drop);
    }
    {   // CTCP, nick-change and join/leave floods.
        Guard guard;
        Verdict v;
        {
            // Clones on many hosts: only so many requests are let through,
            // and replies to your own requests are not counted.
            Guard crowd;
            int answered = 0;
            for (int n = 0; n < 40; ++n)
                answered += !crowd.incoming(Event::ctcp, "k" + std::to_string(n), "k@host" + std::to_string(n), "VERSION",
                                            t0 + milliseconds(n * 100)).drop;
            CHECK(answered == Settings{}.ctcpTotal);
            CHECK(!crowd.incoming(Event::ctcpReply, "r", "r@reply", "PING 1", t0 + seconds(5)).drop);
            CHECK(!crowd.incoming(Event::ctcp, "later", "l@later", "VERSION", t0 + seconds(40)).drop);
        }
        for (int i = 0; i < 4; ++i) v = guard.incoming(Event::ctcp, "c", "c@ctcp", "VERSION", t0 + seconds(i));
        CHECK(v.drop && v.reason == "CTCP requests");
        for (int i = 0; i < 4; ++i) v = guard.incoming(Event::nick, "n" + std::to_string(i), "n@nick", "n" + std::to_string(i + 1), t0 + seconds(i));
        CHECK(v.drop && v.reason == "nick changes");
        for (int i = 0; i < 5; ++i) v = guard.incoming(i % 2 ? Event::part : Event::join, "j", "j@cycle", {}, t0 + seconds(i * 3));
        CHECK(v.drop && v.reason == "joining and leaving");
    }
    {   // A room flood holds back people who just joined, not regulars.
        Guard guard;
        guard.incoming(Event::join, "newbie", "n@new", {}, t0 + seconds(50));
        for (int i = 0; i < 31; ++i)
            guard.incoming(Event::message, "u" + std::to_string(i), "u@" + std::to_string(i), "msg " + std::to_string(i),
                           t0 + seconds(50) + milliseconds(i * 100));
        const auto now = t0 + seconds(54);
        CHECK(guard.roomFlooded(now));
        CHECK(guard.incoming(Event::message, "newbie", "n@new", "hello", now).drop);
        CHECK(!guard.incoming(Event::message, "regular", "r@old", "hello there", now).drop);
        CHECK(!guard.roomFlooded(now + seconds(30)));
    }
    {   // Turned off: no automatic ignores, but your own ignores still apply.
        Guard guard;
        guard.settings().enabled = false;
        Verdict v;
        for (int i = 0; i < 20; ++i) v = guard.incoming(Event::message, "f", "f@x", "same", t0 + milliseconds(i * 10));
        CHECK(!v.drop);
        guard.ignore("f", 0, "by you", t0);
        CHECK(guard.incoming(Event::message, "f", "f@x", "again", t0 + seconds(1)).drop);
    }
    {   // /ignore uses the host when the nick is known; /unignore removes it.
        Guard guard;
        guard.incoming(Event::message, "Carol", "c@carol.example", "hi", t0);
        auto out = command(guard, "ignore", "carol 5", t0);
        CHECK(out.size() == 1 && out[0].find("*!*@carol.example") != std::string::npos);
        CHECK(guard.ignored("Carol2", "x@carol.example", t0 + seconds(1)));
        CHECK(!guard.ignored("Carol2", "x@carol.example", t0 + std::chrono::minutes(6)));
        command(guard, "ignore", "dave", t0);
        CHECK(guard.ignored("dave", "", t0));
        out = command(guard, "unignore", "dave", t0);
        CHECK(!guard.ignored("dave", "", t0));
        CHECK(command(guard, "ignore", "", t0).size() == 1);
        command(guard, "flood", "off", t0);
        CHECK(!guard.settings().enabled);
        CHECK(command(guard, "flood", "", t0)[0].find("off") != std::string::npos);
        command(guard, "flood", "on", t0);
        CHECK(guard.settings().enabled);
        CHECK(isCommand("FLOOD") && isCommand("unignore") && !isCommand("sysinfo"));
    }
    {   // Outgoing pacing: a burst goes at once, then about a line every two seconds.
        Guard guard;
        auto now = t0;
        int immediate = 0;
        for (int i = 0; i < 10; ++i) {
            if (guard.sendDelay(40, now).count() == 0) { guard.sent(40, now); ++immediate; }
        }
        CHECK(immediate >= 4 && immediate <= 5);
        // The next line waits out the rest of the allowance, then each costs ~2 s.
        auto wait = guard.sendDelay(40, now);
        CHECK(wait > milliseconds(0) && wait <= milliseconds(2100));
        now += wait;
        CHECK(guard.sendDelay(40, now).count() == 0);
        guard.sent(40, now);
        wait = guard.sendDelay(40, now);
        CHECK(wait >= milliseconds(1900) && wait <= milliseconds(2200));
        guard.settings().pace = false;
        CHECK(guard.sendDelay(400, now).count() == 0);
    }

    // Settings saved as one line come back the same; bad values are clamped
    // or skipped, and a full burst returns after signing in.
    {
        Settings custom;
        custom.enabled = false;
        custom.pace = false;
        custom.lines = 12;
        custom.ignoreMinutes = 0;
        custom.ctcpSeconds = 30;
        const Settings back = load(save(custom));
        CHECK(!back.enabled && !back.pace && back.lines == 12 && back.ignoreMinutes == 0 && back.ctcpSeconds == 30);
        CHECK(back.bytes == Settings{}.bytes);
        const Settings odd = load("lines=1 bytes=99999999999 junk ctcps=-3 unknown=5 roomLines=40");
        CHECK(odd.lines == 2 && odd.bytes == Settings{}.bytes && odd.ctcps == Settings{}.ctcps && odd.roomLines == 40);
        CHECK(load("").enabled && load("").pace);
        Guard guard;
        const auto now = Clock::now();
        for (int i = 0; i < 6; ++i) guard.sent(100, now);
        CHECK(guard.sendDelay(100, now).count() > 0);
        guard.restartPacing();
        CHECK(guard.sendDelay(100, now).count() == 0);
    }

    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("flood guard: all checks passed\n");
    return failures ? 1 : 0;
}
