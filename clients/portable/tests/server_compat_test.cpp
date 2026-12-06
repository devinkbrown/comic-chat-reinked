// SPDX-License-Identifier: MIT
// Runs the shared IRC core (ircv3::Capabilities, ircv3::Session and
// ircv3::ServerSyntax) against a real IRC daemon on this machine: UnrealIRCd 6,
// Solanum or InspIRCd 4, as .github/workflows/server-compat.yml starts them.
//
//   server_compat_test <host> <port> <unrealircd|solanum|inspircd> <extban mask>
//
// Two clients register (the second first asks for the nickname the first
// holds), negotiate capabilities, read 005, join a room, read NAMES with
// prefixes, talk, change nicknames, set and list a ban with an extban, run
// into error numerics, invite, part and quit. Only plain local connections.
#include "../ircv3.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static void close_socket(socket_t s) { closesocket(s); }
#else
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t INVALID_SOCKET = -1;
static void close_socket(socket_t s) { ::close(s); }
#endif

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kTimeout = std::chrono::seconds(20);
int failures = 0;

void fail(const std::string& what) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
}
void pass(const std::string& what) { std::printf("ok   %s\n", what.c_str()); }
#define CHECK(condition, what) do { if (condition) pass(what); else fail(what); } while (false)

std::string upper(std::string text) {
    for (char& c : text) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return text;
}

class Client {
public:
    Client(std::string name, std::string host, std::string port) : name_(std::move(name)), host_(std::move(host)), port_(std::move(port)) {}
    ~Client() { if (socket_ != INVALID_SOCKET) close_socket(socket_); }

    bool connect() {
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host_.c_str(), port_.c_str(), &hints, &found) != 0) return false;
        for (auto* at = found; at && socket_ == INVALID_SOCKET; at = at->ai_next) {
            socket_t s = ::socket(at->ai_family, at->ai_socktype, at->ai_protocol);
            if (s == INVALID_SOCKET) continue;
            if (::connect(s, at->ai_addr, int(at->ai_addrlen)) == 0) socket_ = s;
            else close_socket(s);
        }
        freeaddrinfo(found);
        return socket_ != INVALID_SOCKET;
    }

    void send(const std::string& line) {
        std::printf("%s >> %s\n", name_.c_str(), line.c_str());
        const std::string wire = line + "\r\n";
        ::send(socket_, wire.data(), int(wire.size()), 0);
    }

    // Starts registration with the nickname and the capabilities the clients use.
    void begin(const std::string& nick) {
        nick_ = nick;
        session.reset(nick);
        // What the Qt, native and Windows clients ask for, together.
        send(caps.begin({"batch", "chghost", "echo-message", "labeled-response", "message-tags", "multi-prefix",
                         "server-time", "draft/chathistory"}));
        send("NICK " + nick);
        send("USER " + nick + " 0 * :Comic Chat compatibility test");
    }

    // Reads until a message matches; every message also goes through the
    // capability negotiation and the session, as in the clients.
    // Without required, a timeout is reported but is not a failure.
    const ircv3::Message* expect(const std::function<bool(const ircv3::Message&)>& match, const char* what,
                                 bool required = true, std::chrono::seconds timeout = kTimeout) {
        const auto deadline = Clock::now() + timeout;
        for (;;) {
            while (!queue_.empty()) {
                seen.push_back(std::move(queue_.front()));
                queue_.pop_front();
                const auto& m = seen.back();
                if (match(m)) return &m;
            }
            if (Clock::now() >= deadline || !read(deadline)) {
                if (!required) {
                    std::printf("skip %s: no %s\n", name_.c_str(), what);
                    return nullptr;
                }
                fail(name_ + ": timed out waiting for " + what);
                for (std::size_t i = seen.size() > 15 ? seen.size() - 15 : 0; i < seen.size(); ++i)
                    std::fprintf(stderr, "  %s saw: %s %s\n", name_.c_str(), seen[i].command.c_str(),
                                 seen[i].parameters.empty() ? "" : seen[i].parameters.back().c_str());
                return nullptr;
            }
        }
    }
    const ircv3::Message* numeric(const char* code) {
        return expect([&](const ircv3::Message& m) { return m.command == code; }, code);
    }
    const ircv3::Message* command(const char* verb, const std::string& first = {}) {
        return expect([&](const ircv3::Message& m) {
            return upper(m.command) == verb && (first.empty() || (!m.parameters.empty() && session.same(m.parameters[0], first)));
        }, verb);
    }

    // Registration, following 432/433/437 the way the clients do.
    bool registered() {
        unsigned attempts = 0;
        const auto* welcome = expect([&](const ircv3::Message& m) {
            if ((m.command == "432" || m.command == "433" || m.command == "437") && !session.registered()) {
                refused.push_back(m.command);
                if (const auto next = ircv3::alternate_nick(m.parameters.size() > 1 ? m.parameters[1] : nick_, m.command, attempts++)) {
                    nick_ = *next;
                    send("NICK " + nick_);
                }
            }
            return m.command == "001";
        }, "001");
        // ISUPPORT comes right after; the end of the MOTD marks the burst's end.
        return welcome && expect([](const ircv3::Message& m) { return m.command == "376" || m.command == "422"; }, "end of MOTD");
    }

    std::vector<ircv3::Message> seen;
    std::vector<std::string> refused;
    std::string isupport;   // every 005 token, space separated
    ircv3::Session session;
    ircv3::Capabilities caps;
    std::vector<ircv3::Session::Change> changes;

