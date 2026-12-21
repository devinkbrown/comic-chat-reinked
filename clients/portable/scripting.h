// SPDX-License-Identifier: MIT
// Scripting for every client: mIRC scripts (.mrc), run by the built-in
// interpreter, and Python (.py), JavaScript (.js), Java (.java) and Rust (.rs)
// scripts, each run as its own process with the language you have installed.
// The client gives the manager every line from the server and everything the
// user types, and implements Host so scripts can talk and act.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace comic_script {

struct Member {
    std::string nick;
    std::string prefixes;  // such as "@" or "~@", highest first
};

// User prompt request for $input(...) and process-script prompts.
struct PromptSpec {
    std::string prompt;
    std::string title;
    std::string initial;
    bool edit = false;
    bool password = false;
    bool yesNo = false;
    bool yesNoCancel = false;
    bool okCancel = false;
};

struct PromptResult {
    bool accepted = false;
    bool cancelled = false;
    std::string text;
};

// Cross-platform declarative dialog description for mIRC dialog tables and plugins.
struct DialogControl {
    std::string kind;  // text, edit, button, check, radio, list, combo, box, tab
    int id = 0;
    int x = 0, y = 0, w = 0, h = 0;
    std::string text;
    std::string style;
    bool checked = false;
    bool enabled = true;
    bool visible = true;
    std::vector<std::string> items;
    int selected = -1;
};

struct DialogSpec {
    std::string name;
    std::string title;
    int x = -1, y = -1, w = 220, h = 140;
    bool pixels = false;
    bool modal = false;
    std::vector<DialogControl> controls;
};

using DialogCallback = std::function<void(const std::string& event, int id, const std::string& text,
                                          bool checked, int selected)>;

// User-controlled capability gates persisted to <scripts>/.permissions.
struct ScriptPermissions {
    bool sockets = true;
    bool run = false;
    bool nativePlugins = false;
};

// Memory-BIO TLS adapter implemented by clients using ArmorTLS.
struct TlsSocketOps {
    virtual ~TlsSocketOps() = default;
    virtual bool start(const std::string& host, bool verify, std::string& outWire, std::string& error) = 0;
    virtual bool receive(const std::string& inWire, std::string& outWire, std::string& outPlain,
                         bool& ready, bool& peerClosed, std::string& error) = 0;
    virtual bool send(const std::string& inPlain, std::string& outWire, std::string& error) = 0;
    virtual void close(std::string& outWire) = 0;
};

// What scripts can ask of the client. Called on the client's own thread.
class Host {
public:
    virtual ~Host() = default;
    // A message or /me action to a room or a person, shown like the user's own
    // line when it goes to the open room.
    virtual void say(const std::string& target, const std::string& text, bool action) = 0;
    virtual void notice(const std::string& target, const std::string& text) = 0;
    // One IRC line, without CRLF. It goes through flood pacing.
    virtual void raw(const std::string& line) = 0;
    // A line shown only to the user (in the open room's transcript, or status).
    virtual void echo(const std::string& text) = 0;
    // Runs one of the client's own slash commands ("/sysinfo cpu"), never a
    // script's. False when the client has no such command.
    virtual bool command(const std::string& line) = 0;
    virtual std::string me() const = 0;
    virtual std::string network() const = 0;
    virtual std::string server() const = 0;
    virtual std::string activeChannel() const = 0;  // the open room, or ""
    virtual bool connected() const = 0;
    virtual std::vector<Member> members(const std::string& channel) const { (void)channel; return {}; }
    virtual std::string topic(const std::string& channel) const { (void)channel; return {}; }
    virtual std::string clientVersion() const = 0;
    // Optional cross-platform UI & TLS hooks (default safe no-ops for headless tests).
    virtual bool prompt(const PromptSpec& spec, PromptResult& result) { (void)spec; (void)result; return false; }
    virtual bool openDialog(const DialogSpec& spec, DialogCallback callback) {
        (void)spec; (void)callback; return false;
    }
    virtual void updateDialog(const std::string& name, const DialogControl& control) { (void)name; (void)control; }
    virtual void closeDialog(const std::string& name) { (void)name; }
    virtual std::unique_ptr<TlsSocketOps> createTlsSocket() { return nullptr; }
};

