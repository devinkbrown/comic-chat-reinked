// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Protected (end-to-end encrypted) Onyx rooms for the native apps: the Qt
// client's protected room and device review, driven by the app's own
// windows. The Qt forms run off screen; the app shows their fields with its
// own widgets (fields(), setText(), choose(), press()) and draws the decrypted
// conversation. No Qt types cross this header; Qt is pumped by the app's idle
// loop (ComicEngine::pump), which also runs the forms' timers and key work.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../ircv3.h"

namespace comic_native {

class ProtectedBridge {
public:
    // The connection the room and its devices belong to.
    struct Scope {
        std::string host;
        std::uint16_t port = 0;
        std::string server, account, nick;
    };
    struct Host {
        // The account is proven over verified TLS on an Onyx server: fills
        // scope (else false). Every protected operation needs it.
        std::function<bool(Scope& scope)> verified;
        // The server enabled what group messages need, and the room in focus
        // requires end-to-end encryption.
        std::function<bool()> capable, required;
        // The room in focus.
        std::function<std::string()> channel;
        // Asks the server for the group capabilities.
        std::function<bool()> requestCaps;
        // An Onyx control or directory line (E2EE...), sent now.
        std::function<bool(const std::string& line)> command;
        // A group commit or welcome, or a sealed room message, sent now; the
        // session checks it is one.
        std::function<bool(const std::string& line)> sealed;
        // Holds the room's policy while a new room is set up, then reads it.
        std::function<void()> holdPolicy, readPolicy;
        // Asks for the room's earlier messages; false when it cannot.
        std::function<bool()> refreshHistory;
        // A decrypted message for the protected conversation. historical:
        // from a recovered past-epoch backup. time is ISO 8601 or empty.
        std::function<void(const std::string& sender, const std::string& text, const std::string& time,
                           const std::string& id, bool historical)> show;
        // Forget what show() put up: all of it, or only the recovered history.
        std::function<void(bool historicalOnly)> clearShown;
        // A question with Yes and No; yes runs only on Yes.
        std::function<void(const std::string& title, const std::string& text, std::function<void()> yes)> confirm;
        // The text you submitted was sealed and sent: clear the composer.
        std::function<void()> sent;
    };

    enum class Form { room, devices };
    enum class Kind { text, secret, choice, button, note };
    struct Field {
        std::string key;     // stable for the form's life
        std::string label;   // the row's label ("" for buttons and notes)
        Kind kind = Kind::note;
        std::string text;    // entry or note text; a button's caption; never a secret's
        std::vector<std::string> choices;
        int current = -1;
        bool enabled = true;
        bool empty = true;   // an entry (secret or not) holds no text
    };

    ProtectedBridge(Host host, std::string backupDirectory);
    ~ProtectedBridge();
    ProtectedBridge(const ProtectedBridge&) = delete;
    ProtectedBridge& operator=(const ProtectedBridge&) = delete;

    // Every live line from the server (IrcSession::Events::line), after the
    // session handled it; nick is your nickname.
    void receive(const ircv3::Message& message, const std::string& nick);
    // The room in focus changed (empty: none).
    void select(const std::string& room);
    // Earlier messages of the room in focus (IrcSession::Events::history).
    void history(const std::vector<ircv3::HistoryEntry>& entries);
    // An operator removed a message.
    void discard(const std::string& id);
    // The account changed or the connection ended: forget the room and devices.
    void reset();

    // Whether target is the protected room selected.
    bool matches(const std::string& target) const;
    // Sends text to the protected room: membership is checked first, and the
    // text is sealed once it is. text is wiped. False when the room is not
    // ready (review it and its epoch first).
    bool submit(std::string& text);

    // The forms. present() opens one (bound to the connection), dismissed()
    // closes it (the room form then forgets the recovery passphrase).
    bool present(Form form);
    void dismissed(Form form);
    std::vector<Field> fields(Form form) const;
    // A field's new text, as if typed (secret text is wiped). False when the
    // field takes no such text.
    bool setText(Form form, const std::string& key, std::string& text);
    void choose(Form form, const std::string& key, int index);
    void press(Form form, const std::string& key);
    // The room form's "Choose backup file" button: the app asks for a file
    // in this folder and sets the "groupBackupFile" field.
    static constexpr const char* browseKey = "groupBrowseBackup";
    static constexpr const char* backupFileKey = "groupBackupFile";
    const std::string& backupDirectory() const { return backups_; }

private:
    struct State;
    std::unique_ptr<State> d;
    std::string backups_;
};

} // namespace comic_native
