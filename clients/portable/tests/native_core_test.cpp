// SPDX-License-Identifier: MIT
// The shared core of the native GTK 4 and macOS interfaces: the IRC session
// against scripted server lines, and the off-screen comic engine.
#include "../comic_data.h"
#include "../native/comic_engine.h"
#include "../native/irc_session.h"
#include "../native/protected_bridge.h"
#include "../native/script_host.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(condition)                                                              \
    do {                                                                              \
        if (!(condition)) {                                                           \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                               \
        }                                                                             \
    } while (0)

using namespace comic_native;

// Scripts through the session the GTK and macOS windows share: a mIRC
// script answers in the room, hides a line, answers a CTCP, and runs the
// window's own commands.
static void scriptFlow() {
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / ("comic-native-scripts-" + std::to_string(std::random_device{}()));
    fs::create_directories(folder);
    {
        std::ofstream script(folder / "room.mrc", std::ios::binary);
        script << "on *:TEXT:!ping:#:{ msg # pong $nick $iif($nick isop #,op,user) }" << std::endl
               << "on ^*:TEXT:*secret*:#:{ haltdef }" << std::endl
               << "ctcp *:TIME:*:{ ctcpreply $nick TIME teatime | halt }" << std::endl
               << "alias stats { sysinfo cpu }" << std::endl;
    }
    std::string sent;
    std::vector<std::string> shown, status, ran;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool) { shown.push_back(nick + ": " + text); };
    events.status = [&](const std::string& text) { status.push_back(text); };
    ScriptHost host;
    host.toolkit = "test";
    host.show = [&](const std::string& line) { status.push_back(line); };
    host.run = [&](const std::string& line) { ran.push_back(line); return line.rfind("/sysinfo", 0) == 0; };
    comic_script::Manager scripts(host, folder.string());
    scripts.start();
    IrcSession::Options options{"irc.example", "Tester", "#room", false, false, {}};
    options.scripts = &scripts;
    IrcSession session(options, events);
    host.connectTo(&session, "irc.example");
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n:srv 005 Tester PREFIX=(ov)@+ :are supported\r\n"
                    ":Tester!u@h JOIN #room\r\n:srv 353 Tester = #room :@Bolo Tester\r\n:srv 366 Tester #room :End\r\n");
    sent.clear();
    session.receive(":Bolo!u@h PRIVMSG #room :!ping\r\n");
    scripts.tick();
    CHECK(sent == "PRIVMSG #room :pong Bolo op\r\n");
    // The reply comes after the line that caused it.
    CHECK(shown.size() >= 2 && shown[shown.size() - 2] == "Bolo: !ping" && shown.back() == "Tester: pong Bolo op");
    const size_t before = shown.size();
    session.receive(":Bolo!u@h PRIVMSG #room :a secret\r\n:Bolo!u@h PRIVMSG #room :out loud\r\n");
    CHECK(shown.size() == before + 1 && shown.back() == "Bolo: out loud");
    sent.clear();
    session.receive(":Bolo!u@h PRIVMSG Tester :\001TIME\001\r\n");
    scripts.tick();
    CHECK(sent == "NOTICE Bolo :\001TIME teatime\001\r\n");
    CHECK(scripts.input("/stats"));
    CHECK(!ran.empty() && ran.back() == "/sysinfo cpu");
    host.connectTo(nullptr, {});
    scripts.stop();
    std::error_code ignored;
    fs::remove_all(folder, ignored);
}

static void sessionFlow() {
    std::string sent, network, joined;
    std::vector<std::string> statuses, names, said;
    bool left = false;
    IrcSession::Events events;
    int writes = 0;
    events.send = [&](std::string_view bytes) { sent.append(bytes); ++writes; };
    events.status = [&](const std::string& text) { statuses.push_back(text); };
    events.network = [&](const std::string& name) { network = name; };
    events.joined = [&](const std::string& channel) { joined = channel; };
    events.names = [&](const std::vector<std::string>& list) { names = list; };
    events.userLeft = [&](const std::string& nick, const std::string&) { left = nick == "Bolo"; };
    events.message = [&](const std::string& nick, const std::string& text, bool action, bool self) {
        said.push_back(nick + (action ? " * " : ": ") + text + (self ? " (self)" : ""));
    };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    CHECK(writes == 1);  // CAP, NICK and USER together
    CHECK(sent.find("CAP LS 302\r\n") != std::string::npos);
    CHECK(sent.find("NICK Tester\r\n") != std::string::npos);
    CHECK(sent.find("USER Tester 0 * :Comic Chat: Reinked\r\n") != std::string::npos);
    CHECK(std::string(COMIC_CHAT_VERSION) == "3.0.2");
    {
        std::string idSent;
        IrcSession::Events idEvents;
        idEvents.send = [&](std::string_view bytes) { idSent.append(bytes); };
        IrcSession::Options idOpts{"irc.example", "Nick", "#room", false, false, {}};
        idOpts.ident = "my ident:\r\n";
        idOpts.realName = "  Ada Lovelace\r\n ";
        IrcSession idSession(idOpts, idEvents);
        idSession.connected();
        CHECK(idSent.find("USER myident 0 * :Ada Lovelace\r\n") != std::string::npos);
    }
    sent.clear();
    // Split across reads on purpose.
    session.receive(":srv CAP * LS :multi-prefix server-time\r\n:srv 433 * Tester :Nickname in use\r\n:srv 00");
    CHECK(sent.find("CAP REQ") != std::string::npos);
    CHECK(sent.find("NICK Tester_\r\n") != std::string::npos);
    writes = 0;
    session.receive("1 Tester_ :Welcome\r\n:srv 005 Tester_ NETWORK=TestNet CHANTYPES=# :are supported\r\nPING :abc\r\n");
    CHECK(writes == 1);  // the JOIN and the PONG leave in one write
    CHECK(session.registered());
    CHECK(network == "TestNet");
    CHECK(sent.find("JOIN #room\r\n") != std::string::npos);
    CHECK(sent.find("PONG :abc\r\n") != std::string::npos);
    session.receive(":Tester_!u@h JOIN #room\r\n:srv 353 Tester_ = #room :@Bolo +Lynnea Tester_\r\n:srv 366 Tester_ #room :End\r\n");
    CHECK(joined == "#room");
    CHECK((names == std::vector<std::string>{"Bolo", "Lynnea", "Tester_"}));
    session.receive(":Bolo!u@h PRIVMSG #room :(#G1E2) Hello there\r\n:Bolo!u@h PRIVMSG #room :\001ACTION waves\001\r\n");
    CHECK(said.size() == 2 && said[0] == "Bolo: (#G1E2) Hello there" && said[1] == "Bolo * waves");
    // /sysinfo client numbers.
    const auto stats = session.stats();
    CHECK(stats.network == "TestNet" && stats.security == "not encrypted" && stats.rooms == 1);
    CHECK(stats.connectedSeconds >= 0 && stats.linesIn >= 9 && stats.linesOut >= 5);
    CHECK(stats.bytesIn > 200 && stats.bytesOut > 40);
    sent.clear();
    writes = 0;
    session.say("Hi all", SpeechMode::say, "(#G0E1) ", "# Appears as Lynnea");
    CHECK(writes == 1);
    CHECK(sent == "PRIVMSG #room :# Appears as Lynnea\r\nPRIVMSG #room :(#G0E1) Hi all\r\n");
    session.receive(":Bolo!u@h QUIT :bye\r\n");
    CHECK(left);
    sent.clear();
    session.quit();
    CHECK(sent == "QUIT :Comic Chat: Reinked\r\n");
    CHECK(defaultServers().size() == 2 && defaultServers()[1].host == "irc.koach.com" && defaultServers()[1].insecure);
}

