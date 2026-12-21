// SPDX-License-Identifier: MIT
// The mIRC scripting language: aliases, remote events (on TEXT, on JOIN...),
// ctcp and raw handlers, groups, variables, timers, hash tables, ini files,
// identifiers and if/elseif/else/while. Scripts read and write files only in
// the data folder, and cannot run programs, open sockets or load DLLs.
#pragma once

#include "scripting.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace comic_script {

class MircEngine {
public:
    MircEngine(Host& host, std::string dataFolder, std::string scriptsFolder = {});
    ~MircEngine();
    MircEngine(const MircEngine&) = delete;
    MircEngine& operator=(const MircEngine&) = delete;

    void setPermissions(const ScriptPermissions& permissions);
    ScriptPermissions permissions() const;

    // Reads a script. Returns the problems found ("line 12: ..."); what could
    // be read is loaded even so.
    std::vector<std::string> load(const std::string& name, const std::string& text);
    void unload(const std::string& name);
    bool loaded(const std::string& name) const;

    // Runs PARSELINE handlers on a raw IRC line. May rewrite line; returns true
    // if a ^ handler halted processing of the line.
    bool parseLine(bool incoming, std::string& line);
    // Runs the handlers for an event. True when a handler used /haltdef or
    // /halt in a ^ event, so the client should not show it.
    bool fire(const Event& event);
    bool hasAlias(const std::string& name) const;
    // Commands only scripts provide, so typing them runs the engine.
    static bool scriptCommand(const std::string& name);
    // A command line ("msg #room hi"), as typed after the slash. evaluate is
    // true for "//" lines, which work out identifiers and variables first.
    void run(const std::string& line, bool evaluate);
    // The value of an expression, such as "$calc(1+2)".
    std::string evaluate(const std::string& text);
    void tick(long long nowMs);
    void save();
    // Popup menus from "menu" blocks; see Manager::menu.
    std::vector<MenuItem> menu(const std::string& kind, const std::vector<std::string>& selection,
                               const std::string& channel);
    bool runMenu(int id);

    // The manager's part: aliases from Python, JavaScript, Java and Rust
    // scripts, and /load, /unload and /reload.
    std::function<bool(const std::string& name, const std::string& args)> externalAlias;
    std::function<void(const std::string& verb, const std::string& file)> scriptFile;
    // Every /signal, so process scripts get it too.
    std::function<void(const Event& event)> signalled;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// mIRC wildcard match: * any run, ? one character, & one word.
bool wildMatch(const std::string& pattern, const std::string& text, bool caseSensitive = false);

} // namespace comic_script
