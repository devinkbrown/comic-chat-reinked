// SPDX-License-Identifier: MIT
#include "scripting.h"

#include "ircv3.h"
#include "msl.h"
#include "script_api.h"
#include "script_process.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace comic_script {

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}
fs::path pathOf(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string lowered(std::string text) {
    for (char& c : text) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return text;
}

std::string uppered(std::string text) {
    for (char& c : text) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return text;
}

bool same(const std::string& a, const std::string& b) { return lowered(a) == lowered(b); }

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string languageOf(const std::string& file) {
    const std::string ext = lowered(utf8(pathOf(file).extension()));
    if (ext == ".mrc" || ext == ".ini") return "mIRC";
    if (ext == ".py") return "Python";
    if (ext == ".js" || ext == ".cjs") return "JavaScript";
    if (ext == ".java") return "Java";
    if (ext == ".rs") return "Rust";
    return {};
}

std::string extensionOf(const std::string& language) {
    if (language == "mIRC") return ".mrc";
    if (language == "Python") return ".py";
    if (language == "JavaScript") return ".js";
    if (language == "Java") return ".java";
    if (language == "Rust") return ".rs";
    return {};
}

bool isLibrary(const std::string& file) {
    return file == "comicchat.py" || file == "comicchat.js" || file == "ComicChat.java" || file == "comicchat.rs" ||
           file == "vars.ini";
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

// ------------------------------------------------------------------ JSON

std::string quote(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            } else {
                out += char(c);
            }
        }
    }
    return out + "\"";
}

