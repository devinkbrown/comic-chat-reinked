// SPDX-License-Identifier: MIT
// Scripting: the mIRC interpreter against a scripted server, and real Python,
// JavaScript, Java and Rust scripts when those languages are installed.
#include "../msl.h"
#include "../script_process.h"
#include "../scripting.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace comic_script;

static std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

static int failures = 0;
#define CHECK(condition)                                                                    \
    do {                                                                                    \
        if (!(condition)) {                                                                 \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures;                                                                     \
        }                                                                                   \
    } while (0)

static void checkEqual(const std::string& got, const std::string& wanted, int line) {
    if (got == wanted) return;
    std::fprintf(stderr, "%s:%d: got \"%s\", wanted \"%s\"\n", __FILE__, line, got.c_str(), wanted.c_str());
    ++failures;
}
#define CHECK_EQ(actual, expected) checkEqual((actual), (expected), __LINE__)

struct FakeHost : Host {
    std::vector<std::string> said, raws, echoes, commands;
    bool online = true;
    void say(const std::string& target, const std::string& text, bool action) override {
        said.push_back(target + (action ? " * " : " ") + text);
    }
    void notice(const std::string& target, const std::string& text) override { said.push_back("NOTICE " + target + " " + text); }
    void raw(const std::string& line) override { raws.push_back(line); }
    void echo(const std::string& text) override { echoes.push_back(text); }
    bool command(const std::string& line) override {
        commands.push_back(line);
        return line.rfind("/sysinfo", 0) == 0;
    }
    std::string me() const override { return "Tester"; }
    std::string network() const override { return "TestNet"; }
    std::string server() const override { return "irc.example"; }
    std::string activeChannel() const override { return "#room"; }
    bool connected() const override { return online; }
    std::vector<Member> members(const std::string&) const override { return {{"Bolo", "@"}, {"Lynnea", "+"}, {"Tester", ""}}; }
    std::string topic(const std::string&) const override { return "Lighthouse news"; }
    std::string clientVersion() const override { return "Comic Chat: Reinked test"; }
    std::string last() const { return said.empty() ? std::string() : said.back(); }
    bool saw(const std::string& line) const {
        for (const auto& s : said) if (s == line) return true;
        return false;
    }
    bool echoed(const std::string& part) const {
        for (const auto& s : echoes) if (s.find(part) != std::string::npos) return true;
        return false;
    }
};

static std::string from(const std::string& nick, const std::string& text) {
    return ":" + nick + "!u@" + nick + ".example PRIVMSG #room :" + text + "\r\n";
}

// A server line, then a tick: what scripts say about a line goes out after it.
static bool feed(Manager& scripts, const std::string& line) {
    const bool hidden = scripts.incoming(line);
    scripts.tick();
    return hidden;
}

static void wildcards() {
    CHECK(wildMatch("*hello*", "Say HELLO there"));
    CHECK(wildMatch("!add *", "!add 1 2"));
    CHECK(!wildMatch("!add *", "!added"));
    CHECK(wildMatch("? b", "a b"));
    CHECK(wildMatch("& is &", "this is fun"));
    CHECK(!wildMatch("& is", "is"));
    CHECK(!wildMatch("abc", "ABC", true));
    // A pathological pattern is still quick.
    CHECK(!wildMatch("*a*a*a*a*a*a*a*a*a*a*b", std::string(5000, 'a')));
}

