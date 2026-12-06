#include "../ircv3.h"

#include <iostream>
#include <random>
#include <stdexcept>
#include <tuple>

#define CHECK(expression) do { \
    if (!(expression)) { \
        std::cerr << "Failed at line " << __LINE__ << ": " #expression << '\n'; \
        return 1; \
    } \
} while (false)

int main() {
    {
        // Member prefixes and mode syntax from 005, as Onyx sends them.
        ircv3::ServerSyntax syntax;
        std::string_view owner = ".alice";
        CHECK(syntax.strip_prefixes(owner) == "q" && owner == "alice" && syntax.rank('q') == 3);
        // Before any 005, every common symbol, stacked as multi-prefix sends them.
        for (const auto& [shown, modes, rank] : std::vector<std::tuple<std::string, std::string, int>>{
                 {"~founder", "q", 3}, {"&admin", "a", 2}, {"%half", "h", 2}, {"@+both", "ov", 2},
                 {"*!top", "YQ", 3}, {"+v", "v", 1}}) {
            std::string_view nick = shown;
            const auto found = syntax.strip_prefixes(nick);
            CHECK(found == modes && nick == shown.substr(modes.size()) && syntax.rank(found.front()) == rank);
        }
        CHECK(syntax.parse("+ah", {"a1", "h1"}).size() == 2);
        syntax.apply_isupport({"PREFIX=(YQqov)*!.@+", "CHANMODES=beI,k,l,imnpst", "MODES=4"});
        std::string_view star = "*!bob", plain = "carol", lone = "@";
        CHECK(syntax.strip_prefixes(star) == "YQ" && star == "bob");
        CHECK(syntax.strip_prefixes(plain).empty() && plain == "carol");
        CHECK(syntax.strip_prefixes(lone).empty() && lone == "@");
        // Symbols this server's PREFIX leaves out still count, by their usual rank.
        std::string_view legacy = "~@%legacy";
        CHECK(syntax.strip_prefixes(legacy) == "qoh" && legacy == "legacy");
        syntax.apply_isupport({"PREFIX=(ov)@+"});
        std::string_view founder = "~@founder";
        CHECK(syntax.strip_prefixes(founder) == "qo" && founder == "founder" && syntax.rank('q') == 3);
        CHECK(!syntax.is_prefix_mode('q') && syntax.parse("+q", {}).size() == 1);
        syntax.apply_isupport({"PREFIX=(YQqov)*!.@+"});
        CHECK(syntax.rank('Y') == 3 && syntax.rank('q') == 3 && syntax.rank('o') == 2 && syntax.rank('v') == 1);
        CHECK(syntax.rank('b') == 0 && syntax.is_prefix_mode('Q') && !syntax.is_prefix_mode('l'));
        const auto changes = syntax.parse("+ov-k+lb", {"alice", "bob", "secret", "12", "*!*@spam"});
        CHECK(changes.size() == 5);
        CHECK(changes[0].add && changes[0].mode == 'o' && changes[0].argument == "alice");
        CHECK(changes[1].mode == 'v' && changes[1].argument == "bob");
        CHECK(!changes[2].add && changes[2].mode == 'k' && changes[2].argument == "secret");
        CHECK(changes[3].add && changes[3].mode == 'l' && changes[3].argument == "12");
        CHECK(changes[4].mode == 'b' && changes[4].argument == "*!*@spam");
        const auto removed = syntax.parse("-lmo", {"dave"});
        CHECK(removed.size() == 3 && removed[0].argument.empty() && removed[2].argument == "dave");
        CHECK(syntax.parse("+o", {}).empty() && syntax.parse("+b", {}).size() == 1);
        const auto lines = syntax.format("#r", {{true, 'm', {}}, {true, 'n', {}}, {true, 'l', "10"}, {true, 'k', "pw"},
                                                {false, 't', {}}, {true, 'o', "bad arg"}});
        CHECK(lines.size() == 2 && lines[0] == "MODE #r +mnlk 10 pw" && lines[1] == "MODE #r -t");
        syntax.apply_isupport({"MODES=1"});
        CHECK(syntax.format("#r", {{true, 'o', "a"}, {true, 'o', "b"}}) ==
              std::vector<std::string>({"MODE #r +o a", "MODE #r +o b"}));
        syntax.apply_isupport({"-MODES", "PREFIX=(ov", "CHANMODES=b"});
        CHECK(syntax.modes_per_line() == 0 && syntax.prefix_modes() == "YQqov");

        ircv3::Session session;
        session.reset("Me");
        auto feed = [&](const char* text) { return session.receive(*ircv3::parse(text)); };
        feed(":irc.test 001 Me :hi");
        feed(":irc.test 005 Me PREFIX=(YQqov)*!.@+ :are supported");
        feed(":Me!u@h JOIN #r");
        CHECK(feed(":irc.test 353 Me = #r :*boss !admin .owner @op +voice plain").members.size() == 6);
        CHECK(session.member("boss") && session.member("admin") && session.member("owner"));
    }
    {
        // ISUPPORT as UnrealIRCd 6, Solanum and InspIRCd 4 send it.
        ircv3::ServerSyntax unreal;
        unreal.apply_isupport({"PREFIX=(qaohv)~&@%+", "CHANMODES=beI,fkL,lFH,cdimnprstzCDGKMNOPQRSTVZ",
                               "CHANTYPES=#", "STATUSMSG=~&@%+", "EXTBAN=~,acfjmnpqrtCGOST"});
        auto bans = unreal.parse("+bb-e", {"~account:alice", "~time:5:*!*@spam", "~quiet:*!*@x"});
        CHECK(bans.size() == 3 && bans[0].argument == "~account:alice" && bans[1].argument == "~time:5:*!*@spam");
        CHECK(unreal.parse("+fL", {"[5j]:10", "#overflow"}).size() == 2 && unreal.parse("-L", {}).front().argument.empty());
        std::string status;
        CHECK(unreal.status_target("@#room", &status) == "#room" && status == "@");
        CHECK(unreal.status_target("&#room") == "#room" && unreal.status_target("&local") == "&local");
        CHECK(!unreal.is_channel("&local") && unreal.status_target("alice") == "alice");

        ircv3::ServerSyntax solanum;
        solanum.apply_isupport({"PREFIX=(ov)@+", "CHANMODES=eIbq,k,flj,CFLMPQSTcgimnprstuz", "CHANTYPES=&#",
                                "STATUSMSG=@+", "EXTBAN=$,ajrxz"});
        // q is the quiet list there, not an owner.
        const auto quiet = solanum.parse("+qo", {"$a:troll", "op"});
        CHECK(quiet.size() == 2 && !solanum.is_prefix_mode('q') && quiet[0].argument == "$a:troll");
        CHECK(solanum.is_channel("&local") && solanum.status_target("&local") == "&local");
        CHECK(solanum.status_target("+#room") == "#room" && solanum.status_target("%#room") == "%#room");

        ircv3::ServerSyntax inspircd;
        inspircd.apply_isupport({"PREFIX=(Yqaohv)!~&@%+", "CHANMODES=IXbegw,k,BEFHJLdfjl,ACKMNOPQRSTcimnprstuz",
                                 "STATUSMSG=!~&@%+", "CHANTYPES=#"});
        const auto named = inspircd.parse("+bw", {"account:alice", "o:*!*@trusted"});
        CHECK(named.size() == 2 && named[1].argument == "o:*!*@trusted");
        std::string_view official = "!@bob";
        CHECK(inspircd.strip_prefixes(official) == "Yo" && official == "bob");

        CHECK(ircv3::fold_name("Nick[A]^", "rfc1459") == "nick{a}~" && ircv3::fold_name("Nick[A]^", "ascii") == "nick[a]^");
        CHECK(ircv3::fold_name("A^", "strict-rfc1459") == "a^");

        // Registration refusals: in use, held after a collision, erroneous.
        CHECK(ircv3::alternate_nick("Tester", "433", 0) == "Tester_");
        CHECK(ircv3::alternate_nick("Tester_", "433", 1) == "Tester1");
        CHECK(ircv3::alternate_nick("Tester", "437", 0) == "Tester_");
        CHECK(ircv3::alternate_nick("1bad nick", "432", 0) == "badnick");
        CHECK(ircv3::alternate_nick("AVeryLongNicknameIndeed", "432", 0) == "AVeryLong");
        CHECK(ircv3::alternate_nick("NickServ", "432", 0) == "ComicUser");
        CHECK(ircv3::alternate_nick("NickServ", "432", 2) == "ComicUser" && ircv3::alternate_nick("ComicUser", "432", 2) == "ComicUse2");
        CHECK(!ircv3::alternate_nick("Tester", "433", 5) && !ircv3::alternate_nick("Tester", "401", 0));

        ircv3::Session session;
        session.reset("Me");
        auto feed = [&](const char* text) { return session.receive(*ircv3::parse(text)); };
        feed(":solanum.test 001 Me :hi");
        feed(":solanum.test 005 Me CHANTYPES=&# PREFIX=(ov)@+ CASEMAPPING=rfc1459 :are supported");
        CHECK(feed(":Me!u@h JOIN &local").kind == ircv3::Session::Change::Kind::joined);
        CHECK(feed(":Me!u@h JOIN #forward").changed && session.channel() == "#forward");
        CHECK(feed(":A[1]!u@h JOIN #FORWARD").kind == ircv3::Session::Change::Kind::member_joined);
        CHECK(session.member("a{1}"));
        CHECK(feed(":solanum.test 353 Me = #forward :@Me +b!u@h c").members.size() == 3 && session.member("b"));
        // Operators, for the original's operator-only room backdrop.
        CHECK(session.is_operator("ME") && !session.is_operator("b") && !session.is_operator("c"));
        feed(":Me!u@h MODE #forward +o-o+v c Me b");
        CHECK(session.is_operator("c") && !session.is_operator("Me") && !session.is_operator("b"));
        feed(":c!u@h NICK :d");
        CHECK(session.is_operator("d") && !session.is_operator("c"));
        feed(":d!u@h PART #forward");
        CHECK(!session.is_operator("d"));
        feed(":d!u@h JOIN #forward");
        CHECK(!session.is_operator("d"));  // a returning member starts without status
        feed(":srv MODE #forward +h d");
        CHECK(!session.is_operator("d"));  // half-operators are not operators
        feed(":srv MODE #other +o b");
        CHECK(!session.is_operator("b"));  // another room's modes
    }
    {
        // Owner and admin symbols count; IRCX owners (".") too.
        ircv3::Session session;
        session.reset("Me");
        auto feed = [&](const char* text) { return session.receive(*ircv3::parse(text)); };
        feed(":onyx.test 001 Me :hi");
        feed(":onyx.test 005 Me PREFIX=(qaohv).&@%+ :are supported");
        feed(":Me!u@h JOIN #room");
        feed(":onyx.test 353 Me = #room :.owner &admin %half +voice plain Me");
        CHECK(session.is_operator("owner") && session.is_operator("admin"));
        CHECK(!session.is_operator("half") && !session.is_operator("voice") && !session.is_operator("plain"));
        feed(":owner!u@h KICK #room admin :bye");
        CHECK(!session.is_operator("admin"));
        feed(":owner!u@h QUIT :gone");
        CHECK(!session.is_operator("owner"));
    }

    ircv3::LineBuffer buffer;
    std::vector<std::string> lines;
    CHECK(buffer.append("PING :one\r", lines));
    CHECK(lines.empty());
    CHECK(buffer.append("\nPING :two\r\nPART", lines));
    CHECK(lines.size() == 2 && lines[0] == "PING :one\r\n" && lines[1] == "PING :two\r\n");
    CHECK(!buffer.append("\n", lines));
    CHECK(!buffer.append("PING :no\r\n", lines));
    buffer.reset();
    CHECK(buffer.append("PING :yes\r\n", lines));
    CHECK(!buffer.append(std::string(8193, 'x'), lines));
    buffer.reset();
    CHECK(!buffer.append(std::string_view("PING\0evil", 9), lines));

    {
        // The framer takes whole lines at a time; it must agree with a plain
        // byte-at-a-time reading of the same rules for any split of any input.
        struct Reference {
            std::string pending;
            bool failed = false;
            bool append(std::string_view bytes, std::vector<std::string>& out, std::size_t tagged, std::size_t legacy) {
                if (failed) return false;
                for (char byte : bytes) {
                    if (byte == '\0' || (byte == '\n' && (pending.empty() || pending.back() != '\r')) ||
                        (!pending.empty() && pending.back() == '\r' && byte != '\n')) { failed = true; pending.clear(); return false; }
                    pending += byte;
                    if (pending.size() > (pending.front() == '@' ? tagged : legacy)) { failed = true; pending.clear(); return false; }
                    if (byte == '\n') { out.push_back(std::move(pending)); pending.clear(); }
                }
                return true;
            }
        };
        // The real limits, found by probing: the longest lines the framer accepts.
        auto longest = [](char first) {
            for (std::size_t size = 9000; size > 0; --size) {
                ircv3::LineBuffer probe;
                std::vector<std::string> out;
                std::string text(size - 2, 'x');
                text[0] = first;
                if (probe.append(text + "\r\n", out)) return size;
            }
            return std::size_t(0);
        };
        const std::size_t tagged = longest('@'), legacy = longest('P');
        CHECK(legacy == 8192 && tagged > 512);
        std::mt19937 random(1996);
        const char alphabet[] = {'a', 'b', ' ', ':', '@', '\r', '\n', '\r', '\n', '\0'};
        for (int round = 0; round < 20000; ++round) {
            std::string input;
            const int pieces = int(random() % 12);
            for (int i = 0; i < pieces; ++i) {
                if (random() % 3 == 0) input += (random() % 2 ? "@t=1 PING :x\r\n" : "PRIVMSG #r :hi\r\n");
                else if (random() % 40 == 0) input += std::string(random() % 2 ? legacy - 1 : tagged + 3, random() % 2 ? '@' : 'y');
                else for (int n = int(random() % 6); n > 0; --n) input += alphabet[random() % (random() % 5 ? 9 : 10)];
            }
            ircv3::LineBuffer fast;
            Reference slow;
            std::vector<std::string> a, b;
            for (std::size_t at = 0; at < input.size();) {
                const std::size_t take = std::min<std::size_t>(input.size() - at, 1 + random() % 64 + (random() % 8 == 0 ? 9000 : 0));
                const std::string_view chunk(input.data() + at, take);
                const bool x = fast.append(chunk, a), y = slow.append(chunk, b, tagged, legacy);
                CHECK(x == y && a == b);
                at += take;
            }
        }
    }

    auto line = ircv3::parse("@time=2026-01-01;example=hello\\sworld;flag :nick!u@h PRIVMSG #room :hello there\r\n");
    CHECK(line && line->prefix == "nick!u@h" && line->command == "PRIVMSG");
    CHECK(line->parameters.size() == 2 && line->parameters[1] == "hello there");
    CHECK(line->tags.at("example") == "hello world");
    CHECK(!line->tags.at("flag"));
    CHECK(!ircv3::parse("@tag"));
    CHECK(!ircv3::parse(std::string(8193, 'x')));
    CHECK(!ircv3::parse("PING :ok\r\nINJECT"));
    CHECK(ircv3::parse("PING :ok"));
    CHECK(ircv3::parse("001 nick :welcome"));
    CHECK(!ircv3::parse("P1NG :ok"));
    CHECK(!ircv3::parse("1 nick :welcome"));
    CHECK(!ircv3::parse("1234 nick :welcome"));

    for (const char* command : {"E2EEGROUP", "E2EE.KEYPACKAGE", "E2EE.COMMIT", "E2EE.WELCOME"}) {
        auto record = ircv3::parse(std::string(":peer ") + command + " #room account device :opaque");
        CHECK(record && record->command == command && record->parameters.back() == "opaque");
    }
    CHECK(!ircv3::parse("E2EE.UNKNOWN #room :opaque"));

    ircv3::Capabilities caps;
    caps.receive(*ircv3::parse(":server CAP * LS * :sasl=PLAIN server-time"));
    CHECK(!caps.listing_complete());
    CHECK(caps.requestable({"sasl"}).empty());
    caps.receive(*ircv3::parse(":server CAP * LS :message-tags batch"));
    CHECK(caps.listing_complete() && caps.offered().at("sasl") == "PLAIN");
    CHECK(caps.requestable({"sasl", "missing"}).size() == 1);
    caps.receive(*ircv3::parse(":server CAP * ACK :sasl"));
    CHECK(caps.enabled("sasl"));
    caps.receive(*ircv3::parse(":server CAP * NAK :server-time"));
    CHECK(!caps.enabled("server-time"));
    caps.receive(*ircv3::parse(":server CAP * DEL :sasl"));
    CHECK(!caps.enabled("sasl") && !caps.offered().contains("sasl"));
    using Lines = std::vector<std::string>;
    auto receive = [&](std::string_view wire) { return caps.receive(ircv3::parse(wire).value()); };
    const std::set<std::string> supported{"echo-message", "message-tags", "server-time"};
    CHECK(caps.begin(supported) == "CAP LS 302");
    CHECK(receive(":onyx CAP * LS * :batch labeled-response draft/chathistory cap-notify echo-message").empty());
    CHECK(receive(":onyx CAP * ACK :server-time").empty());
    CHECK(!caps.enabled("server-time"));
    CHECK(receive(":onyx cap * ls :message-tags server-time onyx/bouncer onyx/e2ee onyx/session-sync") ==
          Lines{"CAP REQ :echo-message message-tags server-time"});
    CHECK(caps.enabled("cap-notify") && !caps.enabled("echo-message"));
    CHECK(!caps.offered().contains("onyx/e2ee"));
    CHECK(receive(":onyx CAP * ACK :message-tags echo-message").empty());
    CHECK(caps.enabled("message-tags") && caps.enabled("echo-message"));
    CHECK(receive(":onyx CAP * ACK :server-time=bad").empty());
    CHECK(receive(":onyx CAP * NAK :server-time") == Lines{"CAP END"});
    CHECK(!caps.enabled("server-time"));
    CHECK(receive(":onyx CAP * NAK :server-time").empty());
    CHECK(receive(":onyx 001 me :welcome").empty());
    CHECK(receive(":onyx CAP me NEW :onyx/e2ee").empty());
    CHECK(receive(":onyx CAP me DEL :echo-message").empty());
    CHECK(!caps.enabled("echo-message"));
    CHECK(receive(":onyx CAP me NEW :echo-message") == Lines{"CAP REQ :echo-message"});
    CHECK(receive(":onyx CAP me NEW :echo-message").empty());
    CHECK(receive(":onyx CAP me ACK :echo-message").empty());
    CHECK(caps.enabled("echo-message"));
    CHECK(receive(":onyx CAP me NEW :server-time") == Lines{"CAP REQ :server-time"});
    CHECK(receive(":onyx CAP me DEL :server-time").empty());
    CHECK(receive(":onyx CAP me ACK :server-time").empty());
    CHECK(!caps.enabled("server-time"));

    caps.begin(supported);
    CHECK(!caps.enabled("echo-message") && !caps.listing_complete());
    CHECK(receive(":old 421 me CAP :Unknown command").empty());
    CHECK(receive(":old 001 me :welcome").empty());
    CHECK(receive(":old CAP * LS :message-tags").empty());
    caps.begin(supported);
    CHECK(receive(":old 001 me :welcome").empty());
    CHECK(receive(":old CAP * ACK :echo-message").empty());
    caps.begin(supported);
    CHECK(receive(":server CAP * LS :only-unknown") == Lines{"CAP END"});
    CHECK(receive(":server CAP * LS :only-unknown").empty());

    const std::string a(280, 'a'), b(300, 'b');
    caps.begin({a, b});
    const auto split = receive(":server CAP * LS :" + a + " " + b);
    CHECK(split.size() == 2 && split[0] == "CAP REQ :" + a && split[1] == "CAP REQ :" + b);
    CHECK(split[0].size() <= 510 && split[1].size() <= 510);
    CHECK(receive(":server CAP * NAK :" + a).empty());
    CHECK(receive(":server CAP * ACK :" + b) == Lines{"CAP END"});
    bool invalid = false;
    try { caps.begin({"bad\r\nQUIT"}); } catch (const std::invalid_argument&) { invalid = true; }
    CHECK(invalid);

    using Auth = ircv3::Capabilities::Auth;
    caps.begin({"message-tags"}, "PLAIN");
    CHECK(receive(":s CAP * LS * :sasl=SESSION-TOKEN,PLAIN").empty());
    CHECK(receive(":s CAP * LS :message-tags") == Lines{"CAP REQ :message-tags sasl"});
    CHECK(receive(":s CAP * ACK :sasl") == Lines{"AUTHENTICATE PLAIN"});
    CHECK(caps.auth() == Auth::challenge);
    CHECK(receive("AUTHENTICATE +").empty() && caps.auth() == Auth::payload);
    caps.payload_sent();
    CHECK(receive(":s 900 me me!u@h alice :Logged in").empty());
    CHECK(receive(":s 903 me :authenticated").empty());
    CHECK(caps.auth() == Auth::authenticated);
    CHECK(receive(":s CAP * ACK :message-tags") == Lines{"CAP END"});
    CHECK(receive(":s 901 me me!u@h :Logged out").empty() && caps.auth() == Auth::failed);
    for (const auto* mechanism : {"PLAIN", "SESSION-TOKEN", "EXTERNAL"}) {
        caps.begin({}, mechanism);
        CHECK(receive(":s CAP * LS :sasl") == Lines{"CAP REQ :sasl"});
        CHECK(receive(":s CAP * ACK :sasl") == Lines{"AUTHENTICATE " + std::string(mechanism)});
        CHECK(receive("AUTHENTICATE +").empty());
        caps.payload_sent();
        CHECK(receive(":s 903 me :authenticated") == Lines{"CAP END"});
        CHECK(receive(":s 903 me :duplicate").empty());
    }
    caps.begin({}, "PLAIN");
    CHECK(receive(":s CAP * LS :sasl=EXTERNAL").empty() && caps.auth() == Auth::failed);
    caps.begin({}, "PLAIN");
    CHECK(receive(":s CAP * LS :message-tags").empty() && caps.auth() == Auth::failed);
    for (const auto* failure : {":s CAP * NAK :sasl", ":s CAP * DEL :sasl", ":s 001 me :guest",
                                ":s 903 me :premature", ":s 904 me :denied", ":s 421 me CAP :unknown"}) {
        caps.begin({}, "PLAIN");
        CHECK(receive(":s CAP * LS :sasl=PLAIN") == Lines{"CAP REQ :sasl"});
        CHECK(receive(failure).empty() && caps.auth() == Auth::failed);
    }
    caps.begin({}, "PLAIN");
    receive(":s CAP * LS :sasl=PLAIN");
    receive(":s CAP * ACK :sasl");
    CHECK(receive("AUTHENTICATE invalid").empty() && caps.auth() == Auth::failed);
    caps.begin({});
    CHECK(receive(":s CAP * LS :sasl=PLAIN") == Lines{"CAP END"} && caps.auth() == Auth::off);

    // Base64 as used on the SASL wire.
    CHECK(ircv3::base64_encode("") == "" && ircv3::base64_encode("f") == "Zg==" &&
          ircv3::base64_encode("fo") == "Zm8=" && ircv3::base64_encode("foo") == "Zm9v");
    CHECK(ircv3::base64_decode("Zm9vYg==") == std::optional<std::string>("foob"));
    for (const char* bad : {"Zm9", "Zm=v", "Z===", "Zm9v!A==", "=m9v", "Zh==", "Zm9="}) CHECK(!ircv3::base64_decode(bad));

    // SCRAM-SHA-256: RFC 7677 section 3.
    {
        ircv3::Scram scram("SCRAM-SHA-256", "user", "pencil", "rOprNGfwEbeRWgbNEkqO");
        CHECK(scram.client_first() == "n,,n=user,r=rOprNGfwEbeRWgbNEkqO");
        const auto final = scram.respond("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096");
        CHECK(final == std::optional<std::string>("c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,"
                                                  "p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ="));
        CHECK(scram.verify("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4="));
        CHECK(!scram.verify("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G5="));
        CHECK(!scram.verify("e=invalid-proof"));
        CHECK(!scram.respond("r=rOprNGfwEbeRWgbNEkqOx,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096"));  // only once
    }
    // SCRAM-SHA-512 with an escaped name and a UTF-8 password, checked against
    // Python's hashlib and hmac.
    {
        ircv3::Scram scram("SCRAM-SHA-512", "al=ice,x", "p\xc3\xa4ss w\xc3\xb6rd", "0123456789abcdefABCD");
        CHECK(scram.client_first() == "n,,n=al=3Dice=2Cx,r=0123456789abcdefABCD");
        CHECK(scram.respond("r=0123456789abcdefABCDserverNONCE,s=c2FsdHlzYWx0eXNhbHQ=,i=4096") ==
              std::optional<std::string>("c=biws,r=0123456789abcdefABCDserverNONCE,p=+piktwpSr9gYp/h9MIwt6cWYKYEIXVmuhPMteeuWArzCSv3PZoy0ti6rQC8a13yKvFFEDUkpuXpe1SdVvzBnMg=="));
        CHECK(scram.verify("v=elia3j7Rh6C+zW1c+7FUm/ue9HHkiHEVWkYo0vBzl8RykwSqYsz+hUO3Xqc5UO04fsVPBPoTy8eS/PDwMgeG2g=="));
    }
    // A hostile or broken server cannot steer the exchange.
    for (const char* reply : {"r=0123456789abcdefABCD,s=c2FsdA==,i=4096",          // nonce not extended
                              "r=XXXX456789abcdefABCDmore,s=c2FsdA==,i=4096",      // nonce replaced
                              "r=0123456789abcdefABCDmore,s=c2FsdA==,i=1000",      // cheap iterations
                              "r=0123456789abcdefABCDmore,s=c2FsdA==,i=99999999",  // excessive iterations
                              "m=ext,r=0123456789abcdefABCDmore,s=c2FsdA==,i=4096",// mandatory extension
                              "r=0123456789abcdefABCDmore,s=!!,i=4096", "garbage"}) {
        ircv3::Scram scram("SCRAM-SHA-256", "user", "pencil", "0123456789abcdefABCD");
        CHECK(!scram.respond(reply));
    }
    bool weak_nonce = false;
    try { ircv3::Scram("SCRAM-SHA-256", "u", "p", "short"); } catch (const std::invalid_argument&) { weak_nonce = true; }
    CHECK(weak_nonce);

    // A full SCRAM exchange through capability negotiation, chunked challenges,
    // and the 907 Onyx sends after the final acknowledgement.
    caps.begin({}, "SCRAM-SHA-512,SCRAM-SHA-256,PLAIN");
    CHECK(receive(":s CAP * LS :sasl=PLAIN,SCRAM-SHA-256") == Lines{"CAP REQ :sasl"});
    CHECK(receive(":s CAP * ACK :sasl") == Lines{"AUTHENTICATE SCRAM-SHA-256"} && caps.mechanism() == "SCRAM-SHA-256");
    CHECK(receive("AUTHENTICATE +").empty() && caps.auth() == Auth::payload && caps.server_data() == std::optional<std::string>(""));
    caps.payload_sent();
    const std::string challenge = ircv3::base64_encode("r=nonce" + std::string(400, 'n') + ",s=c2FsdA==,i=4096");
    CHECK(challenge.size() > 400);
    CHECK(receive("AUTHENTICATE " + challenge.substr(0, 400)).empty() && caps.auth() == Auth::result);
    CHECK(receive("AUTHENTICATE " + challenge.substr(400)).empty() && caps.auth() == Auth::payload);
    CHECK(caps.server_data() == ircv3::base64_decode(challenge));
    caps.payload_sent();
    CHECK(receive("AUTHENTICATE " + ircv3::base64_encode("v=c2lnbmF0dXJl")).empty() && caps.auth() == Auth::payload);
    caps.payload_sent(true);
    CHECK(receive(":s 900 me me!u@h alice :Logged in").empty());
    CHECK(receive(":s 903 me :authenticated") == Lines{"CAP END"} && caps.auth() == Auth::authenticated);
    CHECK(caps.absorbs(*ircv3::parse(":s 907 me :already")) && !caps.absorbs(*ircv3::parse(":s 907 me :again")));

    // SCRAM is refused (for example, no SCRAM verifier yet): fall back to PLAIN.
    caps.begin({}, "SCRAM-SHA-256,PLAIN");
    receive(":s CAP * LS :sasl=SCRAM-SHA-256,PLAIN");
    receive(":s CAP * ACK :sasl");
    CHECK(receive("AUTHENTICATE +").empty());
    caps.payload_sent();
    CHECK(receive(":s 904 me :SASL authentication failed") == Lines{"AUTHENTICATE PLAIN"});
    CHECK(caps.auth() == Auth::challenge && caps.mechanism() == "PLAIN");
    CHECK(receive("AUTHENTICATE +").empty() && caps.auth() == Auth::payload);
    caps.payload_sent();
    CHECK(receive(":s 904 me :SASL authentication failed").empty() && caps.auth() == Auth::failed);
    // Only offered mechanisms are tried, in preference order.
    caps.begin({}, "SCRAM-SHA-512,SCRAM-SHA-256,PLAIN");
    receive(":s CAP * LS :sasl=PLAIN");
    CHECK(receive(":s CAP * ACK :sasl") == Lines{"AUTHENTICATE PLAIN"});
    caps.begin({}, "SCRAM-SHA-256");
    CHECK(receive(":s CAP * LS :sasl=PLAIN").empty() && caps.auth() == Auth::failed);
    // Challenges are refused outside SCRAM, and empty or oversized ones fail.
    caps.begin({}, "PLAIN");
    receive(":s CAP * LS :sasl=PLAIN");
    receive(":s CAP * ACK :sasl");
    receive("AUTHENTICATE +");
    caps.payload_sent();
    CHECK(receive("AUTHENTICATE Zm9v").empty() && caps.auth() == Auth::failed);
    caps.begin({}, "SCRAM-SHA-256");
    receive(":s CAP * LS :sasl=SCRAM-SHA-256");
    receive(":s CAP * ACK :sasl");
    receive("AUTHENTICATE +");
    caps.payload_sent();
    CHECK(receive("AUTHENTICATE +").empty() && caps.auth() == Auth::failed);

    // Onyx two-factor accounts: the password is accepted, registration goes
    // on, and the code is proven with IDENTIFY afterwards.
    for (const auto* mechanism : {"PLAIN", "SCRAM-SHA-256,PLAIN"}) {
        caps.begin({}, mechanism);
        CHECK(receive(":s CAP * LS :sasl=SCRAM-SHA-256,PLAIN onyx/2fa=IDENTIFY") == Lines{"CAP REQ :sasl"});
        receive(":s CAP * ACK :sasl");
        receive("AUTHENTICATE +");
        caps.payload_sent();
        CHECK(receive(":s 904 me :Two-factor authentication required: log in with IDENTIFY <account> <password> <code>") ==
              Lines{"CAP END"});
        CHECK(caps.auth() == Auth::second_factor);
        CHECK(receive(":s 001 me :Welcome").empty() && caps.auth() == Auth::second_factor);
        CHECK(caps.request_group_features().empty());
        caps.second_factor_passed();
        CHECK(caps.auth() == Auth::authenticated);
    }
    // The same text from a server without onyx/2fa is an ordinary failure.
    caps.begin({}, "PLAIN");
    receive(":s CAP * LS :sasl=PLAIN");
    receive(":s CAP * ACK :sasl");
    receive("AUTHENTICATE +");
    caps.payload_sent();
    CHECK(receive(":s 904 me :Two-factor authentication required").empty() && caps.auth() == Auth::failed);
    caps.begin({}, "PLAIN");
    receive(":s CAP * LS :sasl=PLAIN onyx/2fa=IDENTIFY");
    receive(":s CAP * ACK :sasl");
    receive("AUTHENTICATE +");
    caps.payload_sent();
    receive(":s 904 me :Two-factor authentication required");
    CHECK(receive(":s 901 me me!u@h :Logged out").empty() && caps.auth() == Auth::failed);

    const std::string header = "@x=" + std::string(8187, 'a') + " ";
    const std::string payload = "NOTICE n :" + std::string(500, 'z') + "\r\n";
    CHECK(header.size() == 8191 && payload.size() == 512);
    buffer.reset();
    lines.clear();
    CHECK(buffer.append(header + payload, lines) && lines.size() == 1);
    CHECK(ircv3::parse(lines.front()).has_value());
    CHECK(!ircv3::parse(header.substr(0, 8190) + "a " + "PING :x"));
    std::string many = "@a";
    for (int n = 0; n < 150; ++n) many += ";x" + std::to_string(n);
    CHECK(ircv3::parse(many + " TAGMSG #room")->tags.size() == 151);

    const std::set<std::string> history_caps{"batch", "draft/chathistory", "labeled-response", "message-tags", "server-time"};
    caps.begin(history_caps);
    CHECK(receive(":s CAP * LS :draft/chathistory labeled-response server-time") == Lines{"CAP REQ :server-time"});
    CHECK(receive(":s CAP * ACK :server-time") == Lines{"CAP END"});
    CHECK(receive(":s CAP * NEW :batch message-tags") ==
          Lines{"CAP REQ :batch draft/chathistory labeled-response message-tags"});

    using Kind = ircv3::HistoryResult::Kind;
    {
        ircv3::ChannelHistory history;
        history.select("#[one]");
        const auto original=history.redaction_room_key();
        history.select("#{ONE}");
        CHECK(history.redaction_room_key()==original);
        history.receive(ircv3::parse(":s 005 me CASEMAPPING=ascii :supported").value());
        CHECK(history.redaction_room_key()!=original);
    }
    {
        ircv3::ChannelHistory history;
        history.select("#moderated");
        const std::string id="0000000000000000000000000A";
        const auto redact=[&](std::string line) {
            return history.accept_redaction(ircv3::parse(line).value(),"server");
        };
        CHECK(!redact(":guest!i@h NOTICE #moderated :REDACT #moderated "+id));
        CHECK(!redact(":other-server REDACT #moderated "+id));
        CHECK(!redact(":op!i@h REDACT #other "+id));
        CHECK(!redact("@batch=old :op!i@h REDACT #moderated "+id));
        const auto replay=[&](std::string line){return history.receive(ircv3::parse(line).value(),true);};
        replay("BATCH +rewind chathistory #moderated");
        const auto row="@batch=rewind;msgid="+id+" :author!i@h PRIVMSG #moderated :stale";
        replay(row);
        CHECK(redact(":operator!ident@host REDACT #Moderated "+id+" :reason"));
        replay(row);
        replay("@batch=rewind;msgid=keep :author!i@h PRIVMSG #moderated :retained");
        const auto result=replay("BATCH -rewind");
        CHECK(result.entries.size()==1 && result.entries.front().text=="retained");
        history.select("#other");
        CHECK(!history.redacted(id));
        history.select("#MODERATED");
        CHECK(history.redacted(id));
    }
    ircv3::ChannelHistory bouncerHistory;
    auto rewindLine = [&](const std::string& line, bool enabled = true) {
        return bouncerHistory.receive(ircv3::parse(line).value(), enabled);
    };
    bouncerHistory.select("#room");
    CHECK(bouncerHistory.request(false).has_value());
    CHECK(rewindLine("BATCH +rewind chathistory #room").kind == Kind::consumed);
    CHECK(rewindLine("@batch=rewind :s CAP * DEL :batch").kind == Kind::consumed);
    CHECK(rewindLine("@batch=rewind :s 818 me #room SECURITY :e2ee=off").kind == Kind::consumed);
    CHECK(rewindLine("@batch=rewind :a!u@h PRIVMSG #other :ignore").kind == Kind::consumed);
    CHECK(rewindLine("@batch=rewind;msgid=one :a!u@h PRIVMSG #room :missed").kind == Kind::consumed);
    const auto missed = rewindLine("BATCH -rewind");
    CHECK(missed.kind == Kind::rewind && missed.entries.size() == 1 && missed.entries[0].text == "missed");
    CHECK(bouncerHistory.pending());
    CHECK(rewindLine("BATCH +page chathistory #room").kind == Kind::consumed);
    CHECK(rewindLine("BATCH -page").kind == Kind::page);
    CHECK(rewindLine("BATCH +rewind chathistory #room").kind == Kind::consumed);
    bouncerHistory.select("#new");
    CHECK(rewindLine("@batch=rewind :a!u@h PRIVMSG #new :stale").kind == Kind::consumed);
    CHECK(rewindLine("BATCH -rewind").kind == Kind::consumed);
    CHECK(rewindLine("BATCH +rewind chathistory #new").kind == Kind::consumed);
    CHECK(rewindLine("@batch=rewind :a!u@h PRIVMSG #new :lost capability", false).kind == Kind::consumed);
    CHECK(rewindLine("BATCH -rewind").kind == Kind::consumed);

    ircv3::ChannelHistory history;
    auto feed = [&](const std::string& line) { return history.receive(ircv3::parse(line).value()); };
    CHECK(!history.request(true));
    CHECK(feed(":s 005 me CHATHISTORY=12 MSGREFTYPES=msgid,timestamp :supported").kind == Kind::live);
    history.select("#[room]");
    CHECK(history.request(true) == "@label=cc1 CHATHISTORY LATEST #[room] * 12");
    CHECK(!history.request(true));
    CHECK(feed("@label=cc1 :s BATCH +outer labeled-response").kind == Kind::consumed);
    CHECK(feed("@batch=outer :s BATCH +page chathistory #{ROOM}").kind == Kind::consumed);
    CHECK(feed("@batch=page :me JOIN #elsewhere").kind == Kind::consumed);
    CHECK(feed("@batch=page :s CAP * DEL :batch").kind == Kind::consumed);
    CHECK(feed("@batch=page :peer PRIVMSG #different :noise").kind == Kind::consumed);
    CHECK(feed("@batch=page;msgid=id1;time=T :Ann!u@h PRIVMSG #{room} :first").kind == Kind::consumed);
    CHECK(feed("PING :live").kind == Kind::live);
    CHECK(feed(":s BATCH +unrelated example").kind == Kind::consumed);
    CHECK(feed("@batch=unrelated :Bob PRIVMSG #[room] :live").kind == Kind::live);
    CHECK(feed("@batch=missing :me JOIN #elsewhere").kind == Kind::consumed);
    CHECK(feed(":s BATCH -unrelated").kind == Kind::consumed);
    CHECK(feed("@batch=page :Bob NOTICE #[room] :second").kind == Kind::consumed);
    CHECK(feed("@batch=page;account=ann;+onyx/e2ee=mls :Ann!u@h PRIVMSG #[room] :ONYXROOM1 opaque").kind==Kind::consumed);
    CHECK(feed("@batch=outer BATCH -page").kind == Kind::consumed);
    const auto page = feed("BATCH -outer");
    CHECK(page.kind == Kind::page && page.entries.size() == 3);
    CHECK(page.entries[2].text=="[Encrypted room message]" && page.entries[2].sealed &&
          page.entries[2].sealed->parameters[1]=="ONYXROOM1 opaque" && !page.entries[0].sealed);
    CHECK(page.entries[0].sender == "Ann" && page.entries[0].text == "first");
    CHECK(page.entries[0].time == "T" && page.entries[0].msgid == "id1" && page.entries[1].text == "second");
    CHECK(history.request(true) == "@label=cc2 CHATHISTORY BEFORE #[room] msgid=id1 12");
    CHECK(feed("@label=cc1 :s ACK").kind == Kind::consumed && history.pending());
    CHECK(feed("@label=cc2 :s FAIL CHATHISTORY INVALID_TARGET :unknown").detail == "unknown");
    CHECK(!history.pending() && history.can_request());
    CHECK(history.request(true) == "@label=cc3 CHATHISTORY BEFORE #[room] msgid=id1 12");
    CHECK(feed("@label=cc3;draft/chathistory-end :s BATCH +last chathistory #[room]").kind == Kind::consumed);
    CHECK(feed(":s BATCH -last").kind == Kind::page);
    CHECK(!history.can_request());

    history.select("#next");
    CHECK(history.request(true).has_value());
    CHECK(feed("@label=cc4 :s BATCH +r labeled-response").kind == Kind::consumed);
    history.expire();
    CHECK(feed("@label=cc4 :me JOIN #stale").kind == Kind::consumed);
    CHECK(feed("@batch=r :me JOIN #lost").kind == Kind::consumed);
    CHECK(feed("@batch=r :s BATCH +h chathistory #next").kind == Kind::consumed);
    CHECK(feed("BATCH -r").kind == Kind::invalid);
    CHECK(feed("@batch=r BATCH -h").kind == Kind::consumed);
    CHECK(feed("BATCH -r").kind == Kind::consumed);
    CHECK(history.request(true).has_value());
    CHECK(feed("@label=cc5 :s 401").kind == Kind::failed);
    CHECK(history.request(false) == "CHATHISTORY LATEST #next * 12");
    history.expire();
    CHECK(!history.can_request());
    history.select("#next\r\nQUIT");
    CHECK(!history.request(true));

    ircv3::RoomPolicy policy;
    CHECK(policy.allows_message("#legacy"));
    policy.reset(true);
    auto event=[&](std::string_view wire, bool tls=true) {
        return policy.receive(*ircv3::parse(wire),tls,"me");
    };
    policy.select("#room");
    CHECK(!policy.allows_message("#room") && !policy.query());
    CHECK(!event(":server 001 me :Welcome",false));
    CHECK(!event(":server 818 me #room SECURITY :e2ee=off",false));
    CHECK(!policy.allows_message("#room"));
    policy.reset();
    CHECK(!event(":server 001 me :Welcome"));
    policy.select("#room");
    policy.recognize();
    CHECK(policy.query()=="IRCX");
    CHECK(!event(":other 800 me 1 0 0 512 :OID=visible"));
    const char* query="PROP #room SECURITY,encryption-policy";
    CHECK(event(":server 800 me 1 0 0 512 :OID=visible")==query);
    CHECK(!event(":server 818 me #room SECURITY :e2ee=off hist=members"));
    CHECK(!event(":setter!id@host PROP #room encryption-policy :required"));
    CHECK(event(":server 819 me #room :End of properties")==query);
    CHECK(!policy.allows_message("#room"));
    CHECK(!event("@batch=old :server 818 me #room SECURITY :e2ee=off"));
    CHECK(!event(":other 818 me #room SECURITY :e2ee=off"));
    CHECK(!event(":server 818 other #room SECURITY :e2ee=off"));
    CHECK(!event(":server 818 me #other SECURITY :e2ee=off"));
    CHECK(!event(":server 819 me #room :End"));
    CHECK(!policy.allows_message("#room"));
    CHECK(event(":setter!i@h PROP #room encryption-policy :off")==query);
    CHECK(!event(":server 818 me #room SECURITY :e2ee=optional"));
    CHECK(!event(":server 818 me #room encryption-policy :off"));
    CHECK(!event(":server 819 me #room :End"));
    CHECK(!policy.allows_message("#room"));
    CHECK(event(":setter!i@h PROP #room encryption-policy :")==query);
    CHECK(!event(":server 818 me #room SECURITY :e2ee=off"));
    CHECK(!event(":server 819 me #room :End"));
    CHECK(policy.allows_message("#Room") && !policy.allows_message("#room,#other"));
    CHECK(event("@batch=netsplit :setter!i@h PROP #room encryption-policy :required")==query);
    CHECK(!policy.allows_message("#room"));
    policy.select({});
    policy.select("#room");
    CHECK(!policy.query());
    CHECK(!event(":server 818 me #room SECURITY :e2ee=off"));
    CHECK(event(":server 819 me #room :End")==query);
    CHECK(!policy.allows_message("#room"));
    CHECK(!event(":server 818 me #room SECURITY :e2ee=required"));
    CHECK(!event(":server 819 me #room :End"));
    CHECK(policy.encryption()==ircv3::RoomEncryption::required && !policy.allows_message("#room"));
    CHECK(ircv3::display_room_message(*ircv3::parse(":ann PRIVMSG #room :ONYXROOM1 ciphertext"))=="[Encrypted room message]");
    CHECK(ircv3::display_room_message(*ircv3::parse("@+onyx/e2ee=mls :ann PRIVMSG #room :opaque"))=="[Encrypted room message]");

    policy.hold_local_change();
    CHECK(!event(":server 818 me #room SECURITY :e2ee=off") && !event(":server 819 me #room :End"));
    CHECK(!policy.allows_message("#room") && policy.finish_local_change()==query);
    CHECK(!event(":server 818 me #room SECURITY :e2ee=required") && !event(":server 819 me #room :End"));
    CHECK(policy.encryption()==ircv3::RoomEncryption::required);

    ircv3::ClassicRoomPolicies native;
    auto classic=[&](std::string_view wire) {return native.receive(*ircv3::parse(wire),true);};
    const std::vector<std::string> roomRead{"PROP #[one] SECURITY,encryption-policy"};
    CHECK(classic(":s CAP * LS :onyx/e2ee").send==std::vector<std::string>{"CAP END"});
    CHECK(!native.outbound("PrIvMsG #[one] :secret\r\n"));
    CHECK(!native.outbound("EDIT #[one] id :replacement\r\n"));
    CHECK(!native.outbound("REDACT #[one] id :reason\r\n"));
    classic(":s 001 me :Welcome");
    // A normal original-client PICS query is ahead of our policy query.
    CHECK(native.outbound("PROP #[one] PICS\r\n"));
    CHECK(classic(":me!i@h JOIN #[one]").send==std::vector<std::string>{"IRCX"});
    CHECK(classic(":s 800 me 1 0 0 512 :OID=visible").send==roomRead);
    CHECK(!classic(":s 818 me #[one] PICS :old").consumed);
    CHECK(!classic(":s 819 me #[one] :End").consumed);
    CHECK(!native.allows("#[one]"));
    CHECK(classic(":s 818 me #[one] SECURITY :e2ee=optional").consumed);
    CHECK(classic(":s 819 me #[one] :End").consumed);
    CHECK(native.outbound("DATA #[one] CCUDI1 :pose\r\n"));
    CHECK(!native.redact_content("@#[one]") && !native.redact_content("nick"));
    CHECK(native.redact_content("nick,@#unknown") && native.redact_content("+#unknown"));
    CHECK(classic("@batch=live :op!i@h PROP #[one] encryption-policy :required").send==roomRead);
    CHECK(!native.queued_allowed() && !native.outbound("PRIVMSG #[one] :held\r\n"));
    classic("@label=other :s 818 me #[one] SECURITY :e2ee=off");
    classic("@batch=live :s 819 me #[one] :End");
    CHECK(!native.allows("#[one]"));
    CHECK(classic(":s 818 me #[one] SECURITY :e2ee=optional").consumed);
    CHECK(classic(":s 819 me #[one] :End").consumed && native.allows("#[one]"));
    CHECK(!native.outbound("@tag NOTICE @#[one],#two :hidden\r\n"));
    CHECK(classic(":me!i@h JOIN #two").send==std::vector<std::string>{"PROP #two SECURITY,encryption-policy"});
    CHECK(classic(":op!i@h PROP #{one} encryption-policy :required").send==roomRead);
    CHECK(!native.allows("#[one]"));
    CHECK(classic(":s 818 me #[one] SECURITY :e2ee=off").consumed);
    CHECK(classic(":s 819 me #[one] :End").consumed);
    CHECK(native.allows("#[one]") && !native.allows("#two"));
    CHECK(native.outbound("PROP #[one] encryption-policy :required\r\n"));
    CHECK(!native.allows("#[one]"));
    CHECK(classic(":s 819 me #[one] :End").send==roomRead);
    classic("@batch=netsplit :me!i@h pArT #[one] :leaving");
    CHECK(!native.allows("#[one]"));
    classic("@label=other :me!i@h JOIN #[one]");
    CHECK(!native.allows("#[one]"));
    classic(":me!i@h JOIN #[one]");
    CHECK(classic(":s 818 me #[one] SECURITY :e2ee=off").consumed);
    CHECK(classic(":s 819 me #[one] :End").send==roomRead);
    CHECK(!native.allows("#[one]"));
    native.reset();
    CHECK(native.allows("#legacy"));

    ircv3::ChannelHistory bounded;
    for (int i = 0; i < 64; ++i)
        CHECK(bounded.receive(ircv3::parse("BATCH +b" + std::to_string(i) + " vendor/type").value()).kind == Kind::consumed);
    CHECK(bounded.receive(ircv3::parse("BATCH +overflow vendor/type").value()).kind == Kind::invalid);
    // Portable session transitions, independent of the Qt window.
    {
        using Kind = ircv3::Session::Change::Kind;
        ircv3::Session session;
        auto feed = [&](std::string_view wire) { return session.receive(ircv3::parse(wire).value()); };
        session.reset("Me[1]");
        CHECK(feed(":x!y@z JOIN #early").kind == Kind::none && !session.joined());
        CHECK(feed(":irc.test 001 Me[1] :Welcome").kind == Kind::registered && session.registered());
        CHECK(feed(":irc.test 001 Other :Again").kind == Kind::none && session.nick() == "Me[1]");
        CHECK(feed(":spoof 005 Me[1] CASEMAPPING=ascii :are supported").kind == Kind::none);
        CHECK(session.casemapping() == "rfc1459" && session.same("me{1}", "ME[1]") && session.same("a^", "A~"));
        auto joined = feed(":me{1}!u@h JOIN #Room[A]");
        CHECK(joined.kind == Kind::joined && joined.self && joined.changed && session.channel() == "#Room[A]");
        CHECK(feed(":me[1]!u@h JOIN #room{a}").kind == Kind::joined && !feed(":me[1]!u@h JOIN #room{a}").changed);
        CHECK(feed(":irc.test 353 Me[1] = #ROOM[A] :@Alice +bob!b@h ~Carol[x] me[1]").kind == Kind::members);
        CHECK(session.member("alice") && session.member("BOB") && session.member("carol{x}") && session.members().size() == 4);
        CHECK(feed(":irc.test 353 Me[1] = #other :Mallory").kind == Kind::none && !session.member("mallory"));
        auto arrival = feed(":Dave!d@h JOIN #room[a]");
        CHECK(arrival.kind == Kind::member_joined && arrival.who == "Dave" && session.member("dave"));
        CHECK(feed(":Eve!e@h JOIN #elsewhere").kind == Kind::none && !session.member("eve"));
        auto renamed = feed(":Alice!a@h NICK :Alicia");
        CHECK(renamed.kind == Kind::renamed && renamed.changed && !session.member("alice") && session.member("ALICIA"));
        auto self = feed(":ME[1]!u@h NICK Me2");
        CHECK(self.self && session.nick() == "Me2" && session.member("me2") && !session.member("me[1]"));
        auto quit = feed(":bob!b@h QUIT :bye");
        CHECK(quit.kind == Kind::quit && quit.changed && !session.member("bob"));
        CHECK(!feed(":stranger!s@h QUIT :bye").changed);
        auto part = feed(":Dave!d@h PART #ROOM[A] :later");
        CHECK(part.kind == Kind::member_left && part.changed && !part.self && session.joined());
        CHECK(feed(":op!o@h KICK #room[a]").kind == Kind::none);
        auto kicked = feed(":op!o@h KICK #room{a} me2 :out");
        CHECK(kicked.kind == Kind::left && kicked.self && !session.joined() && session.members().empty());
        CHECK(feed(":carol!c@h PART #room[a]").kind == Kind::none);
        // A reconnect starts from a clean state and adopts the server's casemapping.
        session.reset("Me");
        CHECK(!session.registered() && !session.joined() && session.casemapping() == "rfc1459");
        feed(":irc.test 001 Me :Welcome");
        feed(":irc.test 005 Me CASEMAPPING=ascii :are supported");
        CHECK(session.casemapping() == "ascii" && !session.same("a[", "A{") && session.same("ROOM", "room"));
        feed(":Me!u@h JOIN #r");
        feed(":irc.test 353 Me = #r :x[1] X{1}");
        CHECK(session.members().size() == 3);
        // *star is an Onyx member status on star; the others are not nicknames.
        CHECK(feed(":irc.test 353 Me = #r :bad,name *star #chan").members == std::vector<std::string>{"star"});
    }
}