// A flat JSON object: string, number and true/false values (as text).
bool parseObject(const std::string& s, std::map<std::string, std::string>& out) {
    size_t at = 0;
    auto space = [&] { while (at < s.size() && (s[at] == ' ' || s[at] == '\t' || s[at] == '\r' || s[at] == '\n')) ++at; };
    auto string = [&](std::string& into) -> bool {
        if (at >= s.size() || s[at] != '"') return false;
        ++at;
        while (at < s.size()) {
            const char c = s[at++];
            if (c == '"') return true;
            if (c != '\\') { into += c; continue; }
            if (at >= s.size()) return false;
            const char e = s[at++];
            if (e == 'n') into += '\n';
            else if (e == 'r') into += '\r';
            else if (e == 't') into += '\t';
            else if (e == 'b') into += '\b';
            else if (e == 'f') into += '\f';
            else if (e == 'u') {
                if (at + 4 > s.size()) return false;
                unsigned long code = std::strtoul(s.substr(at, 4).c_str(), nullptr, 16);
                at += 4;
                if (code >= 0xD800 && code < 0xDC00 && at + 6 <= s.size() && s[at] == '\\' && s[at + 1] == 'u') {
                    const unsigned long low = std::strtoul(s.substr(at + 2, 4).c_str(), nullptr, 16);
                    at += 6;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                if (code < 0x80) into += char(code);
                else if (code < 0x800) { into += char(0xC0 | (code >> 6)); into += char(0x80 | (code & 0x3F)); }
                else if (code < 0x10000) { into += char(0xE0 | (code >> 12)); into += char(0x80 | ((code >> 6) & 0x3F)); into += char(0x80 | (code & 0x3F)); }
                else { into += char(0xF0 | (code >> 18)); into += char(0x80 | ((code >> 12) & 0x3F)); into += char(0x80 | ((code >> 6) & 0x3F)); into += char(0x80 | (code & 0x3F)); }
            } else into += e;
        }
        return false;
    };
    space();
    if (at >= s.size() || s[at] != '{') return false;
    ++at;
    for (;;) {
        space();
        if (at < s.size() && s[at] == '}') return true;
        std::string key, value;
        if (!string(key)) return false;
        space();
        if (at >= s.size() || s[at] != ':') return false;
        ++at;
        space();
        if (at < s.size() && s[at] == '"') {
            if (!string(value)) return false;
        } else if (at < s.size() && (s[at] == '[' || s[at] == '{')) {
            int depth = 0;  // skipped: no command takes a list
            bool inString = false;
            for (; at < s.size(); ++at) {
                const char c = s[at];
                if (inString) { if (c == '\\') ++at; else if (c == '"') inString = false; continue; }
                if (c == '"') inString = true;
                else if (c == '[' || c == '{') ++depth;
                else if ((c == ']' || c == '}') && --depth == 0) { ++at; break; }
            }
        } else {
            const size_t start = at;
            while (at < s.size() && s[at] != ',' && s[at] != '}') ++at;
            value = s.substr(start, at - start);
            while (!value.empty() && value.back() == ' ') value.pop_back();
        }
        out[key] = value;
        space();
        if (at < s.size() && s[at] == ',') { ++at; continue; }
        return at < s.size() && s[at] == '}';
    }
}

// ------------------------------------------------------------------ process scripts

struct ProcessScript {
    std::string name;
    std::string language;
    ScriptProcess process;
    enum State { Stopped, Compiling, Running, Failed } state = Stopped;
    std::string status = "Stopped";
    std::vector<std::string> runArgv;
    std::vector<std::string> aliases;
    std::vector<std::string> compileErrors;
    int linesThisSecond = 0;
    long long secondStart = 0;
};


// Every client's member list differs, so scripts keep their own from the
// server's lines: who is in each room with which ranks (multi-prefix NAMES,
// JOIN, MODE, NICK, PART, KICK, QUIT), and each room's topic. Everything else
// goes to the client.
class RoomTracker final : public Host {
public:
    explicit RoomTracker(Host& host) : host_(host) {}

    // While a server line is handled, scripts run before the client shows it
    // (so a ^ handler can hide it); what they say then is held and released
    // on the next tick, so replies appear after the line that caused them.
    void say(const std::string& t, const std::string& text, bool action) override {
        if (holding) held_.push_back([=, this] { host_.say(t, text, action); });
        else host_.say(t, text, action);
    }
    void notice(const std::string& t, const std::string& text) override {
        if (holding) held_.push_back([=, this] { host_.notice(t, text); });
        else host_.notice(t, text);
    }
    void raw(const std::string& line) override {
        if (holding) held_.push_back([=, this] { host_.raw(line); });
        else host_.raw(line);
    }
    void echo(const std::string& text) override {
        if (holding) held_.push_back([=, this] { host_.echo(text); });
        else host_.echo(text);
    }
    bool holding = false;
    void release() {
        if (held_.empty()) return;
        auto due = std::move(held_);
        held_.clear();
        for (auto& action : due) action();
    }
    bool command(const std::string& line) override { return host_.command(line); }
    std::string me() const override { return host_.me(); }
    std::string network() const override { return network_.empty() ? host_.network() : network_; }
    std::string server() const override { return host_.server(); }
    std::string activeChannel() const override { return host_.activeChannel(); }
    bool connected() const override { return host_.connected(); }
    std::string clientVersion() const override { return host_.clientVersion(); }

    std::vector<Member> members(const std::string& channel) const override {
        const auto room = rooms_.find(lowered(channel));
        if (room == rooms_.end()) return host_.members(channel);
        std::vector<Member> out;
        out.reserve(room->second.size());
        for (const auto& [key, member] : room->second) out.push_back(member);
        return out;
    }
    std::string topic(const std::string& channel) const override {
        const auto found = topics_.find(lowered(channel));
        return found == topics_.end() ? host_.topic(channel) : found->second;
    }

    bool takesArgument(char mode, bool adding) const {
        if (modes_.find(mode) != std::string::npos) return true;  // ranks
        if (listModes_.find(mode) != std::string::npos || alwaysArgument_.find(mode) != std::string::npos) return true;
        return adding && setArgument_.find(mode) != std::string::npos;
    }

    void before(const ircv3::Message& m) {
        const std::string command = uppered(m.command);
        const auto& p = m.parameters;
        const std::string nick = m.prefix.substr(0, m.prefix.find_first_of("!@"));
        if (command == "001") { rooms_.clear(); topics_.clear(); pending_.clear(); }
        else if (command == "005") {
            for (size_t k = 1; k + 1 < p.size(); ++k) {
                const std::string& token = p[k];
                if (token.rfind("PREFIX=(", 0) == 0) {
                    const size_t close = token.find(')');
                    if (close != std::string::npos) { modes_ = token.substr(8, close - 8); symbols_ = token.substr(close + 1); }
                } else if (token.rfind("CHANMODES=", 0) == 0) {
                    std::vector<std::string> kinds(4);
                    size_t field = 0;
                    for (char c : token.substr(10)) {
                        if (c == ',') { if (++field >= 4) break; continue; }
                        kinds[field] += c;
                    }
                    listModes_ = kinds[0]; alwaysArgument_ = kinds[1]; setArgument_ = kinds[2];
                } else if (token.rfind("NETWORK=", 0) == 0) network_ = token.substr(8);
            }
        } else if (command == "353" && p.size() >= 4) {
            // Names arrive between 353s and the closing 366; a fresh list replaces the old.
            auto& fresh = pending_[lowered(p[2])];
            std::string_view names = p[3];
            while (!names.empty()) {
                const size_t space = names.find(' ');
                std::string entry(names.substr(0, space));
                names = space == std::string_view::npos ? std::string_view() : names.substr(space + 1);
                if (entry.empty()) continue;
                size_t at = 0;
                while (at < entry.size() && symbols_.find(entry[at]) != std::string::npos) ++at;
                Member member{entry.substr(at, entry.find('!', at) - at), entry.substr(0, at)};
                fresh[lowered(member.nick)] = member;
            }
        } else if (command == "366" && p.size() >= 2) {
            const auto found = pending_.find(lowered(p[1]));
            if (found != pending_.end()) { rooms_[found->first] = std::move(found->second); pending_.erase(found); }
        } else if (command == "JOIN" && !p.empty() && !nick.empty()) {
            if (same(nick, host_.me())) rooms_[lowered(p[0])].clear();
            rooms_[lowered(p[0])][lowered(nick)] = Member{nick, ""};
        } else if (command == "NICK" && !p.empty()) {
            for (auto& [room, list] : rooms_) {
                const auto found = list.find(lowered(nick));
                if (found == list.end()) continue;
                Member member = found->second;
                member.nick = p[0];
                list.erase(found);
                list[lowered(p[0])] = member;
            }
        } else if ((command == "332" && p.size() >= 3) || (command == "TOPIC" && p.size() >= 2)) {
            const size_t channel = command == "332" ? 1 : 0;
            topics_[lowered(p[channel])] = p[channel + 1];
        } else if (command == "331" && p.size() >= 2) {
            topics_.erase(lowered(p[1]));
        } else if (command == "MODE" && p.size() >= 2) {
            const auto room = rooms_.find(lowered(p[0]));
            if (room == rooms_.end()) return;
            bool adding = true;
            size_t next = 2;
            for (char mode : p[1]) {
                if (mode == '+' || mode == '-') { adding = mode == '+'; continue; }
                if (!takesArgument(mode, adding) || next >= p.size()) continue;
                const std::string& argument = p[next++];
                const size_t rank = modes_.find(mode);
                if (rank == std::string::npos || rank >= symbols_.size()) continue;
                const auto member = room->second.find(lowered(argument));
                if (member == room->second.end()) continue;
                std::string& prefixes = member->second.prefixes;
                const char symbol = symbols_[rank];
                const size_t had = prefixes.find(symbol);
                if (!adding) { if (had != std::string::npos) prefixes.erase(had, 1); continue; }
                if (had != std::string::npos) continue;
                prefixes += symbol;
                // Highest rank first, the way multi-prefix NAMES lists them.
                std::sort(prefixes.begin(), prefixes.end(), [this](char a, char b) { return symbols_.find(a) < symbols_.find(b); });
            }
        }
    }

    void after(const ircv3::Message& m) {
        const std::string command = uppered(m.command);
        const auto& p = m.parameters;
        const std::string nick = m.prefix.substr(0, m.prefix.find_first_of("!@"));
        auto leave = [this](const std::string& channel, const std::string& who) {
            if (same(who, host_.me())) { rooms_.erase(lowered(channel)); topics_.erase(lowered(channel)); return; }
            const auto room = rooms_.find(lowered(channel));
            if (room != rooms_.end()) room->second.erase(lowered(who));
        };
        if (command == "PART" && !p.empty()) leave(p[0], nick);
        else if (command == "KICK" && p.size() >= 2) leave(p[0], p[1]);
        else if (command == "QUIT")
            for (auto& [room, list] : rooms_) list.erase(lowered(nick));
    }

private:
    using Room = std::map<std::string, Member>;  // folded nick -> member
    Host& host_;
    std::vector<std::function<void()>> held_;
    std::map<std::string, Room> rooms_, pending_;
    std::map<std::string, std::string> topics_;
    std::string modes_ = "ov", symbols_ = "@+";
    std::string listModes_ = "beI", alwaysArgument_ = "k", setArgument_ = "l";
    std::string network_;
};

} // namespace