// Account sign-in sends a password only over TLS whose certificate was
// verified: without TLS, or with an unchecked certificate, it stops first.
static void accountFlow() {
    for (const bool tls : {false, true}) {
        std::string sent, closed;
        IrcSession::Events events;
        events.send = [&](std::string_view bytes) { sent.append(bytes); };
        events.closed = [&](const std::string& reason) { closed = reason; };
        IrcSession::Options options{"irc.example", "Tester", "#room", tls, tls, {}};
        options.account = "tester";
        options.password = "hunter2-secret";
        IrcSession session(options, events);
        session.connected();
        CHECK(!closed.empty());
        CHECK(sent.find("hunter2") == std::string::npos && sent.find("AUTHENTICATE") == std::string::npos);
        CHECK(sent.find("CAP") == std::string::npos);
    }
}

// A connection made again joins every room it was in, in one write.
static void rejoinFlow() {
    std::string sent;
    int writes = 0;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); ++writes; };
    IrcSession::Options options{"irc.example", "Tester", "#room", false, false, {}};
    options.multipleRooms = true;
    options.rooms = {"#a", "#ROOM", "#b"};
    IrcSession session(options, events);
    session.connected();
    CHECK(!session.wasReady());
    sent.clear();
    writes = 0;
    session.receive(":srv 001 Tester :Welcome\r\n");
    CHECK(sent == "JOIN #room\r\nJOIN #a\r\nJOIN #b\r\n");
    CHECK(writes == 1 && session.wasReady());
    // A plain server has no room policy: speaking needs only a room.
    CHECK(!session.onyx() && !session.canSpeak() && !session.canCall());
    session.receive(":Tester!u@h JOIN #room\r\n");
    CHECK(session.canSpeak() && !session.canCall() && session.speechBlocked().empty());
    // No history without draft/chathistory.
    CHECK(!session.historyAvailable() && !session.requestHistory());
    CHECK(!session.waitingForSecondFactor() && !session.submitSecondFactor("123456"));
}

// Typing notices, and no read markers without an account.
static void typingFlow() {
    std::string sent;
    std::vector<std::string> typing;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.typing = [&](const std::string& nick, bool active) {
        typing.push_back(nick + (active ? " on" : " off"));
    };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    CHECK(!session.sendTyping(true));  // not in a room yet
    session.receive(":srv CAP * LS :message-tags server-time\r\n");
    session.receive(":srv CAP * ACK :message-tags server-time\r\n:srv 001 Tester :Welcome\r\n:Tester!u@h JOIN #room\r\n");
    sent.clear();
    CHECK(session.sendTyping(true));
    session.tick();
    CHECK(sent.find("@+typing=active TAGMSG #room\r\n") != std::string::npos);
    session.receive("@+typing=active :Ann!a@h TAGMSG #room\r\n");
    session.receive("@+typing=active :Tester!u@h TAGMSG #room\r\n");  // your own: not shown
    session.receive("@+typing=active :Ann!a@h TAGMSG #elsewhere\r\n");  // not a room you are in
    session.receive("@time=2026-01-02T03:04:05.000Z :Ann!a@h PRIVMSG #room :hello\r\n");
    CHECK(typing == (std::vector<std::string>{"Ann on", "Ann off"}));
    CHECK(!session.canMarkRead() && !session.markRead());
}