// One happening, as scripts see it.
struct Event {
    // TEXT, ACTION, NOTICE, JOIN, PART, QUIT, NICK, KICK, TOPIC, INVITE,
    // RAWMODE, OP, DEOP, VOICE, DEVOICE, HELP, DEHELP, BAN, UNBAN, CTCP,
    // CTCPREPLY, SNOTICE, WALLOPS, RAW, CONNECT, DISCONNECT, INPUT, START,
    // EXIT, LOAD, UNLOAD, SIGNAL
    std::string type;
    std::string nick, user, host;   // who did it
    std::string target;             // the channel or nick it was sent to
    std::string channel;            // the channel, "" when private
    std::string text;               // the words, which become $1-
    // KICK: who was kicked; NICK: the new nick; OP...UNBAN: the nick or mask;
    // RAW: the command or numeric; CTCP and CTCPREPLY: the request; SIGNAL:
    // its name; RAWMODE: the mode string.
    std::string other;
    std::string raw;                // the whole line, as $rawmsg
    std::vector<std::string> params;
};

// One entry of a script's popup menu ("menu nicklist { ... }").
struct MenuItem {
    std::string label;      // may hold & before the access key
    int id = 0;             // pass to runMenu(); 0 for a submenu or separator
    bool separator = false;
    std::vector<MenuItem> children;  // a submenu's entries
};

struct ScriptInfo {
    std::string name;      // file name, such as "greet.mrc"
    std::string language;  // mIRC, Python, JavaScript, Java or Rust
    bool enabled = true;
    bool running = false;  // loaded (mIRC) or its process is running
    std::string status;    // "Running", "Compiling", "Stopped", "Disabled" or what went wrong
};

class Manager {
public:
    // folder holds the scripts; data the scripts write goes in its "data"
    // subfolder, and compiled Java and Rust scripts in ".build".
    Manager(Host& host, std::string folder);
    ~Manager();
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    // Loads every enabled script and fires START. Writes the API libraries
    // (comicchat.py, comicchat.js, ComicChat.java, comicchat.rs) to the folder.
    void start();
    // Fires EXIT, saves variables and stops every script.
    void stop();
    const std::string& folder() const;

    std::vector<ScriptInfo> scripts() const;
    void setEnabled(const std::string& name, bool enabled);
    void reload(const std::string& name = {});  // "" reloads all
    // Creates a starter script for the language (mIRC, Python, JavaScript,
    // Java or Rust). Returns its file name, or "" with error set.
    std::string create(const std::string& name, const std::string& language, std::string& error);
    // Deletes a script file (and its compiled form) after stopping it.
    bool remove(const std::string& name);
    std::string path(const std::string& name) const;
    // The last lines scripts printed or reported (newest last).
    std::vector<std::string> log() const;

    // Every line from the server, after flood protection. True when a script
    // halted the client's own display of it (only for messages, notices and
    // CTCP; the client must still process joins, parts and the like).
    bool incoming(const std::string& line);
    void connected();
    void disconnected();
    // What the user typed and pressed Enter on. True when scripts handled it
    // and the client should do nothing more.
    bool input(const std::string& text);
    // Runs a script alias ("greet Bolo") without firing INPUT, for the
    // client's own features (such as a rule that runs a macro). False when
    // no script defines it.
    bool alias(const std::string& line);
    // Call every 50-100 ms: timers, script output and process state.
    void tick();
    // Scripts' popup menus: kind is "nicklist" (selection: the chosen nicks),
    // "channel" (the open room), "query", "status" or "menubar". The ids are
    // good until the next call.
    std::vector<MenuItem> menu(const std::string& kind, const std::vector<std::string>& selection = {},
                               const std::string& channel = {});
    bool runMenu(int id);
    // /script [list|load|unload|reload|new|permissions|allow|deny]: true when handled.
    bool command(const std::string& line);
    ScriptPermissions permissions() const;
    void setPermission(const std::string& name, bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The languages, as create() names them.
std::vector<std::string> languages();

} // namespace comic_script