static const char* mircScript = R"MRC(; test script
alias add return $calc($1 + $2)
alias -l secret return hidden
alias greet {
  var %who = $iif($1,$1,everyone)
  msg # Hello, %who $+ !
}
on *:TEXT:!add *:#:{ msg # $add($2,$3) $calc(2^3 + 10 % 4 * 2) $calc(7 // 2) }
on *:TEXT:!tok*:#:{ msg # $gettok(a.b.c,2,46) $numtok(a.b.c,46) $gettok(a.b.c,-1,46) $addtok(a.b,c,46) $deltok(a.b.c,2,46) $gettok(a.b.c.d,2-,46) $findtok(a.b.c,c,1,46) $sorttok(c b a,32) }
on *:TEXT:!str*:#:{
  msg # $upper($left(hello,2)) $right(world,-2) $mid(abcdef,2,3) $replace(Hello World,o,0) $len(abc) $str(ab,3) $chr(65) $asc(B) $strip($chr(3) $+ 4red) $pos(banana,an,2) $count(banana,a) $base(255,10,16) $round(3.14159,2)
}
on *:TEXT:!if*:#:{
  if ($2 isnum 1-10) { msg # small }
  elseif ($2 isnum) { msg # big }
  else { msg # word }
}
on *:TEXT:!loop:#:{
  var %i = 1, %out
  while (%i <= 5) {
    if (%i == 3) { inc %i | continue }
    %out = %out %i
    inc %i
  }
  msg # loop %out $secret
}
on *:TEXT:!set*:#:{ set %count $calc(%count + 1) | inc %count 2 | msg # count %count }
on ^*:TEXT:!hide*:#:{ haltdef }
on *:JOIN:#:{ if ($nick != $me) notice $nick Welcome to # $+ ! }
on *:NICK:{ echo -a $nick is now $newnick }
ctcp *:VERSION:*:{ ctcpreply $nick VERSION ScriptBot | halt }
raw 332:*:{ echo -a Topic: $3- }
on *:INPUT:#:{ if ($1 == !shout) { msg # $upper($2-) | halt } }
#grp off
on *:TEXT:!grp:#:{ msg # group on }
#grp end
on *:TEXT:!enable:#:{ .enable #grp }
on *:TEXT:!hash:#:{ hadd -m t k v | hinc t n 5 | msg # $hget(t,k) $hget(t,n) $hget(t,0).item }
on *:TEXT:!ini:#:{ writeini test.ini sec key value | msg # $readini(test.ini,sec,key) }
on *:TEXT:!esc*:#:{ msg # $2- }
on *:TEXT:!evil*:#:{ msg # $eval($2-,1) }
on *:TEXT:!timer:#:{ .timertest 1 0 msg # timer fired }
on *:TEXT:!badfile:#:{ write ../escape.txt nope }
on *:TEXT:!members:#:{ msg # $nick(#,0) $nick(#,1) $nick(#,1).pnick $iif(Bolo isop #,op,notop) $iif(Lynnea isvoice #,voice,novoice) $chan(#).topic }
on *:TEXT:!mask:#:{ msg # $mask(nick!~user@host.example.com,2) $mask(nick!~user@host.example.com,3) $address($nick,2) }
on *:TEXT:!goto:#:{
  var %n = 0
  :again
  inc %n
  if (%n < 3) goto again
  msg # goto %n
}
on *:TEXT:!cond*:#:{ if (($2 == a) && ($3 == b)) || ($2 == c) { msg # cond yes } | else msg # cond no }
on $*:TEXT:/^!rx (\w+)$/i:#:{ msg # rx $regml(1) }
on *:TEXT:!dyn*:#:{ set %score. $+ $nick 7 | msg # dyn %score. [ $+ [ $nick ] ] }
on *:TEXT:!loopforever:#:{ while (1) { noop } }
on *:SIGNAL:ping:{ msg #room pong $1- }
on *:TEXT:!signal:#:{ signal ping one two }
)MRC";