// Replies, reactions, edits and your own messages echoed with their msgid.
static void messageActionsFlow() {
    std::string sent;
    std::vector<std::string> seen;
    IrcSession* self = nullptr;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool mine) {
        seen.push_back("msg " + nick + " " + text + (mine ? " mine" : "") + " id=" + self->messageId() + " re=" + self->replyTo());
    };
    events.edited = [&](const std::string& nick, const std::string& id, const std::string& text) {
        seen.push_back("edit " + nick + " " + id + " " + text);
    };
    events.reaction = [&](const std::string& nick, const std::string& id, const std::string& emoji, bool add) {
        seen.push_back("react " + nick + " " + id + " " + emoji + (add ? " add" : " remove"));
    };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    self = &session;
    session.connected();
    session.receive(":srv CAP * LS :message-tags echo-message draft/message-editing\r\n");
    CHECK(sent.find("echo-message") != std::string::npos);
    session.receive(":srv CAP * ACK :draft/message-editing echo-message message-tags\r\n:srv 001 Tester :Welcome\r\n"
                    ":Tester!u@h JOIN #room\r\n");
    sent.clear();
    session.say("hi", SpeechMode::say);
    session.tick();
    CHECK(sent.find("PRIVMSG #room :hi\r\n") != std::string::npos);
    CHECK(seen.empty());  // the echo shows it, with its msgid
    session.receive("@msgid=m1 :Tester!u@h PRIVMSG #room :hi\r\n");
    session.receive("@msgid=m2;+draft/reply=m1 :Ann!a@h PRIVMSG #room :yo\r\n");
    CHECK(seen.size() == 2 && seen[0] == "msg Tester hi mine id=m1 re=" && seen[1] == "msg Ann yo id=m2 re=m1");
    sent.clear();
    CHECK(session.reply("m2", "sure"));
    CHECK(session.react("m2", "\xF0\x9F\x91\x8D", true));
    CHECK(!session.react("m2", "a b", true) && !session.reply("bad;id", "x") && !session.react("", "x", true));
    CHECK(session.editMessage("m1", "hello"));
    CHECK(!session.canRemove() && !session.removeMessage("m1"));  // not signed in
    session.tick();
    CHECK(sent.find("@+draft/reply=m2 PRIVMSG #room :sure\r\n") != std::string::npos);
    CHECK(sent.find("@+draft/react=\xF0\x9F\x91\x8D;+draft/reply=m2 TAGMSG #room\r\n") != std::string::npos);
    CHECK(sent.find("EDIT #room m1 :hello\r\n") != std::string::npos);
    seen.clear();
    session.receive("@+draft/edit=m1;msgid=m1 :Tester!u@h PRIVMSG #room :hello\r\n");
    session.receive("@+draft/react=x;+draft/reply=m1 :Ann!a@h TAGMSG #room\r\n");
    session.receive("@+draft/unreact=x;+draft/reply=bad\\sid :Ann!a@h TAGMSG #room\r\n");  // not a usable id
    CHECK(seen.size() == 2 && seen[0] == "edit Tester m1 hello" && seen[1] == "react Ann m1 x add");

    // Fingerprints, and SASL EXTERNAL needs TLS and a certificate.
    const std::string digest = parseFingerprint("00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
                                                 "00112233445566778899aabbccddeeff");
    CHECK(digest.size() == 32 && hexFingerprint(digest).rfind("00:11:22", 0) == 0);
    CHECK(parseFingerprint("1234").empty() && parseFingerprint(std::string(64, 'g')).empty());
    std::string reason;
    IrcSession::Events closing;
    closing.send = [](std::string_view) {};
    closing.closed = [&](const std::string& why) { reason = why; };
    IrcSession::Options external{"irc.example", "Tester", "#room", false, false, {}};
    external.mechanism = "EXTERNAL";
    IrcSession certificateOnly(external, closing);
    certificateOnly.connected();
    CHECK(reason.find("client certificate") != std::string::npos);
}

// Several rooms on one connection, as the GTK window has them: each event
// names its room, focus picks where you speak, and a quit reaches them all.
static void multipleRoomsFlow() {
    std::string sent;
    std::vector<std::string> joined, left, said, quits;
    std::string topicRoom, namesRoom;
    IrcSession* live = nullptr;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.joined = [&](const std::string& room) { joined.push_back(room); };
    events.left = [&](const std::string& room) { left.push_back(room); };
    events.names = [&](const std::vector<std::string>&) { namesRoom = live->eventRoom(); };
    events.topic = [&](const std::string&, const std::string&) { topicRoom = live->eventRoom(); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool) {
        said.push_back(live->eventRoom() + " " + nick + ": " + text);
    };
    events.userLeft = [&](const std::string& nick, const std::string&) { quits.push_back(live->eventRoom() + " " + nick); };
    IrcSession::Options options{"irc.example", "Tester", "#room", false, false, {}};
    options.multipleRooms = true;
    IrcSession session(options, events);
    live = &session;
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n:srv 005 Tester CHANTYPES=# :are supported\r\n");
    session.receive(":Tester!u@h JOIN #room\r\n:srv 353 Tester = #room :Tester Bolo\r\n:srv 366 Tester #room :End\r\n");
    CHECK(namesRoom == "#room");
    sent.clear();
    session.join("#second");
    CHECK(sent == "JOIN #second\r\n");  // the first room is kept
    session.receive(":Tester!u@h JOIN #second\r\n:srv 353 Tester = #second :Tester @Bolo Lynnea\r\n"
                    ":srv 366 Tester #second :End\r\n:srv 332 Tester #second :Second topic\r\n");
    CHECK((joined == std::vector<std::string>{"#room", "#second"}) && left.empty());
    CHECK(namesRoom == "#second" && topicRoom == "#second");
    CHECK(session.channel() == "#second" && session.rooms().size() == 2);
    CHECK(session.members("#room").size() == 2 && session.members("#second").size() == 3);
    session.receive(":Bolo!u@h PRIVMSG #room :Behind\r\n:Lynnea!u@h PRIVMSG #second :In front\r\n");
    CHECK(said.size() == 2 && said[0] == "#room Bolo: Behind" && said[1] == "#second Lynnea: In front");
    // Speaking goes to the room in focus.
    sent.clear();
    session.say("Hi", SpeechMode::say);
    CHECK(sent.find("PRIVMSG #second :") != std::string::npos);
    CHECK(session.focus("#ROOM") && session.channel() == "#room");
    sent.clear();
    session.say("Back", SpeechMode::say);
    CHECK(sent.find("PRIVMSG #room :") != std::string::npos && sent.find("#second") == std::string::npos);
    // Joining a room you are in only focuses it.
    sent.clear();
    session.join("#second");
    CHECK(sent.empty() && session.channel() == "#second");
    // A quit leaves every room the person was in.
    session.receive(":Bolo!u@h QUIT :bye\r\n");
    CHECK(quits.size() == 2 && session.members("#room").size() == 1 && session.members("#second").size() == 2);
    // Leaving one room keeps the other.
    session.part("#room");
    CHECK(sent.find("PART #room\r\n") != std::string::npos);
    session.receive(":Tester!u@h PART #room\r\n");
    CHECK((left == std::vector<std::string>{"#room"}) && session.rooms().size() == 1);
    CHECK(session.stats().rooms == 1);
    session.disconnected("gone");
    CHECK((left == std::vector<std::string>{"#room", "#second"}));
    live = nullptr;
}