std::vector<std::string> languages() { return {"mIRC", "Python", "JavaScript", "Java", "Rust"}; }

struct Manager::Impl {
    Host& host;
    RoomTracker rooms;  // the host, plus member ranks and topics from the server
    std::string folderText;
    fs::path folder;
    MircEngine engine;
    std::map<std::string, std::unique_ptr<ProcessScript>> processes;
    std::map<std::string, std::string> mircStatus;  // mIRC scripts: "Running" or the problems
    std::set<std::string> disabled;
    std::deque<std::string> logLines;
    bool started = false;

    Impl(Host& h, std::string f)
        : host(h), rooms(h), folderText(std::move(f)), folder(pathOf(folderText)), engine(rooms, utf8((pathOf(folderText) / "data"))) {}

    void note(const std::string& line, bool show) {
        logLines.push_back(line);
        while (logLines.size() > 500) logLines.pop_front();
        if (show) host.echo(line);
    }

    void writeLibraries() {
        std::error_code ignored;
        fs::create_directories(folder, ignored);
        const std::pair<const char*, const char*> libraries[] = {
            {"comicchat.py", pythonLibrary}, {"comicchat.js", javascriptLibrary},
            {"ComicChat.java", javaLibrary}, {"comicchat.rs", rustLibrary}};
        for (const auto& lib : libraries) {
            const fs::path path = folder / lib.first;
            if (fs::exists(path, ignored) && readFile(path) == lib.second) continue;
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << lib.second;
        }
    }