static void mircFlow(const fs::path& folder) {
    FakeHost host;
    {
        std::ofstream out(folder / "test.mrc", std::ios::binary);
        out << mircScript;
    }
    Manager scripts(host, utf8(folder));
    scripts.start();
    CHECK(fs::exists(folder / "comicchat.py") && fs::exists(folder / "comicchat.rs") && fs::exists(folder / "ComicChat.java"));
    const auto info = scripts.scripts();
    CHECK(info.size() == 1 && info[0].language == "mIRC" && info[0].running);
    for (const auto& e : host.echoes) std::fprintf(stderr, "echo during load: %s\n", e.c_str());
    CHECK(host.echoes.empty());

    auto said = [&](const std::string& text) {
        host.said.clear();
        feed(scripts, from("Bolo", text));
        return host.last();
    };
    CHECK_EQ(said("!add 2 3"), "#room 5 12 3");
    CHECK_EQ(said("!tok"), "#room b 3 c a.b.c a.c b.c.d 3 a b c");
    CHECK_EQ((scripts.input("//echo -a $right(world,-2) $right(world,3) $left(world,-2)"), host.echoes.back()), "rld rld wor");
    CHECK_EQ(said("!str"), "#room HE rld bcd Hell0 W0rld 3 ababab A 66 red 4 3 FF 3.14");
    CHECK_EQ(said("!if 5"), "#room small");
    CHECK_EQ(said("!if 50"), "#room big");
    CHECK_EQ(said("!if x"), "#room word");
    CHECK_EQ(said("!loop"), "#room loop 1 2 4 5 hidden");
    CHECK_EQ(said("!set"), "#room count 3");
    CHECK_EQ(said("!set"), "#room count 6");
    CHECK_EQ(said("!hash"), "#room v 5 2");
    CHECK_EQ(said("!ini"), "#room value");
    CHECK(fs::exists(folder / "data" / "test.ini"));
    CHECK_EQ(said("!members"), "#room 3 Bolo @Bolo op voice Lighthouse news");
    CHECK_EQ(said("!mask"), "#room *!*@host.example.com *!*user@*.example.com *!*@Bolo.example");
    CHECK_EQ(said("!goto"), "#room goto 3");
    CHECK_EQ(said("!cond a b"), "#room cond yes");
    CHECK_EQ(said("!cond c"), "#room cond yes");
    CHECK_EQ(said("!cond a x"), "#room cond no");
    CHECK_EQ(said("!rx Word"), "#room rx Word");
    CHECK_EQ(said("!dyn"), "#room dyn 7");
    // Text from the network is never run as script...
    CHECK_EQ(said("!esc $me $calc(1+1) | quit"), "#room $me $calc(1+1) | quit");
    // ...unless the script asks for it, as mIRC's $eval does.
    CHECK_EQ(said("!evil $me"), "#room $me");
    // Groups start off and are switched on by a script.
    CHECK(said("!grp").empty());
    said("!enable");
    CHECK_EQ(said("!grp"), "#room group on");
    // ^ handlers hide the line from the client.
    CHECK(feed(scripts, from("Bolo", "!hide this")));
    CHECK(!feed(scripts, from("Bolo", "something else")));
    // Joins, nick changes, CTCP and raw numerics.
    host.said.clear();
    feed(scripts, ":Lynnea!l@l.example JOIN #room\r\n");
    CHECK_EQ(host.last(), "NOTICE Lynnea Welcome to #room!");
    feed(scripts, ":Lynnea!l@l.example NICK :Lyn\r\n");
    CHECK(host.echoed("Lynnea is now Lyn"));
    host.raws.clear();
    CHECK(feed(scripts, ":Bolo!u@b PRIVMSG Tester :\x01VERSION\x01\r\n"));  // halted: the client does not answer too
    CHECK(!host.raws.empty() && host.raws.back() == "NOTICE Bolo :\x01VERSION ScriptBot\x01");
    feed(scripts, ":srv 332 Tester #room :The topic is here\r\n");
    CHECK(host.echoed("Topic: The topic is here"));
    // Timers.
    host.said.clear();
    feed(scripts, from("Bolo", "!timer"));
    for (int i = 0; i < 20 && host.said.empty(); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); scripts.tick(); }
    CHECK_EQ(host.last(), "#room timer fired");
    // Signals.
    CHECK_EQ(said("!signal"), "#room pong one two");
    // Files stay in the data folder.
    host.echoes.clear();
    said("!badfile");
    CHECK(host.echoed("data folder") && !fs::exists(folder / "escape.txt"));
    // An endless loop is stopped.
    host.echoes.clear();
    said("!loopforever");
    CHECK(host.echoed("too many steps"));
    // What the user types: on INPUT, aliases, // evaluation, script commands.
    host.said.clear();
    CHECK(scripts.input("!shout hey there"));
    CHECK_EQ(host.last(), "#room HEY THERE");
    CHECK(!scripts.input("just talking"));
    CHECK(scripts.input("/greet Bolo"));
    CHECK_EQ(host.last(), "#room Hello, Bolo!");
    CHECK(scripts.input("/greet"));
    CHECK_EQ(host.last(), "#room Hello, everyone!");
    host.echoes.clear();
    CHECK(scripts.input("//echo -a $calc(6*7) $upper(ok)"));
    CHECK(host.echoed("42 OK"));
    host.echoes.clear();
    CHECK(scripts.input("/echo $me"));  // one slash: not worked out
    CHECK(host.echoed("$me"));
    CHECK(!scripts.input("/join #other"));  // the client's own commands stay the client's
    // Scripts reach the client's commands, then the server.
    host.commands.clear();
    host.raws.clear();
    CHECK(scripts.input("//sysinfo cpu"));
    CHECK(!host.commands.empty() && host.commands.back() == "/sysinfo cpu" && host.raws.empty());
    CHECK(scripts.input("//whois Bolo"));
    CHECK(!host.raws.empty() && host.raws.back() == "WHOIS Bolo");
    // /script commands.
    host.echoes.clear();
    CHECK(scripts.input("/script list"));
    CHECK(host.echoed("test.mrc (mIRC): Running"));
    scripts.setEnabled("test.mrc", false);
    CHECK(said("!add 1 1").empty());
    scripts.setEnabled("test.mrc", true);
    CHECK_EQ(said("!add 1 1"), "#room 2 12 3");
    // Member lists and ranks come from the server's own lines.
    auto shown = [&](const std::string& line) {
        host.echoes.clear();
        scripts.input("//echo -a " + line);
        return host.echoes.empty() ? std::string() : host.echoes.back();
    };
    feed(scripts, ":srv 005 Tester PREFIX=(qaohv)~&@%+ CHANMODES=beI,k,l,imnst NETWORK=Lighthouse :are supported\r\n");
    feed(scripts, ":srv 353 Tester = #t :~@Ann +Bob Tester\r\n");
    feed(scripts, ":srv 366 Tester #t :End of /NAMES list.\r\n");
    CHECK_EQ(shown("$nick(#t,0) $iif(Ann isowner #t,owner,no) $iif(Ann isop #t,op,no) $iif(Bob isvoice #t,voice,no) $network"),
             "3 owner op voice Lighthouse");
    feed(scripts, ":Ann!a@h MODE #t +ok-v Bob secret Bob\r\n");
    feed(scripts, ":Bob!b@h NICK Rob\r\n");
    CHECK_EQ(shown("$iif(Rob isop #t,op,no) $iif(Rob isvoice #t,voice,no) $iif(Bob ison #t,bob,gone)"), "op no gone");
    feed(scripts, ":Ann!a@h TOPIC #t :Fresh paint\r\n");
    feed(scripts, ":Ann!a@h PART #t\r\n");
    CHECK_EQ(shown("$nick(#t,0) $chan(#t).topic"), "2 Fresh paint");
    // Variables persist.
    scripts.stop();
    std::ifstream vars(folder / "data" / "vars.ini");
    std::string all((std::istreambuf_iterator<char>(vars)), std::istreambuf_iterator<char>());
    CHECK(all.find("%count 6") != std::string::npos);
}