// What UnrealIRCd, Solanum and InspIRCd send that the classic flow above
// does not: a held nickname, 005 syntax, STATUSMSG, invitations and modes.
static void serverFamilyFlow() {
    std::string sent;
    std::vector<std::string> statuses, names, said;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.status = [&](const std::string& text) { statuses.push_back(text); };
    events.names = [&](const std::vector<std::string>& list) { names = list; };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool) { said.push_back(nick + ": " + text); };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    CHECK(sent.find("CAP LS 302\r\n") != std::string::npos);
    sent.clear();
    // Solanum holds a nickname after a collision (437); a long one is erroneous (432).
    session.receive(":srv 437 * Tester :Nick/channel is temporarily unavailable\r\n");
    CHECK(sent == "NICK Tester_\r\n");
    session.receive(":srv 432 * Tester_ :Erroneous Nickname\r\n");
    CHECK(sent.find("NICK ComicUser\r\n") != std::string::npos);
    session.receive(":srv 001 ComicUser :Welcome\r\n"
                    ":srv 005 ComicUser PREFIX=(ov)@+ CHANTYPES=&# STATUSMSG=@+ CASEMAPPING=rfc1459 :are supported\r\n");
    CHECK(session.registered() && session.nick() == "ComicUser");
    session.receive(":comicuser!u@h JOIN #room\r\n:srv 353 ComicUser = #room :@Bolo!b@h +Lynnea!l@h ComicUser!u@h\r\n"
                    ":srv 366 ComicUser #room :End\r\n");
    CHECK(session.channel() == "#room");
    CHECK((names == std::vector<std::string>{"Bolo", "Lynnea", "ComicUser"}));
    session.receive(":Bolo!b@h PRIVMSG @#ROOM :ops only\r\n");
    CHECK(said.size() == 1 && said[0] == "Bolo: ops only");
    statuses.clear();
    session.receive(":Bolo!b@h MODE #room +b $a:troll\r\n:Bolo!b@h INVITE ComicUser #secret\r\n"
                    ":srv 477 ComicUser #reg :Cannot join channel (+r) - you need to be logged into your NickServ account\r\n");
    CHECK(statuses.size() == 3 && statuses[0] == "Bolo sets mode +b $a:troll on #room");
    CHECK(statuses[1] == "Bolo invites you to #secret" && statuses[2].find("#reg Cannot join channel (+r)") == 0);
    // After registration a refused nick change is only reported.
    sent.clear();
    session.receive(":srv 433 ComicUser Bolo :Nickname is already in use\r\n");
    CHECK(sent.empty());
}

// Flood protection in the session: a flooder is ignored and announced once,
// others still get through, and a long paste is paced.
static void floodFlow() {
    std::string sent;
    std::vector<std::string> statuses, said;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.status = [&](const std::string& text) { statuses.push_back(text); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool self) {
        if (!self) said.push_back(nick + ": " + text);
    };
    comic_flood::Guard guard;
    IrcSession::Options options{"irc.example", "Tester", "#room", false, false, {}};
    options.flood = &guard;
    IrcSession session(options, events);
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n:Tester!u@h JOIN #room\r\n");
    // CTCP VERSION is answered with this release's name.
    sent.clear();
    session.receive(":Asker!a@ask.example PRIVMSG Tester :\001VERSION\001\r\n");
    CHECK(sent.find("NOTICE Asker :\001VERSION " COMIC_CHAT_VERSION_REPLY "\001") != std::string::npos);
    CHECK(sent.find("Merry Christmas!") != std::string::npos);
    std::string burst;
    for (int i = 0; i < 12; ++i) burst += ":Spam!s@bad.example PRIVMSG #room :flood " + std::to_string(i) + "\r\n";
    session.receive(burst + ":Bolo!b@good.example PRIVMSG #room :still here\r\n");
    int fromSpam = 0;
    for (const auto& line : said) fromSpam += line.rfind("Spam:", 0) == 0;
    CHECK(fromSpam == guard.settings().lines);
    CHECK(said.back() == "Bolo: still here");
    int notices = 0;
    for (const auto& line : statuses) notices += line.find("ignoring *!*@bad.example") != std::string::npos;
    CHECK(notices == 1);
    // A CTCP flood is never answered and gets the sender ignored.
    session.receive(":Ctcp!c@ctcp.example PRIVMSG Tester :\001VERSION\001\r\n:Ctcp!c@ctcp.example PRIVMSG Tester :\001VERSION\001\r\n"
                    ":Ctcp!c@ctcp.example PRIVMSG Tester :\001PING 1\001\r\n:Ctcp!c@ctcp.example PRIVMSG Tester :\001TIME\001\r\n");
    CHECK(guard.ignored("Ctcp", "c@ctcp.example"));
    // Pasting ten lines sends the first few at once and holds the rest.
    sent.clear();
    for (int i = 0; i < 10; ++i) session.say("line " + std::to_string(i), SpeechMode::say);
    CHECK(session.queued() >= 4);
    CHECK(sent.find("line 0") != std::string::npos && sent.find("line 9") == std::string::npos);
}