private:
    bool read(Clock::time_point deadline) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
#ifdef _WIN32
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(socket_, &readable);
        timeval wait{long(left / 1000), long((left % 1000) * 1000)};
        if (select(0, &readable, nullptr, nullptr, &wait) <= 0) return false;
#else
        pollfd poller{socket_, POLLIN, 0};
        if (poll(&poller, 1, int(left > 0 ? left : 0)) <= 0) return false;
#endif
        char buffer[8192];
        const auto got = ::recv(socket_, buffer, sizeof buffer, 0);
        if (got <= 0) return false;
        std::vector<std::string> lines;
        if (!lines_.append(std::string_view(buffer, std::size_t(got)), lines)) return false;
        for (const auto& line : lines) {
            auto message = ircv3::parse(line);
            if (!message) { fail(name_ + ": could not parse " + line); continue; }
            std::string shown = line;
            while (!shown.empty() && (shown.back() == '\n' || shown.back() == '\r')) shown.pop_back();
            std::printf("%s << %s\n", name_.c_str(), shown.c_str());
            if (message->command == "PING") send("PONG :" + (message->parameters.empty() ? std::string() : message->parameters.back()));
            for (const auto& reply : caps.receive(*message)) send(reply);
            if (message->command == "005")
                for (std::size_t i = 1; i + 1 < message->parameters.size(); ++i) isupport += message->parameters[i] + " ";
            changes.push_back(session.receive(*message));
            queue_.push_back(std::move(*message));
        }
        return true;
    }

    std::string name_, host_, port_, nick_;
    socket_t socket_ = INVALID_SOCKET;
    ircv3::LineBuffer lines_;
    std::deque<ircv3::Message> queue_;
};