// A starter script in each installed language answers !hello and /hi.
static void processFlow(const fs::path& folder, const std::string& language, const char* program, int seconds) {
    if (findProgram(program).empty()) {
        std::printf("scripting: %s not installed, skipped\n", language.c_str());
        return;
    }
    FakeHost host;
    Manager scripts(host, utf8(folder));
    scripts.start();
    std::string error;
    const std::string file = scripts.create("hello" + language, language, error);
    CHECK(!file.empty());
    if (file.empty()) { std::fprintf(stderr, "%s\n", error.c_str()); return; }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    auto wait = [&](const std::function<bool()>& done) {
        while (std::chrono::steady_clock::now() < deadline) {
            scripts.tick();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };
    // The alias is registered once the script is running.
    const bool ready = wait([&] { return scripts.input("/hi there"); });
    CHECK(ready);
    CHECK(wait([&] { return host.saw("#room Hi there!"); }));
    feed(scripts, from("Bolo", "!hello"));
    CHECK(wait([&] { return host.saw("#room Hello, Bolo!"); }));
    if (!host.saw("#room Hello, Bolo!")) {
        for (const auto& line : scripts.log()) std::fprintf(stderr, "  %s\n", line.c_str());
        for (const auto& line : host.echoes) std::fprintf(stderr, "  echo: %s\n", line.c_str());
    }
    bool running = false;
    for (const auto& s : scripts.scripts()) if (s.name == file) running = s.running;
    CHECK(running);
    scripts.stop();
    CHECK(scripts.remove(file) && !fs::exists(folder / file));
    std::printf("scripting: %s script answered\n", language.c_str());
}

// The Windows client turns old macros into aliases like these (see
// v2.5-beta-1-modern/mfcscript.cpp); they must say exactly what the macro said.
static void convertedMacros(const fs::path& folder) {
    FakeHost host;
    {
        std::ofstream out(folder / "macros.mrc", std::ios::binary);
        out << "alias say_hi {\n"
               "  say Hello $1 $+ , welcome to $active $+ !\n"
               "  me waves\n"
               "}\n"
               "alias price {\n"
               "  say It costs $chr(36) $+ 5 $chr(124) 100 $+ $chr(37) $chr(123) $+ really $+ $chr(125)\n"
               "}\n";
    }
    Manager scripts(host, utf8(folder));
    scripts.start();
    CHECK(scripts.alias("say_hi Bolo"));
    CHECK(host.saw("#room Hello Bolo, welcome to #room!"));
    CHECK(host.saw("#room * waves"));
    CHECK(scripts.alias("price"));
    CHECK_EQ(host.last(), "#room It costs $5 | 100% {really}");
    CHECK(!scripts.alias("nosuchmacro"));
    scripts.stop();
    fs::remove(folder / "macros.mrc");
}

int main() {
    std::mt19937_64 random{std::random_device{}()};
    const fs::path folder = fs::temp_directory_path() / ("comic-scripts-" + std::to_string(random()));
    fs::create_directories(folder);
    wildcards();
    mircFlow(folder);
    fs::remove(folder / "test.mrc");
    convertedMacros(folder);
#ifdef _WIN32
    processFlow(folder, "Python", "python", 30);
#else
    processFlow(folder, "Python", "python3", 30);
#endif
    processFlow(folder, "JavaScript", "node", 30);
    processFlow(folder, "Java", "javac", 90);
    processFlow(folder, "Rust", "rustc", 120);
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("scripting: mIRC interpreter and process scripts passed\n");
    return 0;
}