static void engineFlow(const char* argv0) {
    ComicEngine engine(argv0);
    CHECK(engine.artReady());
    if (!engine.artReady()) return;
    engine.setViewport(640, 480, 1);
    engine.beginChannel("Tester");
    engine.join("Bolo");
    engine.join("Lynnea");
    engine.addMessage("Bolo", "Has anyone seen the lighthouse?");
    engine.addMessage("Lynnea", "Past the cliffs!");
    engine.addAction("Bolo", "waves");
    const auto members = engine.members();
    CHECK(members.size() >= 3);
    const Image page = engine.renderPage();
    CHECK(page.width == 640 && page.height >= 480);
    size_t inked = 0;
    for (auto pixel : page.pixels) inked += (pixel & 0x00ffffff) != 0x00ffffff;
    CHECK(inked > page.pixels.size() / 10);
    const Image icon = engine.memberIcon("Bolo", 40, 2);
    CHECK(icon.width == 80 && icon.height == 80);
    // Heads come from the remastered (colour) art, not the gray 1996 icons.
    size_t coloured = 0;
    for (auto pixel : icon.pixels) {
        const int r = (pixel >> 16) & 0xff, g = (pixel >> 8) & 0xff, b = pixel & 0xff;
        coloured += (pixel >> 24) > 200 && (std::abs(r - g) > 12 || std::abs(g - b) > 12);
    }
    CHECK(coloured > 200);
    if (const char* dir = std::getenv("COMIC_TEST_SHOT_DIR")) {
        if (FILE* out = std::fopen((std::string(dir) + "/bolo-icon.raw").c_str(), "wb")) {
            std::fwrite(icon.pixels.data(), 4, icon.pixels.size(), out);
            std::fclose(out);
        }
    }
    const Image glyph = engine.icon("glyphs/happy", 24, 1);
    CHECK(glyph.width == 24 && !glyph.empty());
    const Image app = engine.appIcon(64);
    CHECK(!app.empty());
    const Image body = engine.character({}, 2, 120, 200, 1);
    size_t opaque = 0;
    for (auto pixel : body.pixels) opaque += (pixel >> 24) != 0;
    CHECK(opaque > 1000);
    const auto backdrops = engine.backdrops();
    const std::string chosenBackdrop = backdrops.empty() ? std::string() : backdrops.front();
    const Image preview = engine.scenePreview({}, chosenBackdrop, 2, 220, 120, 1);
    CHECK(preview.width == 220 && preview.height == 120 && !preview.empty());
    size_t previewOpaque = 0;
    for (auto pixel : preview.pixels) previewOpaque += (pixel >> 24) != 0;
    CHECK(previewOpaque == preview.pixels.size());
    std::string announcement;
    const std::string annotation = engine.annotate(2, 0, announcement);
    CHECK(annotation.rfind("(#", 0) == 0);
    CHECK(announcement.rfind("# Appears as ", 0) == 0);
    std::string again;
    engine.annotate(2, 1, again);
    CHECK(again.empty());
    CHECK(engine.plainText("(#G1E2) Hi \0034there\003") == "Hi there");
    for (int style = 0; style < 4; ++style) {
        engine.setBubbleStyle(style);
        CHECK(!engine.renderPage().empty());
    }
}

// The original's comic data (protsupp.cpp): "# Appears as" to the room on
// joining, privately to each new Comic Chat user, and the answers to
// "# GetCharInfo" and "# GetInfo".
static void comicDataFlow() {
    std::string sent;
    std::vector<std::string> said;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool self) {
        said.push_back(nick + ": " + text + (self ? " (self)" : ""));
    };
    events.announce = [] { return std::string("# Appears as Tiki"); };
    events.character = [] { return std::string("Tiki"); };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n");
    sent.clear();
    session.receive(":Tester!u@h JOIN #room\r\n");
    CHECK(sent == "PRIVMSG #room :# Appears as Tiki\r\n");
    CHECK(!said.empty() && said.back() == "Tester: # Appears as Tiki (self)");
    sent.clear();
    // A new Comic Chat user in the room hears our character privately, once.
    session.receive(":Bolo!u@h PRIVMSG #room :# Appears as Bolo\r\n:Bolo!u@h PRIVMSG #room :# Appears as Bolo\r\n");
    CHECK(sent == "PRIVMSG Bolo :# Appears as Tiki\r\n");
    CHECK(said.back() == "Bolo: # Appears as Bolo");
    sent.clear();
    const auto shown = said.size();
    session.receive(":Anna!u@h PRIVMSG Tester :# GetCharInfo\r\n:Anna!u@h PRIVMSG Tester :# GetInfo\r\n"
                    ":Anna!u@h PRIVMSG Tester :# HeresInfo: hello\r\n");
    CHECK(sent == "PRIVMSG Anna :# Appears as Tiki\r\n"
                  "PRIVMSG Anna :# HeresInfo: This person is too lazy to create a profile entry.\r\n");
    CHECK(said.size() == shown);  // none of that is a private message to show
    // A private announcement places that user's character in the room, and
    // marks them known, so their later room announcement gets no reply.
    session.receive(":Lynnea!u@h PRIVMSG Tester :# Appears as Lynnea\r\n");
    CHECK(said.size() == shown + 1 && said.back() == "Lynnea: # Appears as Lynnea");
    sent.clear();
    session.receive(":Lynnea!u@h PRIVMSG #room :# Appears as Lynnea\r\n");
    CHECK(sent.empty());
    // Changing character tells the room again.
    session.announceCharacter();
    CHECK(sent == "PRIVMSG #room :# Appears as Tiki\r\n");
}