    void readDisabled() {
        disabled.clear();
        std::ifstream in(folder / ".disabled");
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) disabled.insert(line);
        }
    }

    void writeDisabled() {
        std::error_code ignored;
        fs::create_directories(folder, ignored);
        std::ofstream out(folder / ".disabled", std::ios::binary | std::ios::trunc);
        for (const auto& name : disabled) out << name << "\n";
    }

    std::vector<std::string> files() const {
        std::vector<std::string> out;
        std::error_code error;
        for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            if (!it->is_regular_file(error)) continue;
            const std::string name = utf8(it->path().filename());
            if (name.empty() || name[0] == '.' || isLibrary(name) || languageOf(name).empty()) continue;
            out.push_back(name);
        }
        std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return lowered(a) < lowered(b); });
        return out;
    }

    std::string findFile(const std::string& name) const {
        for (const auto& file : files()) if (same(file, name)) return file;
        // Without an extension: the first script with that stem.
        for (const auto& file : files()) if (same(utf8(pathOf(file).stem()), name)) return file;
        return {};
    }

    // -------------------------------------------------------------- starting scripts
    std::vector<std::string> pythonCommand() const {
#ifdef _WIN32
        if (!findProgram("python").empty()) return {"python"};
        if (!findProgram("py").empty()) return {"py", "-3"};
        return {"python"};
#else
        if (!findProgram("python3").empty()) return {"python3"};
        return {"python"};
#endif
    }

    static bool newer(const fs::path& a, const fs::path& b) {
        std::error_code e1, e2;
        const auto ta = fs::last_write_time(a, e1), tb = fs::last_write_time(b, e2);
        return e1 || e2 || ta > tb;
    }

    void load(const std::string& file) {
        const std::string language = languageOf(file);
        if (language.empty()) return;
        if (language == "mIRC") {
            const auto problems = engine.load(file, readFile(folder / pathOf(file)));
            mircStatus[file] = problems.empty() ? "Running" : problems.front();
            for (const auto& problem : problems) note("* " + file + ": " + problem, true);
            return;
        }
        auto& slot = processes[file];
        if (slot) slot->process.stop();
        slot = std::make_unique<ProcessScript>();
        ProcessScript& p = *slot;
        p.name = file;
        p.language = language;
        const std::string stem = utf8(pathOf(file).stem());
        std::vector<std::string> compile;
        if (language == "Python") {
            p.runArgv = pythonCommand();
            p.runArgv.push_back("-u");
            p.runArgv.push_back(file);
        } else if (language == "JavaScript") {
            p.runArgv = {"node", file};
        } else if (language == "Java") {
            const fs::path out = folder / ".build" / "java" / pathOf(stem);
            const fs::path stamp = out / (stem + ".class");
            if (newer(folder / pathOf(file), stamp) || newer(folder / "ComicChat.java", stamp))
                compile = {"javac", "-encoding", "UTF-8", "-d", utf8(out), "ComicChat.java", file};
            p.runArgv = {"java", "-cp", utf8(out), stem};
        } else if (language == "Rust") {
#ifdef _WIN32
            const fs::path exe = folder / ".build" / "rust" / (stem + ".exe");
#else
            const fs::path exe = folder / ".build" / "rust" / pathOf(stem);
#endif
            std::error_code ignored;
            fs::create_directories(exe.parent_path(), ignored);
            if (newer(folder / pathOf(file), exe) || newer(folder / "comicchat.rs", exe))
                compile = {"rustc", "--edition", "2021", "-O", "-o", utf8(exe), file};
            p.runArgv = {utf8(fs::absolute(exe, ignored))};
        }
        std::string error;
        if (!compile.empty()) {
            if (!p.process.start(compile, folderText, error)) return fail(p, error);
            p.state = ProcessScript::Compiling;
            p.status = "Compiling";
            note("* " + file + ": compiling", false);
            return;
        }
        launch(p);
    }

    void launch(ProcessScript& p) {
        std::string error;
        if (!p.process.start(p.runArgv, folderText, error)) return fail(p, error);
        p.state = ProcessScript::Running;
        p.status = "Running";
        p.aliases.clear();
        note("* " + p.name + ": started", false);
        Event start;
        start.type = "START";
        send(p, start);
        if (host.connected()) {
            Event connect;
            connect.type = "CONNECT";
            send(p, connect);
        }
    }

    void fail(ProcessScript& p, const std::string& error) {
        p.state = ProcessScript::Failed;
        p.status = error;
        note("* " + p.name + ": " + error, true);
    }

    void unload(const std::string& file) {
        engine.unload(file);
        mircStatus.erase(file);
        auto found = processes.find(file);
        if (found != processes.end()) {
            found->second->process.stop();
            processes.erase(found);
        }
    }

    // -------------------------------------------------------------- talking to processes
    std::string eventJson(const Event& e) const {
        std::string json = "{\"type\":\"event\",\"event\":" + quote(lowered(e.type));
        auto field = [&](const char* key, const std::string& value) { json += ",\"" + std::string(key) + "\":" + quote(value); };
        field("nick", e.nick);
        field("user", e.user);
        field("host", e.host);
        field("target", e.target);
        field("channel", e.channel);
        field("text", e.text);
        field("other", e.other);
        if (e.type == "NICK") field("newnick", e.other);
        if (e.type == "KICK") field("knick", e.other);
        field("me", host.me());
        field("network", host.network());
        field("active", host.activeChannel());
        json += ",\"params\":[";
        for (size_t k = 0; k < e.params.size(); ++k) json += (k ? "," : "") + quote(e.params[k]);
        return json + "]}";
    }

    void send(ProcessScript& p, const Event& e) {
        if (p.state == ProcessScript::Running) p.process.write(eventJson(e));
    }

    void broadcast(const Event& e) {
        for (auto& entry : processes) send(*entry.second, e);
    }

    bool processAlias(const std::string& name, const std::string& args) {
        for (auto& entry : processes) {
            ProcessScript& p = *entry.second;
            if (p.state != ProcessScript::Running) continue;
            if (std::find(p.aliases.begin(), p.aliases.end(), lowered(name)) == p.aliases.end()) continue;
            const std::string active = host.activeChannel();
            p.process.write("{\"type\":\"alias\",\"name\":" + quote(lowered(name)) + ",\"args\":" + quote(args) +
                            ",\"channel\":" + quote(active) + ",\"target\":" + quote(active) + ",\"nick\":" + quote(host.me()) +
                            ",\"me\":" + quote(host.me()) + ",\"network\":" + quote(host.network()) + "}");
            return true;
        }
        return false;
    }

    bool hasProcessAlias(const std::string& name) const {
        for (const auto& entry : processes)
            if (entry.second->state == ProcessScript::Running &&
                std::find(entry.second->aliases.begin(), entry.second->aliases.end(), lowered(name)) != entry.second->aliases.end())
                return true;
        return false;
    }

    void handleOutput(ProcessScript& p, const std::string& line) {
        std::map<std::string, std::string> m;
        if (!parseObject(line, m) || !m.count("cmd")) {
            note("[" + p.name + "] " + line, true);  // print() output shows as a line to the user
            return;
        }
        const std::string cmd = lowered(m["cmd"]);
        if (cmd == "alias") {
            const std::string name = lowered(m["name"]);
            if (!name.empty() && std::find(p.aliases.begin(), p.aliases.end(), name) == p.aliases.end()) p.aliases.push_back(name);
            return;
        }
        if (!host.connected() && (cmd == "say" || cmd == "action" || cmd == "notice" || cmd == "raw")) return;
        auto clean = [](std::string text) {
            for (char& c : text) if (c == '\r' || c == '\n' || c == '\0') c = ' ';
            return text;
        };
        const std::string target = clean(m["target"]);
        if (cmd == "say" || cmd == "action") host.say(target.empty() ? host.activeChannel() : target, clean(m["text"]), cmd == "action");
        else if (cmd == "notice") host.notice(target, clean(m["text"]));
        else if (cmd == "raw") host.raw(clean(m["line"]));
        else if (cmd == "echo") host.echo(m["text"]);
        else if (cmd == "command") runLine(clean(m["line"]));
    }

    // A command line from a script: "/join #x", or "hello" (then said).
    void runLine(const std::string& line) {
        if (line.empty()) return;
        if (line[0] != '/') {
            const std::string active = host.activeChannel();
            if (!active.empty()) host.say(active, line, false);
            return;
        }
        size_t skip = 0;
        while (skip < line.size() && line[skip] == '/') ++skip;
        engine.run(line.substr(skip), skip > 1);
    }

    // -------------------------------------------------------------- events from the server
    void fireAll(const Event& e, bool& suppressed, bool mayHide) {
        const bool halted = engine.fire(e);
        if (mayHide && halted) suppressed = true;
        broadcast(e);
    }

    static bool isChannel(const std::string& target) {
        return !target.empty() && (target[0] == '#' || target[0] == '&' || target[0] == '!' || target[0] == '+');
    }

    static std::string channelPart(const std::string& target) {
        size_t at = 0;
        while (at < target.size() && std::string("@+%~&").find(target[at]) != std::string::npos && at + 1 < target.size() &&
               (std::string("@+%~&#").find(target[at + 1]) != std::string::npos))
            ++at;
        const std::string rest = target.substr(at);
        return isChannel(rest) ? rest : std::string();
    }

    bool incoming(const std::string& line) {
        const auto parsed = ircv3::parse(line);
        if (!parsed) return false;
        const ircv3::Message& m = *parsed;
        if (m.tags.count("batch")) return false;  // history being replayed, not happening now
        // Joins, mode changes and renames are in the member lists while their
        // events run; parts, kicks and quits leave them afterwards, so the
        // handler can still see who left.
        rooms.before(m);
        rooms.holding = true;
        bool suppressed = false;
        try {
            suppressed = dispatch(line, m);
        } catch (...) {
            rooms.holding = false;
            throw;
        }
        rooms.holding = false;
        rooms.after(m);
        return suppressed;
    }

    bool dispatch(const std::string& line, const ircv3::Message& m) {
        Event base;
        base.raw = line;
        while (!base.raw.empty() && (base.raw.back() == '\n' || base.raw.back() == '\r')) base.raw.pop_back();
        base.params = m.parameters;
        const size_t bang = m.prefix.find('!'), at = m.prefix.find('@');
        base.nick = m.prefix.substr(0, bang == std::string::npos ? at : bang);
        if (bang != std::string::npos) base.user = m.prefix.substr(bang + 1, at == std::string::npos ? std::string::npos : at - bang - 1);
        if (at != std::string::npos) base.host = m.prefix.substr(at + 1);
        const std::string command = uppered(m.command);
        const auto& p = m.parameters;
        const std::string me = host.me();
        const bool fromMe = !base.nick.empty() && same(base.nick, me);
        bool suppressed = false;

        Event raw = base;
        raw.type = "RAW";
        raw.other = command;
        for (size_t k = 0; k < p.size(); ++k) raw.text += (k ? " " : "") + p[k];
        if (!p.empty()) raw.target = p[0];
        raw.channel = p.empty() ? std::string() : channelPart(p[0]);
        fireAll(raw, suppressed, false);

        Event e = base;
        e.target = p.empty() ? std::string() : p[0];
        e.channel = channelPart(e.target);
        if ((command == "PRIVMSG" || command == "NOTICE") && p.size() >= 2) {
            const std::string& text = p[1];
            const bool ctcp = text.size() >= 2 && text[0] == '\x01';
            if (base.nick.empty() || base.user.empty()) {
                if (command == "NOTICE") {
                    e.type = "SNOTICE";
                    e.text = text;
                    fireAll(e, suppressed, true);
                }
                return suppressed;
            }
            if (fromMe) return false;  // our own lines echoed back
            if (ctcp) {
                std::string inner = text.substr(1);
                if (!inner.empty() && inner.back() == '\x01') inner.pop_back();
                const std::string word = uppered(inner.substr(0, inner.find(' ')));
                if (command == "PRIVMSG" && word == "ACTION") {
                    e.type = "ACTION";
                    e.text = inner.size() > 7 ? inner.substr(7) : std::string();
                } else {
                    e.type = command == "PRIVMSG" ? "CTCP" : "CTCPREPLY";
                    e.text = inner;
                    e.other = word;
                }
            } else {
                e.type = command == "PRIVMSG" ? "TEXT" : "NOTICE";
                e.text = text;
            }
            fireAll(e, suppressed, true);
            return suppressed;
        }
        if (command == "PING" || command == "PONG" || command == "ERROR") {
            Event x = base;
            x.type = command;
            x.text = p.empty() ? std::string() : p.back();
            fireAll(x, suppressed, false);
            return false;
        }
        if (command == "MODE" && p.size() >= 2 && !isChannel(p[0]) && same(p[0], me)) {
            e.type = "USERMODE";
            e.channel.clear();
            for (size_t k = 1; k < p.size(); ++k) e.text += (k > 1 ? " " : "") + p[k];
            fireAll(e, suppressed, false);
            return false;
        }
        if (command == "001") {
            Event connect;
            connect.type = "CONNECT";
            fireAll(connect, suppressed, false);
            return false;
        }
        if (command == "JOIN" && !p.empty()) { e.type = "JOIN"; e.channel = p[0]; }
        else if (command == "PART" && !p.empty()) { e.type = "PART"; e.channel = p[0]; e.text = p.size() > 1 ? p[1] : ""; }
        else if (command == "QUIT") { e.type = "QUIT"; e.target.clear(); e.channel.clear(); e.text = p.empty() ? "" : p[0]; }
        else if (command == "NICK" && !p.empty()) { e.type = "NICK"; e.other = p[0]; e.target.clear(); e.channel.clear(); }
        else if (command == "KICK" && p.size() >= 2) { e.type = "KICK"; e.channel = p[0]; e.other = p[1]; e.text = p.size() > 2 ? p[2] : ""; }
        else if (command == "TOPIC" && !p.empty()) { e.type = "TOPIC"; e.channel = p[0]; e.text = p.size() > 1 ? p[1] : ""; }
        else if (command == "INVITE" && p.size() >= 2) { e.type = "INVITE"; e.target = p[1]; e.channel = p[1]; }
        else if (command == "WALLOPS") { e.type = "WALLOPS"; e.text = p.empty() ? "" : p[0]; }
        else if (command == "MODE" && p.size() >= 2 && isChannel(p[0])) {
            e.type = "RAWMODE";
            e.channel = p[0];
            for (size_t k = 1; k < p.size(); ++k) e.text += (k > 1 ? " " : "") + p[k];
            fireAll(e, suppressed, false);
            if (base.user.empty() && !base.nick.empty()) {  // set by the server itself
                Event server = e;
                server.type = "SERVERMODE";
                fireAll(server, suppressed, false);
            }
            // OP, DEOP, VOICE, DEVOICE, HELP, DEHELP, BAN and UNBAN for each change.
            char sign = '+';
            size_t next = 2;
            for (char mode : p[1]) {
                if (mode == '+' || mode == '-') { sign = mode; continue; }
                const bool takes = rooms.takesArgument(mode, sign == '+');
                std::string argument;
                if (takes && next < p.size()) argument = p[next++];
                std::string type;
                if (mode == 'o') type = sign == '+' ? "OP" : "DEOP";
                else if (mode == 'v') type = sign == '+' ? "VOICE" : "DEVOICE";
                else if (mode == 'h') type = sign == '+' ? "HELP" : "DEHELP";
                else if (mode == 'b') type = sign == '+' ? "BAN" : "UNBAN";
                if (type.empty()) continue;
                Event change = base;
                change.type = type;
                change.target = change.channel = p[0];
                change.other = argument;
                fireAll(change, suppressed, false);
            }
            return false;
        } else return false;
        fireAll(e, suppressed, false);
        return false;
    }

    // -------------------------------------------------------------- input
    bool alias(const std::string& line) {
        const std::string name = lowered(line.substr(0, line.find(' ')));
        if (name.empty() || !(engine.hasAlias(name) || hasProcessAlias(name))) return false;
        engine.run(line, false);
        return true;
    }

    bool input(const std::string& text) {
        if (text.empty()) return false;
        Event e;
        e.type = "INPUT";
        e.nick = host.me();
        e.target = host.activeChannel();
        e.channel = isChannel(e.target) ? e.target : std::string();
        e.text = text;
        if (engine.fire(e)) return true;
        broadcast(e);
        if (text[0] != '/') return false;
        size_t skip = 0;
        while (skip < text.size() && text[skip] == '/') ++skip;
        const std::string line = text.substr(skip);
        const std::string name = lowered(line.substr(0, line.find(' ')));
        if (name.empty()) return false;
        if (name == "script" || name == "scripts") return command(line);
        if (skip > 1) {
            engine.run(line, true);
            return true;
        }
        if (engine.hasAlias(name) || hasProcessAlias(name) || MircEngine::scriptCommand(name)) {
            engine.run(line, false);
            return true;
        }
        return false;
    }

    std::vector<ScriptInfo> list() const {
        std::vector<ScriptInfo> out;
        for (const auto& file : files()) {
            ScriptInfo info;
            info.name = file;
            info.language = languageOf(file);
            info.enabled = !disabled.count(file);
            if (!info.enabled) info.status = "Disabled";
            else if (info.language == "mIRC") {
                auto status = mircStatus.find(file);
                info.running = engine.loaded(file);
                info.status = status == mircStatus.end() ? (started ? "Stopped" : "Not loaded") : status->second;
            } else {
                auto p = processes.find(file);
                info.running = p != processes.end() && p->second->state == ProcessScript::Running;
                info.status = p == processes.end() ? (started ? "Stopped" : "Not started") : p->second->status;
            }
            out.push_back(info);
        }
        return out;
    }

    bool command(const std::string& line) {
        std::istringstream in(line);
        std::string verb, sub, rest;
        in >> verb >> sub;
        std::getline(in, rest);
        while (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
        sub = lowered(sub);
        if (sub.empty() || sub == "list") {
            const auto all = list();
            if (all.empty()) host.echo("* No scripts. /script new name language, or put .mrc, .py, .js, .java or .rs files in " + utf8(folder));
            for (const auto& s : all) host.echo("* " + s.name + " (" + s.language + "): " + s.status);
            return true;
        }
        if (sub == "folder") { host.echo("* Scripts are in " + utf8(folder)); return true; }
        if (sub == "log") {
            for (const auto& l : logLines) host.echo(l);
            return true;
        }
        if (sub == "new") {
            std::istringstream words(rest);
            std::string name, language;
            words >> name >> language;
            if (name.empty()) { host.echo("* Usage: /script new name [mIRC|Python|JavaScript|Java|Rust]"); return true; }
            std::string error;
            const std::string file = create(name, language.empty() ? "mIRC" : language, error);
            host.echo(file.empty() ? "* " + error : "* Created " + utf8((folder / pathOf(file))));
            return true;
        }
        const std::string file = findFile(rest);
        if (sub == "reload" && rest.empty()) { reload({}); host.echo("* Reloaded every script"); return true; }
        if (file.empty()) { host.echo("* No script named " + rest + ". /script list shows them."); return true; }
        if (sub == "load" || sub == "enable" || sub == "start") { setEnabled(file, true); host.echo("* Loaded " + file); return true; }
        if (sub == "unload" || sub == "disable" || sub == "stop") { setEnabled(file, false); host.echo("* Unloaded " + file); return true; }
        if (sub == "reload") { reload(file); host.echo("* Reloaded " + file); return true; }
        host.echo("* /script list | new name language | load name | unload name | reload [name] | folder | log");
        return true;
    }

    void setEnabled(const std::string& file, bool enabled) {
        if (enabled) {
            disabled.erase(file);
            if (started) load(file);
        } else {
            disabled.insert(file);
            unload(file);
        }
        writeDisabled();
    }

    void reload(const std::string& file) {
        if (!file.empty()) {
            unload(file);
            if (!disabled.count(file) && started) load(file);
            return;
        }
        for (const auto& name : files()) {
            unload(name);
            if (!disabled.count(name) && started) load(name);
        }
    }

    std::string create(std::string name, const std::string& languageName, std::string& error) {
        std::string language;
        for (const auto& l : languages()) if (same(l, languageName)) language = l;
        if (language.empty()) { error = "Choose mIRC, Python, JavaScript, Java or Rust"; return {}; }
        const std::string ext = extensionOf(language);
        if (name.size() > ext.size() && same(name.substr(name.size() - ext.size()), ext)) name.resize(name.size() - ext.size());
        std::string stem;
        for (char c : name) if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') stem += c;
        if (language == "Java" || language == "Rust") {
            for (char& c : stem) if (c == '-') c = '_';
            if (!stem.empty() && stem[0] >= '0' && stem[0] <= '9') stem = "Script" + stem;
        }
        if (language == "Java" && !stem.empty() && stem[0] >= 'a' && stem[0] <= 'z') stem[0] = char(stem[0] - 'a' + 'A');
        if (stem.empty()) { error = "Use letters, digits, - or _ in the name"; return {}; }
        if (isLibrary(stem + ext) || same(stem, "comicchat")) { error = "That name belongs to the script library"; return {}; }
        const std::string file = stem + ext;
        std::error_code ignored;
        writeLibraries();
        if (fs::exists(folder / pathOf(file), ignored)) { error = file + " already exists"; return {}; }
        std::ofstream out(folder / pathOf(file), std::ios::binary);
        out << starterScript(language, stem);
        if (!out) { error = "Could not write " + file; return {}; }
        out.close();
        if (started && !disabled.count(file)) load(file);
        return file;
    }

    void tick() {
        rooms.release();
        const long long now = nowMs();
        engine.tick(now);
        std::vector<std::string> out, err;
        for (auto& entry : processes) {
            ProcessScript& p = *entry.second;
            out.clear();
            err.clear();
            p.process.read(out, err);
            if (p.state == ProcessScript::Compiling) {
                for (const auto& e : err) p.compileErrors.push_back(e);
                for (const auto& o : out) p.compileErrors.push_back(o);
                const int code = p.process.exitCode();
                if (code == -1) continue;
                p.process.stop();
                if (code != 0) {
                    for (size_t k = 0; k < p.compileErrors.size() && k < 12; ++k) note("[" + p.name + "] " + p.compileErrors[k], true);
                    fail(p, "did not compile");
                } else {
                    launch(p);
                }
                p.compileErrors.clear();
                continue;
            }
            if (now - p.secondStart >= 1000) { p.secondStart = now; p.linesThisSecond = 0; }
            for (const auto& line : out) {
                // A runaway script cannot flood the user or the server.
                if (++p.linesThisSecond > 100) continue;
                handleOutput(p, line);
            }
            for (const auto& line : err) note("[" + p.name + "] " + line, true);
            if (p.state == ProcessScript::Running) {
                const int code = p.process.exitCode();
                if (code != -1) {
                    p.process.read(out, err);
                    p.process.stop();
                    p.state = code == 0 ? ProcessScript::Stopped : ProcessScript::Failed;
                    p.status = code == 0 ? "Stopped" : "Exited with code " + std::to_string(code);
                    note("* " + p.name + ": " + p.status, code != 0);
                }
            }
        }
    }
};