bool has_token(const std::string& isupport, const std::string& key) {
    return (" " + isupport).find(" " + key) != std::string::npos;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 5) {
        std::fprintf(stderr, "usage: %s host port unrealircd|solanum|inspircd extban-mask\n", argv[0]);
        return 2;
    }
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string host = argv[1], port = argv[2], server = argv[3], extban = argv[4];
    const std::string room = "#compat-" + server;
    using Kind = ircv3::Session::Change::Kind;

    // Registration and CAP negotiation.
    Client a("A", host, port), b("B", host, port);
    if (!a.connect() || !b.connect()) { fail("connect to " + host + ":" + port); return 1; }
    a.begin("CompatA");
    if (!a.registered()) return 1;
    CHECK(a.session.registered() && a.session.nick() == "CompatA", "registration as CompatA");
    CHECK(a.caps.listing_complete(), "CAP LS 302 listing completed (" + std::to_string(a.caps.offered().size()) + " offered)");
    std::string offered;
    for (const auto& [name, value] : a.caps.offered()) offered += name + " ";
    std::printf("     offered and understood: %s\n", offered.c_str());
    CHECK(a.caps.enabled("multi-prefix"), "multi-prefix acknowledged");
    CHECK(a.caps.enabled("chghost"), "chghost acknowledged");
    CHECK(a.caps.enabled("server-time") || server == "solanum", "server-time acknowledged");
    CHECK(a.caps.enabled("echo-message"), "echo-message acknowledged");

    // ISUPPORT: prefixes, channel modes and the like as the core reads them.
    const auto& syntax = a.session.syntax();
    std::printf("     005: %s\n", a.isupport.c_str());
    const std::string prefixes = server == "solanum" ? "ov" : "qaohv";
    CHECK(syntax.prefix_modes() == prefixes, "PREFIX modes are " + prefixes + " (got " + syntax.prefix_modes() + ")");
    CHECK(syntax.symbol('o') == '@' && syntax.symbol('v') == '+', "PREFIX symbols @ and +");
    CHECK(server == "solanum" || (syntax.symbol('q') == '~' && syntax.symbol('a') == '&' && syntax.symbol('h') == '%'),
          "owner, admin and half-operator symbols");
    CHECK(server != "solanum" || (!syntax.is_prefix_mode('q') && !syntax.is_prefix_mode('h')), "Solanum has no owner or half-operator");
    CHECK(syntax.parse("+k", {"key"}).front().argument == "key" && syntax.parse("+l", {"5"}).front().argument == "5" &&
          syntax.parse("-l", {"x"}).front().argument.empty() && syntax.parse("+b", {"m"}).front().argument == "m",
          "CHANMODES classifies k, l and b");
    CHECK(syntax.is_channel(room) && !syntax.is_channel("CompatA"), "CHANTYPES");
    CHECK(has_token(a.isupport, "STATUSMSG=") && syntax.status_target("@" + room) == room, "STATUSMSG");
    CHECK(has_token(a.isupport, "EXTBAN="), "EXTBAN advertised");
    const auto& mapping = a.session.casemapping();
    CHECK(mapping == "ascii" || mapping == "rfc1459", "CASEMAPPING " + mapping);
    CHECK(has_token(a.isupport, "NICKLEN=") && has_token(a.isupport, "CHANNELLEN=") && has_token(a.isupport, "TOPICLEN="),
          "NICKLEN, CHANNELLEN and TOPICLEN advertised");

    // The second client first asks for the nickname CompatA holds.
    b.begin("CompatA");
    if (!b.registered()) return 1;
    CHECK(!b.refused.empty() && b.refused.front() == "433", "433 for a nickname in use before registration");
    CHECK(b.session.nick() == "CompatA_", "registered as the alternate CompatA_ (got " + b.session.nick() + ")");

    // Join, NAMES with every prefix (multi-prefix), and the other member.
    a.send("JOIN " + room);
    CHECK(a.command("JOIN", room) && a.session.joined() && a.session.same(a.session.channel(), room), "A joins " + room);
    const auto* names = a.numeric("353");
    CHECK(names && names->parameters.back().find("@CompatA") != std::string::npos, "NAMES shows A as an operator");
    a.numeric("366");
    a.send("MODE " + room + " +v CompatA");
    a.command("MODE", room);
    a.send("NAMES " + room);
    names = a.numeric("353");
    std::string_view entry = names ? std::string_view(names->parameters.back()) : std::string_view();
    entry = entry.substr(0, entry.find(' '));
    CHECK(syntax.strip_prefixes(entry) == "ov" && entry == "CompatA", "multi-prefix NAMES @+CompatA");
    a.numeric("366");

    b.send("JOIN " + room);
    CHECK(b.command("JOIN", room) && b.session.joined(), "B joins " + room);
    b.numeric("366");
    CHECK(b.session.member("CompatA") && b.session.member("compata_"), "B's member list has both, compared by casemapping");
    CHECK(a.command("JOIN", room) && a.session.member("CompatA_"), "A sees B join");

    // Messages both ways, private and STATUSMSG.
    a.send("PRIVMSG " + room + " :Hello from A");
    const auto* said = b.command("PRIVMSG", room);
    CHECK(said && said->parameters.back() == "Hello from A" && said->prefix.rfind("CompatA!", 0) == 0, "room message A to B");
    CHECK(a.command("PRIVMSG", room), "echo-message returns A's own line");
    b.send("PRIVMSG CompatA :Hello privately");
    said = a.command("PRIVMSG", "CompatA");
    CHECK(said && said->parameters.back() == "Hello privately", "private message B to A");
    a.send("PRIVMSG @" + room + " :Operators only");
    // Not every daemon echoes a STATUSMSG line to its sender.
    said = a.expect([&](const ircv3::Message& m) { return m.command == "PRIVMSG" && m.parameters.back() == "Operators only"; },
                    "STATUSMSG echo", false, std::chrono::seconds(3));
    CHECK(!said || (said->parameters[0] == "@" + room && a.session.same(syntax.status_target(said->parameters[0]), room)),
          "STATUSMSG PRIVMSG @" + room + " maps to the room");

    // Nickname changes: accepted, refused (433 in use, 432 erroneous).
    b.send("NICK CompatB");
    CHECK(b.command("NICK") && b.session.nick() == "CompatB", "B renames to CompatB");
    CHECK(a.command("NICK") && a.session.member("CompatB") && !a.session.member("CompatA_"), "A sees the rename");
    b.send("NICK CompatA");
    CHECK(b.numeric("433") && b.session.nick() == "CompatB", "433 for a nickname in use after registration");
    b.send("NICK 1bad");
    CHECK(b.numeric("432") && b.session.nick() == "CompatB", "432 for an erroneous nickname");

    // A ban with an extban: echoed, parsed, listed and removed.
    a.send("MODE " + room + " +b " + extban);
    const auto* banned = a.command("MODE", room);
    std::vector<ircv3::ModeChange> changes;
    if (banned) changes = syntax.parse(banned->parameters[1], std::vector<std::string>(banned->parameters.begin() + 2, banned->parameters.end()));
    CHECK(changes.size() == 1 && changes[0].add && changes[0].mode == 'b' && changes[0].argument.find("compat") != std::string::npos,
          "MODE +b " + extban + " parsed (" + (changes.empty() ? std::string("nothing") : changes[0].argument) + ")");
    CHECK(b.command("MODE", room), "B sees the ban");
    a.send("MODE " + room + " b");
    const auto* listed = a.numeric("367");
    CHECK(listed && listed->parameters.size() > 2 && listed->parameters[2].find("compat") != std::string::npos, "367 ban list has the extban");
    CHECK(a.numeric("368"), "368 ends the ban list");
    a.send("MODE " + room + " -b " + (changes.empty() ? extban : changes[0].argument));
    CHECK(a.command("MODE", room), "ban removed");

    // Error numerics the clients must show without losing their state.
    b.send("MODE " + room + " +m");
    CHECK(b.numeric("482") && b.session.joined(), "482 for a non-operator");
    b.send("PRIVMSG NoSuchNickHere :hello");
    CHECK(b.numeric("401"), "401 for a missing nickname");
    b.send("PART " + room + " :Leaving");
    CHECK(b.command("PART", room) && !b.session.joined(), "B parts");
    CHECK(a.command("PART", room) && !a.session.member("CompatB"), "A sees B part");
    a.send("MODE " + room + " +i");
    a.command("MODE", room);
    b.send("JOIN " + room);
    const auto* closed = b.numeric("473");
    CHECK(closed && !b.session.joined(), "473 for an invite-only room, still not joined");
    a.send("INVITE CompatB " + room);
    CHECK(a.numeric("341"), "341 confirms the invitation");
    CHECK(b.command("INVITE", "CompatB"), "B receives the INVITE");
    b.send("JOIN " + room);
    CHECK(b.command("JOIN", room) && b.session.joined(), "B joins with the invitation");
    CHECK(a.command("JOIN", room) && a.session.member("CompatB"), "A sees B again");

    // Quit.
    b.send("QUIT :Done");
    CHECK(a.command("QUIT") && !a.session.member("CompatB"), "A sees B quit");
    a.send("QUIT :Done");
    a.command("ERROR");

    if (failures) {
        std::fprintf(stderr, "%s: %d check(s) failed\n", server.c_str(), failures);
        return 1;
    }
    std::printf("%s: every check passed\n", server.c_str());
    return 0;
}