// The original's backdrop and profile messages (protsupp.cpp).
static void backdropProfileFlow() {
    using namespace comic_data;
    CHECK(backdrop_of("# BDrop2: Field.BGB,http://example.com/field.bgb") == "field");
    CHECK(backdrop_of("# BDrop:  space") == "space");
    CHECK(backdrop_of("# BDrop2: ../../evil,") == "evil" && backdrop_of("# BDrop2: bad name,") == "");
    CHECK(!backdrop_of("hello") && !is_backdrop("# Appears as Tiki"));
    CHECK(backdrop_of_property("pastoral.bgb,") == "pastoral");
    CHECK((backdrop_messages("room") == std::vector<std::string>{"# BDrop2: room.bgb,", "# BDrop:  room"}));
    CHECK(profile_reply("") == "# HeresInfo: This person is too lazy to create a profile entry.");
    CHECK(profile_reply("  Likes\r\ncomics  ") == "# HeresInfo: Likes comics");
    CHECK(clean_profile(std::string(500, 'x')).size() == max_profile);
    CHECK(clean_profile(std::string(399, 'x') + "\xC3\xA9").size() == 399);  // never half a character
    CHECK(profile_of("# HeresInfo: hi there") == "hi there" && !profile_of("# GetInfo"));
    CHECK(clean_profile("   ") == default_profile && clean_profile(" a  b ") == "a  b");
    CHECK(backdrop_title("field") == "Field" && backdrop_title("my_den") == "My den" && backdrop_title("") == "");
    {
        // Each backdrop arrives twice (BDrop2, then BDrop); one counts.
        BackdropPairs pairs;
        CHECK(pairs.fresh("op", "# BDrop2: field.bgb,", "field") && !pairs.fresh("op", "# BDrop:  field", "field"));
        CHECK(pairs.fresh("op", "# BDrop:  field", "field"));                 // an older client's, alone
        CHECK(pairs.fresh("op", "# BDrop2: den.bgb,", "den") && pairs.fresh("other", "# BDrop:  den", "den"));
        CHECK(pairs.fresh("op", "# BDrop2: den.bgb,", "den") && pairs.fresh("op", "# BDrop2: den.bgb,", "den"));
    }

    std::string sent;
    std::vector<std::string> backdrops, profiles;
    std::vector<bool> operatorChanges;
    std::string myProfile = "I draw the comics";
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.backdrop = [&](const std::string& who, const std::string& name) { backdrops.push_back(who + ">" + name); };
    events.profile = [&] { return myProfile; };
    events.profileArrived = [&](const std::string& nick, const std::string& text) { profiles.push_back(nick + ": " + text); };
    events.operatorChanged = [&](bool now) { operatorChanges.push_back(now); };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n:Tester!u@h JOIN #room\r\n:srv 353 Tester = #room :@Op Plain Tester\r\n:srv 366 Tester #room :End\r\n");
    // Only an operator sets the room's backdrop; the lines are never shown.
    session.receive(":Plain!u@h PRIVMSG #room :# BDrop2: space.bgb,\r\n:Op!u@h PRIVMSG #room :# BDrop2: field.bgb,\r\n"
                    ":Op!u@h PRIVMSG #room :# BDrop:  field\r\n");
    CHECK((backdrops == std::vector<std::string>{"Op>field"}));  // one change, not one per copy
    session.receive(":Op!u@h PROP #room bk :clouds.bgb,\r\n:srv 818 Tester #room bk :yellow,\r\n");
    CHECK(backdrops.size() == 3 && backdrops[1] == ">clouds" && backdrops[2] == ">yellow");
    // Sending needs operator status too.
    sent.clear();
    CHECK(!session.syncBackdrop("room") && sent.empty());
    CHECK(operatorChanges.empty());
    session.receive(":Op!u@h MODE #room +o Tester\r\n");
    CHECK((operatorChanges == std::vector<bool>{true}));
    CHECK(session.isOperator() && session.syncBackdrop("Room"));
    CHECK(sent == "PRIVMSG #room :# BDrop2: room.bgb,\r\nPRIVMSG #room :# BDrop:  room\r\n");
    // Your own, echoed back, is not news.
    session.receive(":Tester!u@h PRIVMSG #room :# BDrop2: room.bgb,\r\n:Tester!u@h PRIVMSG #room :# BDrop:  room\r\n");
    CHECK(backdrops.size() == 3);
    // Profiles: ours on request; theirs only when asked for.
    sent.clear();
    session.receive(":Plain!u@h PRIVMSG Tester :# GetInfo\r\n");
    CHECK(sent == "PRIVMSG Plain :# HeresInfo: I draw the comics\r\n");
    session.receive(":Plain!u@h PRIVMSG Tester :# HeresInfo: unasked\r\n");
    CHECK(profiles.empty());
    sent.clear();
    CHECK(session.requestProfile("Plain"));
    CHECK(sent == "PRIVMSG Plain :# GetInfo\r\n");
    session.receive(":Plain!u@h PRIVMSG Tester :# HeresInfo: Likes long walks\r\n:Plain!u@h PRIVMSG Tester :# HeresInfo: again\r\n");
    CHECK((profiles == std::vector<std::string>{"Plain: Likes long walks"}));
    // Your own needs no round trip; a member is asked at most four times at once.
    sent.clear();
    CHECK(session.requestProfile("tester") && sent.empty() && profiles.back() == "Tester: I draw the comics");
    for (int i = 0; i < 4; ++i) CHECK(session.requestProfile("Plain"));
    CHECK(!session.requestProfile("Plain") && !session.requestProfile("bad nick"));
    // A new connection starts over: no operator status, no requests waiting.
    session.disconnected("bye");
    CHECK(!session.isOperator() && (operatorChanges == std::vector<bool>{true, false}));
}

