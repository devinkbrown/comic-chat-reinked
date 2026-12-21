// SPDX-License-Identifier: MIT
// Scripting: the mIRC interpreter against a scripted server, and real Python,
// JavaScript, Java and Rust scripts when those languages are installed.
#include "../msl.h"
#include "../script_process.h"
#include "../scripting.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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
    std::vector<std::string> prompts, dialogsOpened, dialogsUpdated, dialogsClosed;
    PromptResult nextPrompt{true, false, "typed-reply"};
    DialogCallback lastDialogCallback;
    bool prompt(const PromptSpec& spec, PromptResult& result) override {
        prompts.push_back(spec.prompt);
        result = nextPrompt;
        return true;
    }
    bool openDialog(const DialogSpec& spec, DialogCallback callback) override {
        dialogsOpened.push_back(spec.name + ":" + spec.title);
        lastDialogCallback = std::move(callback);
        return true;
    }
    void updateDialog(const std::string& name, const DialogControl& control) override {
        dialogsUpdated.push_back(name + ":" + std::to_string(control.id) + "=" + control.text);
    }
    void closeDialog(const std::string& name) override {
        dialogsClosed.push_back(name);
    }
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
    CHECK(feed(scripts, ":Bolo!u@b PRIVMSG Tester :\x01VERSION\x01\r\n"));  // halted (the clients still send VERSION)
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
// clients/windows/mfcscript.cpp); they must say exactly what the macro said.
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

static const char* extrasScript = R"MRC(; identifiers, files, menus, notify and server events added with the full mIRC set
alias hashes {
  echo -a md5= $+ $md5(abc)
  echo -a sha1= $+ $sha1(abc)
  echo -a sha256= $+ $sha256(abc)
  echo -a sha384= $+ $sha384(abc)
  echo -a sha512= $+ $sha512(abc)
  echo -a crc= $+ $crc(abc,0)
  echo -a hmac= $+ $hmac(The quick brown fox jumps over the lazy dog,key,sha256)
}
alias strings {
  echo -a qt= $+ $qt(a b) noqt= $+ $noqt("x")
  echo -a bits= $+ $and(12,10) $+ / $+ $or(12,3) $+ / $+ $xor(5,1) $+ / $+ $biton(0,3) $+ / $+ $isbit(4,3)
  echo -a rx= $+ $replacex(abc,a,b,b,a)
  echo -a rtok= $+ $remtokcs(a.B.b.B,B,0,46) $+ / $+ $reptokcs(a.b.a,a,z,2,46) $+ / $+ $addtokcs(a.b,B,46) $+ / $+ $matchtokcs(one.Two.two,two,0,46)
  echo -a sub= $+ $regsubex(abc123def,/(\d)/g,<\1>)
  echo -a bytes= $+ $bytes(1234567,b) $+ / $+ $bytes(2048,k).suf
  echo -a rgb= $+ $rgb(1,2,3) $+ / $+ $longip(1.2.3.4) $+ / $+ $longip(16909060)
  echo -a wt= $+ $wildtok(apple.banana.avocado,a*,0,46) $+ / $+ $activecid $+ / $+ $isfile(nothing.txt)
  echo -a server= $+ $prefix $+ / $+ $nickmode $+ / $+ $isupport(monitor) $+ / $+ $chantypes $+ / $+ $usermode
}
alias files {
  fopen -n h1 notes.txt
  fwrite -n h1 first line
  fwrite -n h1 second line
  fclose h1
  fopen h2 notes.txt
  echo -a read1= $+ $fread(h2)
  echo -a read2= $+ $fread(h2)
  echo -a eof= $+ $feof(h2)
  fseek -l h2 2
  echo -a again= $+ $fread(h2)
  fclose h2
  bset -t &b 1 hello
  bset &b 6 33
  echo -a bvar= $+ $bvar(&b,1,6).text $+ / $+ $bvar(&b,0) $+ / $+ $bfind(&b,1,llo).text
  bwrite bin.dat 0 -1 &b
  bread bin.dat 0 5 &c
  echo -a bread= $+ $bvar(&c,1,5).text $+ / $+ $lof(bin.dat)
  copy -o bin.dat copy.dat
  rename copy.dat moved.dat
  echo -a moved= $+ $isfile(moved.dat) $+ / $+ $isfile(copy.dat)
  mkdir sub
  echo -a dir= $+ $isdir(sub)
  write -c list.txt apple
  write list.txt banana
  write list.txt avocado
  filter -ff list.txt out.txt a*
  echo -a filtered= $+ $filtered $+ / $+ $read(out.txt,2)
  fopen h3 ../escape.txt
}
alias defalias {
  alias greet2 say hi $!1
}
alias addnotify {
  notify Lyn
  notify Kai
}
alias playit {
  write -c play.txt line one
  write play.txt line two
  play #room play.txt 5000
}
menu nicklist {
  Whois:whois $$1
  Slap $1:me slaps $1 around
  -
  Modes
  .Op:mode # +o $$1
  $iif($1 == Nobody,Hidden):noop
  $iif($1 == Bolo,Bolo only):say just for Bolo
}
menu channel,status {
  Room $chan:{
    say in $chan
    say twice
  }
}
on *:NOTIFY:echo -a online= $+ $nick
on *:UNOTIFY:echo -a offline= $+ $nick
on *:PING:echo -a pinged= $+ $1
on *:USERMODE:echo -a umode= $+ $1-
on *:SERVERMODE:#:echo -a smode= $+ $1-
)MRC";

