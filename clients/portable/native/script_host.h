// SPDX-License-Identifier: MIT
#pragma once
// Scripts' view of a native (GTK or macOS) window. What scripts say goes
// through the session, so it is paced and shown like your own lines; lines
// meant only for you go to the status tab; the window's own slash commands
// run through run().
#include <cctype>
#include <functional>
#include <string>
#include <vector>

#include "../scripting.h"
#include "../armor_script_tls.h"
#include "../version.h"
#include "irc_session.h"

namespace comic_native {

class ScriptHost final : public comic_script::Host {
public:
    IrcSession* session = nullptr;                         // the open connection, if any
    std::function<void(const std::string&)> show;          // a line for the user
    std::function<bool(const std::string&)> run;           // "/sysinfo cpu": false when not the window's
    std::function<std::vector<std::string>()> roomMembers; // the open room's nicknames
    std::function<std::string(const std::string&)> roomTopic;
    std::function<bool(const comic_script::PromptSpec&, comic_script::PromptResult&)> promptFn;
    std::function<bool(const comic_script::DialogSpec&, comic_script::DialogCallback)> openDialogFn;
    std::function<void(const std::string&, const comic_script::DialogControl&)> updateDialogFn;
    std::function<void(const std::string&)> closeDialogFn;
    std::function<std::vector<std::string>()> rootCertsFn;
    std::string toolkit;                                   // "GTK 4.14", "macOS"

    void say(const std::string& target, const std::string& text, bool action) override {
        if (!live() || target.empty() || !oneLine(target + text)) return;
        if (same(target, session->channel())) {
            session->say(text, action ? SpeechMode::action : SpeechMode::say);
            return;
        }
        session->raw("PRIVMSG " + target + " :" + (action ? "\001ACTION " + text + "\001" : text));
    }
    void notice(const std::string& target, const std::string& text) override {
        if (live() && !target.empty() && oneLine(target + text)) session->raw("NOTICE " + target + " :" + text);
    }
    void raw(const std::string& line) override {
        if (live() && !line.empty() && oneLine(line)) session->raw(line);
    }
    void echo(const std::string& text) override {
        if (show) show(text);
    }
    bool command(const std::string& line) override { return run && run(line); }
    std::string me() const override { return session ? session->nick() : std::string(); }
    std::string network() const override { return session ? session->networkName() : std::string(); }
    std::string server() const override { return server_; }
    std::string activeChannel() const override { return session ? session->channel() : std::string(); }
    bool connected() const override { return live(); }
    std::vector<comic_script::Member> members(const std::string& channel) const override {
        std::vector<comic_script::Member> out;
        if (!session || !roomMembers || !same(channel, session->channel())) return out;
        for (const auto& nick : roomMembers()) {
            const char sym = session->symbol(channel, nick);
            out.push_back({nick, sym ? std::string(1, sym) : std::string()});
        }
        return out;
    }
    std::string topic(const std::string& channel) const override {
        return roomTopic ? roomTopic(channel) : std::string();
    }
    std::string clientVersion() const override { return COMIC_CHAT_PRODUCT_VERSION " (" + toolkit + ")"; }
    bool prompt(const comic_script::PromptSpec& spec, comic_script::PromptResult& result) override {
        return promptFn ? promptFn(spec, result) : false;
    }
    bool openDialog(const comic_script::DialogSpec& spec, comic_script::DialogCallback cb) override {
        return openDialogFn ? openDialogFn(spec, std::move(cb)) : false;
    }
    void updateDialog(const std::string& name, const comic_script::DialogControl& control) override {
        if (updateDialogFn) updateDialogFn(name, control);
    }
    void closeDialog(const std::string& name) override {
        if (closeDialogFn) closeDialogFn(name);
    }
    std::unique_ptr<comic_script::TlsSocketOps> createTlsSocket() override {
        return std::make_unique<comic_script::ArmorScriptTls>(rootCertsFn);
    }

    void connectTo(IrcSession* open, std::string host) {
        session = open;
        server_ = std::move(host);
    }

private:
    std::string server_;
    bool live() const { return session && session->registered(); }
    static bool oneLine(const std::string& text) { return text.find_first_of(std::string("\r\n\0", 3)) == std::string::npos; }
    static bool same(const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
        return true;
    }
};

} // namespace comic_native