// Room tools the GTK window uses: room list, topic, modes, member actions,
// private messages, away and MONITOR.
static void roomToolsFlow() {
    std::string sent, topic, modes;
    std::vector<std::string> rooms, privates, watched;
    bool listed = false, away = false;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.topic = [&](const std::string& setter, const std::string& text) { topic = setter + "|" + text; };
    events.listBegin = [&] { rooms.clear(); };
    events.listEntry = [&](const std::string& room, int people, const std::string& about) {
        rooms.push_back(room + " " + std::to_string(people) + " " + about);
    };
    events.listEnd = [&] { listed = true; };
    events.roomModes = [&](const std::string& room, const std::string& set, const std::vector<std::string>& arguments) {
        modes = room + " " + set;
        for (const auto& argument : arguments) modes += " " + argument;
    };
    events.privateMessage = [&](const std::string& from, const std::string& text, bool action) {
        privates.push_back(from + (action ? " * " : ": ") + text);
    };
    events.away = [&](bool now) { away = now; };
    events.watched = [&](const std::string& nick, bool online) { watched.push_back(nick + (online ? "+" : "-")); };
    IrcSession::Options options{"irc.example", "Tester", "#room", false, false, {}};
    options.watch = {"Friend", "Pal"};
    IrcSession session(options, events);
    session.receive(":srv 001 Tester :Welcome\r\n:srv 005 Tester MONITOR=100 :are supported\r\n");
    session.tick();
    CHECK(session.monitorSupported());
    CHECK(sent.find("MONITOR + Friend,Pal\r\n") != std::string::npos);
    session.receive(":Tester!u@h JOIN #room\r\n:srv 353 Tester = #room :@Tester Bolo\r\n:srv 366 Tester #room :End\r\n"
                    ":srv 332 Tester #room :Welcome all\r\n");
    CHECK(topic == "|Welcome all");
    session.receive(":Bolo!b@h TOPIC #room :New one\r\n");
    CHECK(topic == "Bolo|New one");
    session.listRooms();
    session.requestModes();
    session.tick();
    CHECK(sent.find("LIST\r\n") != std::string::npos && sent.find("MODE #room\r\n") != std::string::npos);
    session.receive(":srv 321 Tester Channel :Users Name\r\n:srv 322 Tester #fun 12 :Fun room\r\n:srv 323 Tester :End\r\n"
                    ":srv 324 Tester #room +ntk secret\r\n");
    CHECK(listed && rooms == std::vector<std::string>{"#fun 12 Fun room"});
    CHECK(modes == "#room +ntk secret");
    CHECK(session.setModes("-t+l 10") && session.setTopic("Hi"));
    CHECK(session.memberMode("Bolo", "+o") && !session.memberMode("Bolo", "+q"));
    CHECK(session.kick("Bolo", "bye") && session.ban("Bolo"));
    session.whois("Bolo");
    session.invite("Pal");
    session.sendPrivate("Pal", "psst");
    session.setAway("lunch");
    session.watch({"Extra"}, false);
    session.tick();
    for (const char* line : {"MODE #room -t+l 10\r\n", "TOPIC #room :Hi\r\n", "MODE #room +o Bolo\r\n",
                             "KICK #room Bolo :bye\r\n", "MODE #room +b Bolo!*@*\r\n", "KICK #room Bolo\r\n",
                             "WHOIS Bolo Bolo\r\n", "INVITE Pal #room\r\n", "PRIVMSG Pal :psst\r\n",
                             "AWAY :lunch\r\n", "MONITOR - Extra\r\n"})
        CHECK(sent.find(line) != std::string::npos);
    session.receive(":Pal!p@h PRIVMSG Tester :hello you\r\n:Pal!p@h PRIVMSG Tester :\001ACTION waves\001\r\n"
                    ":srv 306 Tester :You have been marked as being away\r\n"
                    ":srv 730 Tester :Friend!f@h,Pal!p@h\r\n:srv 731 Tester :Friend\r\n");
    CHECK((privates == std::vector<std::string>{"Pal: hello you", "Pal * waves"}));
    CHECK(away);
    CHECK((watched == std::vector<std::string>{"Friend+", "Pal+", "Friend-"}));
    // Not an operator: nothing is sent.
    session.receive(":Bolo!b@h MODE #room -o Tester\r\n");
    sent.clear();
    CHECK(!session.kick("Bolo") && !session.setModes("+m") && !session.memberMode("Bolo", "+v"));
    session.tick();
    CHECK(sent.empty());
}