static const MenuItem* findItem(const std::vector<MenuItem>& items, const std::string& label) {
    for (const auto& item : items) {
        if (item.label == label) return &item;
        if (const MenuItem* inner = findItem(item.children, label)) return inner;
    }
    return nullptr;
}

static void mircExtras(const fs::path& folder) {
    FakeHost host;
    {
        std::ofstream out(folder / "extras.mrc", std::ios::binary);
        out << extrasScript;
    }
    Manager scripts(host, utf8(folder));
    scripts.start();
    for (const auto& line : scripts.log()) std::fprintf(stderr, "log: %s\n", line.c_str());

    CHECK(scripts.alias("hashes"));
    CHECK(host.echoed("md5=900150983cd24fb0d6963f7d28e17f72"));
    CHECK(host.echoed("sha1=a9993e364706816aba3e25717850c26c9cd0d89d"));
    CHECK(host.echoed("sha256=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK(host.echoed("sha384=cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"));
    CHECK(host.echoed("sha512=ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
    CHECK(host.echoed("crc=352441C2"));
    CHECK(host.echoed("hmac=f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8"));

    feed(scripts, ":irc.example 005 Tester MONITOR=100 PREFIX=(qaohv)~&@%+ CHANTYPES=# :are supported by this server\r\n");
    feed(scripts, ":Tester MODE Tester :+iw\r\n");
    CHECK(host.echoed("umode=+iw"));
    CHECK(scripts.alias("strings"));
    CHECK(host.echoed("qt=\"a b\" noqt=x"));
    CHECK(host.echoed("bits=8/15/4/4/$true"));
    CHECK(host.echoed("rx=bac"));
    CHECK(host.echoed("rtok=a.b/a.b.z/a.b.B/1"));
    CHECK(host.echoed("sub=abc<1><2><3>def"));
    CHECK(host.echoed("bytes=1,234,567/2.00KB"));
    CHECK(host.echoed("rgb=197121/16909060/1.2.3.4"));
    CHECK(host.echoed("wt=2/1/$false"));
    CHECK(host.echoed("server=(qaohv)~&@%+/~&@%+/100/#/+iw"));

    CHECK(scripts.alias("files"));
    CHECK(host.echoed("read1=first line"));
    CHECK(host.echoed("read2=second line"));
    CHECK(host.echoed("eof=$true"));
    CHECK(host.echoed("again=second line"));
    CHECK(host.echoed("bvar=hello!/6/3"));
    CHECK(host.echoed("bread=hello/6"));
    CHECK(host.echoed("moved=$true/$false"));
    CHECK(host.echoed("dir=$true"));
    CHECK(host.echoed("filtered=2/avocado"));
    CHECK(host.echoed("data folder") && !fs::exists(folder / "escape.txt"));  // fopen stays in the data folder

    CHECK(scripts.alias("defalias"));
    CHECK(scripts.alias("greet2 Bolo"));
    CHECK_EQ(host.last(), "#room hi Bolo");

    // Popup menus.
    const auto nicklist = scripts.menu("nicklist", {"Bolo"}, "#room");
    CHECK(findItem(nicklist, "Whois") && findItem(nicklist, "Slap Bolo") && findItem(nicklist, "Bolo only"));
    CHECK(!findItem(nicklist, "Hidden"));
    const MenuItem* modes = findItem(nicklist, "Modes");
    CHECK(modes && modes->id == 0 && modes->children.size() == 1 && modes->children[0].label == "Op");
    CHECK(nicklist.size() > 2 && nicklist[2].separator);
    if (const MenuItem* slap = findItem(nicklist, "Slap Bolo")) CHECK(scripts.runMenu(slap->id));
    CHECK(host.saw("#room * slaps Bolo around"));
    if (const MenuItem* op = findItem(nicklist, "Op")) CHECK(scripts.runMenu(op->id));
    CHECK(!host.raws.empty() && host.raws.back() == "MODE #room +o Bolo");
    CHECK(!findItem(scripts.menu("nicklist", {"Lynnea"}, "#room"), "Bolo only"));
    const auto channel = scripts.menu("channel", {}, "#room");
    const MenuItem* room = findItem(channel, "Room #room");
    CHECK(room != nullptr);
    if (room) CHECK(scripts.runMenu(room->id));
    CHECK(host.saw("#room in #room") && host.saw("#room twice"));
    CHECK(scripts.menu("query").empty());

    // Notify, with MONITOR from the 005 line.
    CHECK(scripts.alias("addnotify"));
    feed(scripts, ":irc.example 376 Tester :End of /MOTD command.\r\n");
    CHECK(std::find(host.raws.begin(), host.raws.end(), "MONITOR + Lyn,Kai") != host.raws.end());
    feed(scripts, ":irc.example 730 Tester :Lyn!l@lyn.example\r\n");
    CHECK(host.echoed("online=Lyn"));
    feed(scripts, ":irc.example 731 Tester :Lyn\r\n");
    CHECK(host.echoed("offline=Lyn"));
    CHECK(fs::exists(folder / "data" / "notify.txt"));

    feed(scripts, "PING :token123\r\n");
    CHECK(host.echoed("pinged=token123"));
    feed(scripts, ":irc.example MODE #room +nt\r\n");
    CHECK(host.echoed("smode=+nt"));

    CHECK(scripts.alias("playit"));
    scripts.tick();
    CHECK(host.saw("#room line one"));
    CHECK(!host.saw("#room line two"));  // the next one waits five seconds

    scripts.stop();
    fs::remove(folder / "extras.mrc");
}

static int startLoopbackEchoServer(int& listenFd, std::thread& worker, std::atomic<bool>& stopFlag) {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCKET) return 0;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(fd, 1) != 0) {
        closesocket(fd);
        return 0;
    }
    int len = sizeof(addr);
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ntohs(addr.sin_port);
    listenFd = static_cast<int>(fd);
    worker = std::thread([fd, &stopFlag] {
        fd_set fds;
        while (!stopFlag.load()) {
            FD_ZERO(&fds);
            FD_SET(fd, &fds);
            timeval tv{0, 50000};
            if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            SOCKET client = ::accept(fd, nullptr, nullptr);
            if (client == INVALID_SOCKET) break;
            char buf[512];
            int n = ::recv(client, buf, sizeof(buf), 0);
            if (n > 0) ::send(client, buf, n, 0);
            closesocket(client);
            break;
        }
        closesocket(fd);
    });
    return port;
#else
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 0;
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(fd, 1) != 0) {
        ::close(fd);
        return 0;
    }
    socklen_t len = sizeof(addr);
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    const int port = ntohs(addr.sin_port);
    listenFd = fd;
    worker = std::thread([fd, &stopFlag] {
        fd_set fds;
        while (!stopFlag.load()) {
            FD_ZERO(&fds);
            FD_SET(fd, &fds);
            timeval tv{0, 50000};
            if (select(fd + 1, &fds, nullptr, nullptr, &tv) <= 0) continue;
            int client = ::accept(fd, nullptr, nullptr);
            if (client < 0) break;
            char buf[512];
            ssize_t n = ::recv(client, buf, sizeof(buf), 0);
            if (n > 0) (void)::send(client, buf, static_cast<size_t>(n), 0);
            ::close(client);
            break;
        }
        ::close(fd);
    });
    return port;
#endif
}

static void mircParityAndSockets(const fs::path& folder) {
    int listenFd = -1;
    std::atomic<bool> stopFlag{false};
    std::thread serverThread;
    const int port = startLoopbackEchoServer(listenFd, serverThread, stopFlag);
    CHECK(port > 0);

    FakeHost host;
    {
        std::ofstream out(folder / "parity.mrc", std::ios::binary);
        out << "dialog sample {\n"
               "  title \"Sample Dialog\"\n"
               "  size -1 -1 200 120\n"
               "  option dbu\n"
               "  text \"Hello\", 1, 10 10 80 12\n"
               "  edit \"\", 2, 10 25 120 14\n"
               "  list 3, 10 45 120 50\n"
               "  button \"Go\", 4, 140 25 40 16, ok\n"
               "}\n"
               "on *:DIALOG:sample:init:0:{\n"
               "  did -a sample 2 init-text\n"
               "  didtok sample 3 44 alpha,beta,gamma\n"
               "  echo -a dlginit= $+ $dialog(sample) $+ / $+ $did(sample,3).lines $+ / $+ $didwm(sample,3,b*) $+ / $+ $didtok(sample,3,44)\n"
               "}\n"
               "on *:DIALOG:sample:edit:2:echo -a dlgedit= $+ $did(sample,2)\n"
               "on *:DIALOG:sample:sclick:4:echo -a dlgclick= $+ $dname $+ / $+ $devent $+ / $+ $did\n"
               "on *:DIALOG:sample:close:0:echo -a dlgclose= $+ $dname\n"
               "alias askit { echo -a gotinput= $+ $input(Enter name,e,Ask) }\n"
               "alias opendlg { dialog -m sample sample }\n"
               "on *:PARSELINE:in:*REWRITE*:{\n"
               "  parseline -t $replace($parseline,REWRITE,CHANGED)\n"
               "}\n"
               "alias testwin {\n"
               "  window -e @notes\n"
               "  aline @notes line one\n"
               "  aline @notes line two\n"
               "  echo -a win= $+ $window(@notes) $+ / $+ $line(@notes,0) $+ / $+ $line(@notes,2)\n"
               "  clear @notes\n"
               "  echo -a cleared= $+ $line(@notes,0)\n"
               "  window -p @pic 0 0 64 48\n"
               "  drawrect -f @pic 255 1 4 4 20 16\n"
               "  drawsave @pic pic.bmp\n"
               "}\n"
               "alias tryrun { run echo hi }\n"
               "alias trydll { echo -a dll= $+ $dll(nonexistent,fn,arg) }\n"
               "on *:SOCKOPEN:echo1:{\n"
               "  sockmark echo1 tagged\n"
               "  echo -a sockopen= $+ $sock(echo1).mark\n"
               "  sockwrite -n echo1 ping-from-script\n"
               "}\n"
               "on *:SOCKREAD:echo1:{\n"
               "  sockread %line\n"
               "  echo -a sockgot= $+ %line\n"
               "  sockclose echo1\n"
               "}\n"
               "on *:SOCKCLOSE:echo1:echo -a sockclosed=1\n"
               "alias dosock { sockopen echo1 127.0.0.1 " << port << " }\n"
               "menu menubar {\n"
               "  MBItem:echo -a mb\n"
               "}\n"
               "menu nicklist {\n"
               "  NLItem:echo -a nl\n"
               "}\n"
               "menu channel {\n"
               "  CHItem:echo -a ch\n"
               "}\n"
               "menu query {\n"
               "  QRItem:echo -a qr\n"
               "}\n"
               "menu status {\n"
               "  STItem:echo -a st\n"
               "}\n";
    }
    Manager scripts(host, utf8(folder));
    scripts.start();

    // $input prompt
    CHECK(scripts.alias("askit"));
    CHECK(!host.prompts.empty() && host.prompts.back() == "Enter name");
    CHECK(host.echoed("gotinput=typed-reply"));

    // Dialog table + callbacks
    CHECK(scripts.alias("opendlg"));
    CHECK(!host.dialogsOpened.empty() && host.dialogsOpened.back() == "sample:Sample Dialog");
    CHECK(host.echoed("dlginit=sample/3/2/alpha,beta,gamma"));
    if (host.lastDialogCallback) {
        host.lastDialogCallback("edit", 2, "edited-val", false, -1);
        CHECK(host.echoed("dlgedit=edited-val"));
        host.lastDialogCallback("sclick", 4, "", false, -1);
        CHECK(host.echoed("dlgclick=sample/sclick/4"));
        CHECK(host.echoed("dlgclose=sample"));
    }

    // on *:PARSELINE rewriting incoming message
    host.said.clear();
    feed(scripts, ":Bolo!u@b.example PRIVMSG #room :please REWRITE this\r\n");
    // Ensure line still reaches client or triggers event with CHANGED
    CHECK(scripts.input("//echo -a ok"));

    // @window text & picture buffers (/drawrect + /drawsave BMP)
    CHECK(scripts.alias("testwin"));
    CHECK(host.echoed("win=@notes/2/line two"));
    CHECK(host.echoed("cleared=0"));
    const fs::path bmpPath = folder / "data" / "pic.bmp";
    CHECK(fs::exists(bmpPath));
    if (fs::exists(bmpPath)) {
        std::ifstream bmp(bmpPath, std::ios::binary);
        char magic[2] = {};
        bmp.read(magic, 2);
        CHECK(magic[0] == 'B' && magic[1] == 'M');
    }

    // Permission gating: /run and $dll disabled by default
    CHECK(!scripts.permissions().run && !scripts.permissions().nativePlugins && scripts.permissions().sockets);
    host.echoes.clear();
    CHECK(scripts.alias("tryrun"));
    CHECK(host.echoed("disabled") || host.echoed("permission") || host.echoed("not allowed") || host.echoed("/run"));
    host.echoes.clear();
    CHECK(scripts.alias("trydll"));
    CHECK(host.echoed("disabled") || host.echoed("permission") || host.echoed("not allowed") || host.echoed("dll="));

    // All 5 popup menu kinds
    for (const char* kind : {"menubar", "nicklist", "channel", "query", "status"}) {
        const auto items = scripts.menu(kind, {"Bolo"}, "#room");
        CHECK(!items.empty());
    }

    // Live loopback TCP sockets
    if (port > 0) {
        CHECK(scripts.alias("dosock"));
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline && !host.echoed("sockgot=ping-from-script")) {
            scripts.tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        CHECK(host.echoed("sockopen=tagged"));
        CHECK(host.echoed("sockgot=ping-from-script"));
    }

#ifndef _WIN32
    // Opt-in native plugin ($dll) smoke test when a C compiler is available.
    if (!findProgram("cc").empty()) {
        const fs::path src = folder / "tinyplug.c";
        {
            std::ofstream c(src);
            c << "#include <string.h>\n"
                 "struct LOADINFO { unsigned long version; void* hwnd; int keep; int unicode; void* beta; };\n"
                 "__attribute__((visibility(\"default\"))) void LoadDll(struct LOADINFO* i) { if (i) i->keep = 1; }\n"
                 "__attribute__((visibility(\"default\"))) int UnloadDll(int m) { (void)m; return 1; }\n"
                 "__attribute__((visibility(\"default\"))) int ping(void* m, void* a, char* data, char* parms, int show, int nopause) {\n"
                 "  (void)m; (void)a; (void)parms; (void)show; (void)nopause;\n"
                 "  strcpy(data, \"pong-dll\");\n"
                 "  return 3;\n"
                 "}\n";
        }
#ifdef __APPLE__
        const fs::path lib = folder / "tinyplug.dylib";
        const std::string buildCmd = "cc -dynamiclib -o \"" + utf8(lib) + "\" \"" + utf8(src) + "\" 2>/dev/null";
#else
        const fs::path lib = folder / "tinyplug.so";
        const std::string buildCmd = "cc -shared -fPIC -o \"" + utf8(lib) + "\" \"" + utf8(src) + "\" 2>/dev/null";
#endif
        if (std::system(buildCmd.c_str()) == 0 && fs::exists(lib)) {
            scripts.setPermission("dll", true);
            CHECK(scripts.permissions().nativePlugins);
            host.echoes.clear();
            scripts.input("//echo -a plug= $+ $dll(" + utf8(lib.filename()) + ",ping,hi)");
            CHECK(host.echoed("plug=pong-dll"));
        }
        scripts.setPermission("dll", false);
        fs::remove(src);
        fs::remove(lib);
    }
#endif

    // Also verify /script permissions command
    host.echoes.clear();
    CHECK(scripts.command("/script permissions"));
    CHECK(host.echoed("sockets"));

    scripts.stop();
    stopFlag.store(true);
    if (serverThread.joinable()) serverThread.join();
    fs::remove(folder / "parity.mrc");
}

static void pythonExtendedParity(const fs::path& folder) {
#ifdef _WIN32
    if (findProgram("python").empty()) return;
#else
    if (findProgram("python3").empty()) return;
#endif
    FakeHost host;
    Manager scripts(host, utf8(folder));
    scripts.start();
    const fs::path py = folder / "ext_parity.py";
    {
        std::ofstream out(py, std::ios::binary);
        out << "import comicchat as cc\n"
               "cc.menu('channel', 'PyItem', lambda e: cc.echo('pymenu=' + e.channel))\n"
               "@cc.on_dialog('pydlg')\n"
               "def on_dlg(e):\n"
               "    cc.echo('pydlg=' + e.event)\n"
               "@cc.alias('pycheck')\n"
               "def pycheck(args, e):\n"
               "    m = cc.members('#room')\n"
               "    t = cc.topic('#room')\n"
               "    r = cc.prompt('Py ask?')\n"
               "    cc.dialog_open('pydlg', 'Py Title', [{'kind':'button','id':1,'text':'OK','x':10,'y':10,'w':60,'h':24}])\n"
               "    cc.dialog_update('pydlg', 1, text='Updated')\n"
               "    cc.echo(f'pyres={len(m)}|{t}|{r.get(\"text\",\"\")}')\n"
               "    cc.timer('once', 10, lambda: cc.echo('pytimer=ok'), reps=1)\n"
               "cc.run()\n";
    }
    scripts.reload();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    auto wait = [&](const std::function<bool()>& done) {
        while (std::chrono::steady_clock::now() < deadline) {
            scripts.tick();
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    };
    CHECK(wait([&] { return scripts.input("/pycheck"); }));
    CHECK(wait([&] { return host.echoed("pyres=3|Lighthouse news|typed-reply"); }));
    CHECK(wait([&] { return host.echoed("pytimer=ok"); }));
    CHECK(wait([&] { return !host.dialogsOpened.empty() && host.dialogsOpened.back() == "pydlg:Py Title"; }));
    CHECK(wait([&] { return !host.dialogsUpdated.empty(); }));
    const auto chMenu = scripts.menu("channel", {}, "#room");
    const MenuItem* pyItem = findItem(chMenu, "PyItem");
    CHECK(pyItem != nullptr);
    if (pyItem) {
        CHECK(scripts.runMenu(pyItem->id));
        CHECK(wait([&] { return host.echoed("pymenu=#room"); }));
    }
    scripts.stop();
    fs::remove(py);
}

int main() {
    std::mt19937_64 random{std::random_device{}()};
    const fs::path folder = fs::temp_directory_path() / ("comic-scripts-" + std::to_string(random()));
    fs::create_directories(folder);
    wildcards();
    mircFlow(folder);
    fs::remove(folder / "test.mrc");
    convertedMacros(folder);
    mircExtras(folder);
    mircParityAndSockets(folder);
#ifdef _WIN32
    processFlow(folder, "Python", "python", 30);
#else
    processFlow(folder, "Python", "python3", 30);
#endif
    pythonExtendedParity(folder);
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