Manager::Manager(Host& host, std::string folder) : impl_(std::make_unique<Impl>(host, std::move(folder))) {
    Impl& m = *impl_;
    m.engine.externalAlias = [&m](const std::string& name, const std::string& args) { return m.processAlias(name, args); };
    m.engine.scriptFile = [&m](const std::string& verb, const std::string& file) {
        const std::string found = m.findFile(file);
        if (found.empty()) { m.host.echo("* No script named " + file); return; }
        if (verb == "unload") m.setEnabled(found, false);
        else if (verb == "reload") m.reload(found);
        else m.setEnabled(found, true);
    };
    m.engine.signalled = [&m](const Event& e) { m.broadcast(e); };
}

// The host may already be going away here, so nothing is fired: clients call
// stop() themselves while they can still show what scripts say.
Manager::~Manager() {
    for (auto& entry : impl_->processes) entry.second->process.stop();
    try { impl_->engine.save(); } catch (...) {}
}

void Manager::start() {
    Impl& m = *impl_;
    if (m.started) return;
    // Nothing is written until there are scripts: the folder appears with
    // the first /script new (or when the user makes it).
    std::error_code ignored;
    if (fs::is_directory(m.folder, ignored)) m.writeLibraries();
    m.readDisabled();
    m.started = true;
    for (const auto& file : m.files())
        if (!m.disabled.count(file)) m.load(file);
    Event start;
    start.type = "START";
    m.engine.fire(start);
}