// Protected rooms: the session keeps sealed text off screen and group lines
// to verified connections; the bridge mirrors the Qt forms.
static void protectedFlow(const char* argv0) {
    std::string sent;
    std::vector<std::string> seen;
    IrcSession::Events events;
    events.send = [&](std::string_view bytes) { sent.append(bytes); };
    events.message = [&](const std::string& nick, const std::string& text, bool, bool) { seen.push_back(nick + ": " + text); };
    IrcSession session({"irc.example", "Tester", "#room", false, false, {}}, events);
    session.connected();
    session.receive(":srv 001 Tester :Welcome\r\n:Tester!u@h JOIN #room\r\n");
    session.receive("@+onyx/e2ee=mls :Ann!a@h PRIVMSG #room :ONYXROOM1 c2VjcmV0\r\n");
    CHECK(seen.size() == 1 && seen[0] == "Ann: [Encrypted room message]");
    CHECK(!session.groupVerified() && !session.groupRequired() && !session.requestGroupFeatures());
    CHECK(!session.sendOnyxCommand("E2EEKEY LIST ann") && !session.sendSealed("@+onyx/e2ee=mls PRIVMSG #room :ONYXROOM1 x"));

    ComicEngine engine(argv0);  // Qt, for the off-screen forms
    using Bridge = ProtectedBridge;
    std::vector<std::string> commands, asked;
    bool verified = true;
    Bridge::Host host;
    host.verified = [&](Bridge::Scope& scope) {
        scope = {"irc.example", 6697, "srv.example", "tester", "Tester"};
        return verified;
    };
    host.capable = [] { return false; };
    host.required = [] { return false; };
    host.channel = [] { return std::string("#room"); };
    host.command = [&](const std::string& line) { commands.push_back(line); return true; };
    host.confirm = [&](const std::string& title, const std::string&, std::function<void()>) { asked.push_back(title); };
    const std::string backups = (std::filesystem::temp_directory_path() / "comic-chat-native-test-backups").string();
    Bridge bridge(host, backups);
    auto field = [&](Bridge::Form form, const std::string& key) {
        for (const auto& f : bridge.fields(form))
            if (f.key == key) return f;
        return Bridge::Field{};
    };
    CHECK(bridge.present(Bridge::Form::room));
    const auto room = bridge.fields(Bridge::Form::room);
    CHECK(room.size() > 15);
    CHECK(field(Bridge::Form::room, "groupNetwork").kind == Bridge::Kind::text);
    CHECK(field(Bridge::Form::room, "groupNetwork").label == "Group network ID");
    CHECK(field(Bridge::Form::room, "groupBackupPass").kind == Bridge::Kind::secret);
    CHECK(field(Bridge::Form::room, "groupAuthority").kind == Bridge::Kind::choice);
    CHECK(field(Bridge::Form::room, "groupActivate").kind == Bridge::Kind::button);
    CHECK(field(Bridge::Form::room, "groupStatus").kind == Bridge::Kind::note);
    CHECK(field(Bridge::Form::room, Bridge::browseKey).kind == Bridge::Kind::button);
    std::string epoch = "abc";
    CHECK(!bridge.setText(Bridge::Form::room, "groupEpoch", epoch) && epoch.empty());
    epoch = "12";
    CHECK(bridge.setText(Bridge::Form::room, "groupEpoch", epoch));
    CHECK(field(Bridge::Form::room, "groupEpoch").text == "12");
    std::string secret = "correct horse battery";
    CHECK(bridge.setText(Bridge::Form::room, "groupBackupPass", secret) && secret.empty());
    CHECK(field(Bridge::Form::room, "groupBackupPass").text.empty());  // never read back
    std::string network = "net-1";
    CHECK(bridge.setText(Bridge::Form::room, "groupNetwork", network));
    CHECK(field(Bridge::Form::room, "groupStatus").text.find("Network ID changed") != std::string::npos);
    std::string draft = "hello";
    CHECK(!bridge.submit(draft) && draft.empty());  // no reviewed room yet

    // Device review: the directory request goes out, and enrolling asks first.
    CHECK(bridge.present(Bridge::Form::devices));
    CHECK(field(Bridge::Form::devices, "enrollLocalDevice").kind == Bridge::Kind::button);
    CHECK(field(Bridge::Form::devices, "inspectLocalDevice").label == "My device");
    std::string account = "Ann";
    CHECK(bridge.setText(Bridge::Form::devices, "deviceAccount", account));
    bridge.press(Bridge::Form::devices, "lookupDevices");
    CHECK(commands.size() == 1 && commands[0] == "E2EEKEY LIST ann");
    bridge.press(Bridge::Form::devices, "enrollLocalDevice");
    CHECK(asked.size() == 1 && asked[0] == "Enroll Onyx device");

    // Signing in again forgets the room.
    ircv3::Message relogin;
    relogin.prefix = "srv.example";
    relogin.command = "900";
    bridge.receive(relogin, "Tester");
    CHECK(bridge.present(Bridge::Form::room));
    CHECK(field(Bridge::Form::room, "groupNetwork").text.empty());
    verified = false;
    bridge.reset();
    CHECK(!bridge.present(Bridge::Form::room) && !bridge.matches("#room"));
    std::error_code ignored;
    std::filesystem::remove_all(backups, ignored);
}

int main(int argc, char** argv) {
    sessionFlow();
    multipleRoomsFlow();
    accountFlow();
    rejoinFlow();
    typingFlow();
    messageActionsFlow();
    roomToolsFlow();
    comicDataFlow();
    backdropProfileFlow();
    serverFamilyFlow();
    floodFlow();
    scriptFlow();
    engineFlow(argc > 0 ? argv[0] : nullptr);
    protectedFlow(argc > 0 ? argv[0] : nullptr);
    if (failures) return 1;
    std::puts("native core: IRC session, comic page, icons, character and pose annotation passed");
    return 0;
}