void Manager::stop() {
    Impl& m = *impl_;
    if (!m.started) return;
    m.rooms.release();
    Event exit;
    exit.type = "EXIT";
    m.engine.fire(exit);
    m.broadcast(exit);
    for (auto& entry : m.processes) entry.second->process.stop();
    m.processes.clear();
    for (const auto& file : m.files()) m.engine.unload(file);
    m.mircStatus.clear();
    m.engine.save();
    m.started = false;
}

const std::string& Manager::folder() const { return impl_->folderText; }
std::vector<ScriptInfo> Manager::scripts() const { return impl_->list(); }
void Manager::setEnabled(const std::string& name, bool enabled) { impl_->setEnabled(name, enabled); }
void Manager::reload(const std::string& name) { impl_->reload(name); }

std::string Manager::create(const std::string& name, const std::string& language, std::string& error) {
    return impl_->create(name, language, error);
}

bool Manager::remove(const std::string& name) {
    Impl& m = *impl_;
    const std::string file = m.findFile(name);
    if (file.empty()) return false;
    m.unload(file);
    m.disabled.erase(file);
    m.writeDisabled();
    std::error_code ignored;
    const std::string stem = utf8(pathOf(file).stem());
    fs::remove_all(m.folder / ".build" / "java" / pathOf(stem), ignored);
    fs::remove(m.folder / ".build" / "rust" / pathOf(stem), ignored);
    fs::remove(m.folder / ".build" / "rust" / (stem + ".exe"), ignored);
    fs::remove(m.folder / ".build" / "rust" / (stem + ".pdb"), ignored);
    return fs::remove(m.folder / pathOf(file), ignored);
}

std::string Manager::path(const std::string& name) const { return utf8((impl_->folder / pathOf(name))); }

std::vector<std::string> Manager::log() const { return {impl_->logLines.begin(), impl_->logLines.end()}; }

bool Manager::incoming(const std::string& line) { return impl_->started && impl_->incoming(line); }

void Manager::connected() {}

void Manager::disconnected() {
    Impl& m = *impl_;
    if (!m.started) return;
    Event e;
    e.type = "DISCONNECT";
    m.engine.fire(e);
    m.broadcast(e);
}

bool Manager::input(const std::string& text) { return impl_->started && impl_->input(text); }

bool Manager::alias(const std::string& line) { return impl_->started && impl_->alias(line); }

void Manager::tick() {
    if (impl_->started) impl_->tick();
}

bool Manager::command(const std::string& line) { return impl_->command(line); }

std::vector<MenuItem> Manager::menu(const std::string& kind, const std::vector<std::string>& selection,
                                    const std::string& channel) {
    if (!impl_->started) return {};
    return impl_->engine.menu(kind, selection, channel);
}

bool Manager::runMenu(int id) {
    if (!impl_->started) return false;
    const bool ran = impl_->engine.runMenu(id);
    impl_->tick();
    return ran;
}

} // namespace comic_script
