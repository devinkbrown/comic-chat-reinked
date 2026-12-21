// SPDX-License-Identifier: MIT
#pragma once
// The IRC conversation shared by the native GTK 4 and macOS interfaces. It
// owns no socket: the interface opens the connection with its platform's
// networking (GIO or Network.framework, both with Happy Eyeballs), passes the
// bytes it reads to receive(), and writes what the session hands to send.
// TLS 1.3 runs through ArmorTLS, which offers the post-quantum hybrid
// X25519MLKEM768 key exchange and AES-256-GCM first.
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../comic_data.h"
#include "../floodguard.h"
#include "../ircv3.h"
#include "../sysinfo.h"
#include "../version.h"

#include <chrono>

struct cc_armor_client;
namespace comic_script { class Manager; }

namespace comic_native {

struct SavedServer {
    std::string network, host;
    int port = 6697;
    bool tls = true;
    std::string channel;
    // Accept a certificate that does not check out (still encrypted).
    bool insecure = false;
    // The account to sign in to; the password is asked for each time.
    std::string account;
    // "" signs in with the account's password; "EXTERNAL" with the client
    // certificate (SASL EXTERNAL), which needs no account or password.
    std::string mechanism;
    // A PEM file holding a client certificate and its private key, sent when
    // the server asks for one (CertFP, SASL EXTERNAL). Only the path is saved.
    std::string certificate;
    // A server certificate to trust by its SHA-256 fingerprint, for a server
    // with its own certificate: 64 hex digits, colons allowed. It replaces
    // the certificate authority check and is verified.
    std::string pin;
};

// The 32 bytes of a SHA-256 fingerprint typed as hex (colons, spaces and
// dashes allowed), or empty when it is not one.
std::string parseFingerprint(const std::string& text);
// "AB:CD:…", for showing a fingerprint.
std::string hexFingerprint(const std::string& digest);

// Today's servers; the ones Comic Chat shipped with are gone.
std::vector<SavedServer> defaultServers();
std::string serverLabel(const SavedServer& server);

enum class SpeechMode { say = 0, think = 1, whisper = 2, action = 3 };

class IrcSession {
public:
    struct Options {
        std::string host, nick, channel;
        bool tls = true;
        bool insecure = false;
        // DER-encoded trust anchors for verified TLS.
        std::vector<std::string> roots;
        // Flood protection, owned by the window so ignores outlast a connection.
        comic_flood::Guard* flood = nullptr;
        // Scripts, owned by the window: they see every line after flood
        // protection, and a ^ handler can keep a message off screen.
        comic_script::Manager* scripts = nullptr;
        // People to be told about when they come online or leave (MONITOR),
        // sent once the server says it supports MONITOR.
        std::vector<std::string> watch;
        // Stay in every room joined. Unset, joining a room leaves the one
        // you were in, as the original does.
        bool multipleRooms = false;
        // Sign in to an account (an Onyx account, or services that take SASL):
        // SCRAM-SHA-512, SCRAM-SHA-256, then PLAIN, and only over TLS whose
        // certificate was verified. The password is wiped once used. An
        // Onyx account with two-factor sign-in asks for its code through
        // Events::secondFactor after registration.
        std::string account, password;
        // "" (password: SCRAM, then PLAIN) or "EXTERNAL" (the client certificate).
        std::string mechanism;
        // PEM client certificate and key, wiped once handed to TLS.
        std::string identityPem;
        // A trusted server certificate's SHA-256 (32 bytes): checked instead
        // of the certificate authorities, and then the connection is verified.
        std::string pinned;
        // More rooms to join once registered, after channel: the rooms open
        // when a dropped connection is made again.
        std::vector<std::string> rooms;
        // Ask for each room's recent messages when it is first shown, on
        // servers with draft/chathistory.
        bool history = true;
        // The interface has protected rooms (ProtectedBridge), for what
        // speechBlocked() suggests in a room that requires encryption.
        bool protectedRooms = false;
        // Optional IRC username (ident) and real name (GECOS) sent in USER.
        // Empty values fall back to the nickname and COMIC_CHAT_PRODUCT.
        std::string ident, realName;
    };
    // Room events (joined, left, names, userJoined, userLeft, message,
    // topic, backdrop) concern the room eventRoom() names while they run.
    // A message about a member in several rooms (a quit) comes once for each.
    struct Events {
        std::function<void(std::string_view bytes)> send;          // to the socket
        std::function<void(const std::string& text)> status;       // status tab
        std::function<void(const std::string& protection, bool verified, bool postQuantum)> secured;
        std::function<void(const std::string& network)> network;
        std::function<void(const std::string& channel)> joined;
        std::function<void(const std::string& channel)> left;
        std::function<void(const std::vector<std::string>& nicks)> names;
        std::function<void(const std::string& nick)> userJoined;
        std::function<void(const std::string& nick, const std::string& reason)> userLeft;
        std::function<void(const std::string& from, const std::string& to)> renamed;
        // text keeps the Comic Chat pose annotation, if any, for the comic engine.
        std::function<void(const std::string& nick, const std::string& text, bool action, bool self)> message;
        std::function<void(const std::string& reason)> closed;      // close the socket
        // The comic engine's "# Appears as" for the room (noted as sent), and
        // the character's wire name for private replies.
        std::function<std::string()> announce;
        std::function<std::string()> character;
        // A room operator (who) or the room's "bk" property (who empty) set
        // the room's backdrop: an art name such as "field".
        std::function<void(const std::string& who, const std::string& backdrop)> backdrop;
        // Your profile, for "# GetInfo" (empty: the original's default line).
        std::function<std::string()> profile;
        // A profile you asked for with requestProfile() arrived.
        std::function<void(const std::string& nick, const std::string& profile)> profileArrived;
        // You became, or stopped being, an operator of the room in focus.
        std::function<void(bool isOperator)> operatorChanged;
        // Optional; unset, these go to the status tab as before.
        // A private message (or /me) to you; a notice stays in the status tab.
        std::function<void(const std::string& from, const std::string& text, bool action)> privateMessage;
        // The room's topic: on joining (setter empty) and when someone changes it.
        std::function<void(const std::string& setter, const std::string& topic)> topic;
        // LIST replies: the start, each room, and the end.
        std::function<void()> listBegin;
        std::function<void(const std::string& room, int people, const std::string& topic)> listEntry;
        std::function<void()> listEnd;
        // 324: a room's modes ("+ntk") and the arguments of those that take one.
        std::function<void(const std::string& room, const std::string& modes,
                           const std::vector<std::string>& arguments)> roomModes;
        // The server marked you away (305/306).
        std::function<void(bool away)> away;
        // What else happens in the room (eventRoom()). Optional: unset, a
        // kick comes through userLeft and the rest go to the status tab.
        // kicked replaces userLeft for that member.
        std::function<void(const std::string& by, const std::string& nick, const std::string& reason)> kicked;
        std::function<void(const std::string& by, const std::string& change)> modeChanged;
        std::function<void(const std::string& from, const std::string& text)> roomNotice;
        // mIRC-style event lines, each with the window it belongs in. Set,
        // joins, parts, quits, nick and mode changes, kicks, topics, notices,
        // invites, CTCP replies and server numerics arrive here and are no
        // longer also sent to status. Messages and private messages are not
        // repeated here.
        struct Echo {
            // active: the window in front. query: only if one is open with target.
            enum class Where { status, active, room, query };
            enum class Kind { info, join, part, quit, nick, mode, kick, topic, notice, invite, whois, ctcp, error, motd };
            Where where = Where::status;
            Kind kind = Kind::info;
            std::string target;  // the room or nick
            std::string who;     // a notice's sender
            std::string text;
        };
        std::function<void(const Echo&)> echo;
        // A member's status or away state changed (needs echo).
        std::function<void()> memberChanged;
        // Who set the room's topic and when (seconds since 1970): after
        // joining and on each change.
        std::function<void(const std::string& room, const std::string& setter, long long when)> topicSet;
        // The round trip to the server, measured every 30 seconds.
        std::function<void(int milliseconds)> lag;
        // MONITOR: a watched person came online or left.
        std::function<void(const std::string& nick, bool online)> watched;
        // The account needs its two-factor code: ask for it, then call
        // submitSecondFactor() or cancelSecondFactor(). Unset, sign-in stops.
        std::function<void(const std::string& account)> secondFactor;
        // Earlier messages of the room (eventRoom()), oldest first.
        std::function<void(const std::vector<ircv3::HistoryEntry>& entries)> history;
        // The Onyx encryption policy of the room in focus changed. Speaking is
        // possible only when canSpeak() says so.
        std::function<void(const std::string& room, ircv3::RoomEncryption encryption)> policy;
        // Message actions (IRCv3 message-tags) in the room (eventRoom()): an
        // author edited a message (+draft/edit), someone reacted to one
        // (+draft/react or +draft/unreact), or an operator removed one
        // (REDACT). id is the message's msgid.
        std::function<void(const std::string& nick, const std::string& id, const std::string& text)> edited;
        std::function<void(const std::string& nick, const std::string& id, const std::string& emoji, bool add)> reaction;
        std::function<void(const std::string& id)> removed;
        // A member of the room (eventRoom()) started (active) or stopped
        // typing: +typing on TAGMSG, and a message from them ends it.
        std::function<void(const std::string& nick, bool active)> typing;
        // Every live message from the server, after the session has handled
        // it (calls watch these for their signalling).
        std::function<void(const ircv3::Message& message)> line;
    };

    IrcSession(Options options, Events events);
    ~IrcSession();
    IrcSession(const IrcSession&) = delete;
    IrcSession& operator=(const IrcSession&) = delete;

    // The socket is connected: start TLS or registration.
    void connected();
    // Bytes read from the socket.
    void receive(std::string_view bytes);
    // The socket closed or failed.
    void disconnected(const std::string& reason);

    // Sends a line to the room in focus. annotation is the comic engine's pose
    // prefix (empty for plain speech); announcement, when set, goes first.
    void say(const std::string& text, SpeechMode mode, const std::string& annotation = {},
             const std::string& announcement = {});
    void join(const std::string& channel);
    // Puts a joined room in focus: what you say, the room tools and
    // isOperator() then mean that room. False for a room not joined.
    bool focus(const std::string& room);
    // The rooms joined, in the order they were joined.
    std::vector<std::string> rooms() const { return roster_.rooms(); }
    // The room the room event being delivered concerns.
    const std::string& eventRoom() const { return eventRoom_; }
    // Members of a joined room.
    std::vector<std::string> members(const std::string& room) const { return roster_.members(room); }
    // Tells the room which character you are, as the original does on
    // joining and when you change character.
    void announceCharacter();
    // Asks a member for their profile ("# GetInfo"); the answer comes to
    // Events::profileArrived (at once for your own). Unasked answers are
    // dropped, as in the original. False when nothing was asked.
    bool requestProfile(const std::string& nick);
    // Gives the room your backdrop, for every Comic Chat user in it. Only a
    // room operator can; false when you are not one.
    bool syncBackdrop(const std::string& backdrop);
    // Whether you, or a member, are a room operator.
    bool isOperator() const { return roster_.is_operator(nick_); }
    bool isOperator(const std::string& nick) const { return roster_.is_operator(nick); }
    // Leaves a room: the one in focus when room is empty.
    void part(const std::string& room = {});
    void quit();
    // Room > Room List: asks for the server's rooms (Events::list*).
    void listRooms();
    // Room > Room Properties: asks for the room's modes (Events::roomModes);
    // a room operator sets the topic and modes ("-t+l 10").
    void requestModes();
    bool setTopic(const std::string& topic);
    bool setModes(const std::string& change);
    // Member actions. Operator ones are false (and send nothing) unless you
    // are a room operator. memberMode is "+o", "-o", "+v" or "-v".
    void whois(const std::string& nick);
    void invite(const std::string& nick, const std::string& room = {});
    bool memberMode(const std::string& nick, const std::string& mode);
    bool kick(const std::string& nick, const std::string& reason = {});
    bool ban(const std::string& nick, const std::string& reason = {});
    // A private message (Events::message does not echo it).
    void sendPrivate(const std::string& nick, const std::string& text);
    // The member's status symbol in a joined room, or 0.
    char symbol(const std::string& room, const std::string& nick) const { return roster_.symbol(room, nick); }
    // Whether the server has said this person is away (away-notify and WHO).
    bool isAway(const std::string& nick) const { return awayNicks_.count(fold(nick)) > 0; }
    // A CTCP request ("PING", "VERSION", "TIME"); the reply comes to echo.
    void ctcp(const std::string& nick, const std::string& command);
    // Away with a message, or back when it is empty.
    void setAway(const std::string& message);
    // Adds people to, or removes them from, MONITOR.
    void watch(const std::vector<std::string>& nicks, bool add);
    bool monitorSupported() const { return monitorSupported_; }
    void raw(const std::string& line);
    // Two-factor sign-in: the code from the authenticator (6 to 8 digits),
    // or giving up. False when no code was asked for or it is not digits.
    bool submitSecondFactor(const std::string& code);
    void cancelSecondFactor();
    bool waitingForSecondFactor() const { return secondFactor_ && !identifyPending_; }
    // Asks for earlier messages of the room in focus. False when the server
    // keeps none, a request is on its way, or there is no more.
    bool requestHistory();
    bool historyAvailable() const;
    // While Events::message runs: the message's msgid and the msgid it
    // replies to (+draft/reply), each empty when there is none. Your own
    // messages have one only on servers with echo-message.
    std::string messageId() const;
    std::string replyTo() const;
    // Message actions in the room in focus. Each is false, and sends nothing,
    // when the server or room does not allow it.
    bool canTag() const;     // replies and reactions: message-tags, plain room
    bool canEdit() const;    // draft/message-editing
    bool canRemove() const;  // draft/message-redaction, signed in (operators only, the server checks)
    bool reply(const std::string& id, const std::string& text, const std::string& annotation = {},
               const std::string& announcement = {});
    bool editMessage(const std::string& id, const std::string& text);
    bool react(const std::string& id, const std::string& emoji, bool add);
    bool removeMessage(const std::string& id);
    static bool safeId(const std::string& id);
    // The server's and your client certificate's SHA-256 ("AB:CD:…"), once
    // TLS is up; empty without TLS or a client certificate.
    const std::string& serverFingerprint() const { return serverFp_; }
    const std::string& clientFingerprint() const { return clientFp_; }
    bool pinnedCertificate() const { return !options_.pinned.empty(); }
    // Tells the room in focus you are typing (or stopped): a +typing TAGMSG,
    // on servers with message-tags. The caller keeps it to one every few
    // seconds. False when nothing was sent.
    bool sendTyping(bool active);
    // MARKREAD: marks the room in focus read up to its newest message, for
    // your other devices (draft/read-marker, signed in to an account).
    bool canMarkRead() const;
    bool markRead();
    // Whether what you type may go to the room in focus: on Onyx servers only
    // once the room's policy, read over verified TLS, allows plain messages.
    bool canSpeak() const;
    // Why canSpeak() is false, for the status line (empty when it is true).
    std::string speechBlocked() const;
    // Onyx: whether this connection can start a native room call in the room
    // in focus (verified TLS, a server name, a policy allowing it).
    bool canCall() const;
    bool onyx() const { return policy_.active(); }
    // Protected (end-to-end encrypted) Onyx rooms, which ProtectedBridge runs.
    // groupVerified: signed in to account() with a password over verified
    // TLS, on an Onyx server whose name is known. groupCapable: and the
    // server enabled the group capabilities. groupRequired: and the room in
    // focus requires encryption.
    bool groupVerified() const;
    bool groupCapable() const;
    bool groupRequired() const;
    const std::string& account() const { return options_.account; }
    // Asks for the group capabilities (onyx/e2ee and what it needs).
    bool requestGroupFeatures();
    // Holds the room policy while a new protected room is set up, then reads it.
    void holdPolicy();
    void readPolicy();
    // An Onyx control or device directory line (E2EEKEY, E2EEGROUP...),
    // written at once; false unless groupVerified().
    bool sendOnyxCommand(const std::string& line);
    // A group commit or welcome, or a sealed message, for the room in focus,
    // written at once; false unless it is one and groupRequired().
    bool sendSealed(const std::string& line);
    // The registration server's name (the prefix of its 001).
    const std::string& serverName() const { return server_; }
    // Sends lines held back by flood pacing; call it often (every 40 ms or so).
    void tick();
    std::size_t queued() const { return outbox_.size(); }

    const std::string& nick() const { return nick_; }
    // The room in focus, or empty.
    const std::string& channel() const { return roster_.channel(); }
    const std::string& networkName() const { return network_; }
    bool registered() const { return registered_; }
    // Whether this connection got as far as joining its rooms (signed in,
    // two-factor done): a dropped connection that had is worth making again.
    bool wasReady() const { return ready_; }
    // Traffic and connection numbers for /sysinfo client (client name,
    // rooms and people are the interface's to fill in).
    comic_sysinfo::ClientStats stats() const;

private:
    Options options_;
    Events events_;
    cc_armor_client* tls_ = nullptr;
    bool secure_ = false, registered_ = false, closing_ = false;
    std::string nick_, network_, eventRoom_;
    ircv3::LineBuffer lines_;
    ircv3::Capabilities caps_;
    std::unique_ptr<ircv3::Scram> scram_;
    bool scramAnswered_ = false, scramFinalAck_ = false, signedIn_ = false;
    // Two-factor: the code is asked for after 001; the server's reply to
    // IDENTIFY (from the registration server only) completes it.
    bool secondFactor_ = false, identifyPending_ = false, ready_ = false;
    std::chrono::steady_clock::time_point identifyDeadline_{};
    bool secondFactorReply(const ircv3::Message& message);
    void joinRooms();
    std::string server_;
    // The room in focus's Onyx policy and history (one room at a time, as
    // the Qt client keeps them).
    ircv3::RoomPolicy policy_;
    ircv3::ChannelHistory history_;
    std::set<std::string> historyAsked_;   // folded rooms
    std::chrono::steady_clock::time_point historyDeadline_{};
    std::set<std::string> announcePending_;  // folded rooms whose announcement waits for their policy
    std::string historyRoom_;              // the room policy_ and history_ follow
    std::map<std::string, std::string> latestTime_;  // folded room -> newest server-time seen
    const ircv3::Message* handling_ = nullptr;  // the message being handled
    std::string serverFp_, clientFp_;
    bool authWanted() const { return !options_.account.empty() || options_.mechanism == "EXTERNAL"; }
    std::string tag(const char* name) const;
    void speak(const std::string& tags, const std::string& text, const std::string& annotation,
               const std::string& announcement);
    std::set<std::string> wantedCapabilities() const;
    void selectRoom(const std::string& room);
    void autoHistory();
    bool roomAllowed(const std::string& room) const;
    std::string authMechanisms() const;
    bool signIn();  // false: stop, the connection has failed
    bool authPayload();
    void sendAuthenticate(std::string& raw);
    void forgetPassword();
    std::map<std::string, std::vector<std::string>> pendingNames_;  // folded room -> NAMES so far
    std::string protection_;
    std::uint64_t bytesIn_ = 0, bytesOut_ = 0, linesIn_ = 0, linesOut_ = 0;
    std::chrono::steady_clock::time_point registeredAt_{};
    std::deque<std::string> outbox_;    // your own lines, paced against excess flood
    // From the server's 005: member symbols, channel types, STATUSMSG and
    // how names compare (Solanum rfc1459, UnrealIRCd and InspIRCd 4 ascii).
    ircv3::ServerSyntax syntax_;
    std::string casemapping_ = "rfc1459";
    unsigned nickAttempts_ = 0;     // nicknames refused before registration
    std::set<std::string> comicPeers_;  // folded nicks whose announcement we answered
    std::map<std::string, int> profileRequests_;  // folded nick -> answers still expected
    ircv3::Session roster_;         // the rooms' members and their status, for operators
    std::map<std::string, comic_data::BackdropPairs> backdropPairs_;  // folded room: one event per backdrop, not per copy
    bool operator_ = false;         // last reported to Events::operatorChanged
    // Runs a room event for room.
    template <class Event, class... Args> void roomEvent(const std::string& room, const Event& event, Args&&... args) {
        if (!event) return;
        std::string outer = std::exchange(eventRoom_, room);  // events may nest (a reply echoed)
        event(std::forward<Args>(args)...);
        eventRoom_ = std::move(outer);
    }
    bool monitorSupported_ = false, watchSent_ = false;
    std::set<std::string> awayNicks_, pendingWho_;
    std::chrono::steady_clock::time_point pinged_{};  // the last lag PING
    long long pingToken_ = 0;                          // 0: none waiting  // folded
    void echo(Events::Echo::Where where, Events::Echo::Kind kind, const std::string& target,
              const std::string& text, const std::string& who = {});
    // The server lines that only make an event line (membership, numerics).
    void echoLine(const ircv3::Message& m, const ircv3::Session::Change& change);
    void noteOperator();
    // A private comic data message ("# GetCharInfo" and the like): answered
    // and kept out of the status tab. True when it was one.
    bool privateComicData(const std::string& who, const std::string& text);
    void answerComicUser(const std::string& who);
    std::string fold(const std::string& name) const { return ircv3::fold_name(name, casemapping_); }
    // The line being handled, for scripts; whether they have seen it, and
    // whether flood protection held it back (then they do not).
    const std::string* line_ = nullptr;
    bool scriptsSaw_ = false, held_ = false;
    // Hands the line to scripts; true when one of them hid it.
    bool scripted();

    void writeLine(const std::string& line);
    std::string userRegistrationLine() const;
    // Lines written while handling one read, one tick or one thing you say
    // leave together: one TLS record batch and one socket write.
    struct Batch {
        explicit Batch(IrcSession& session) : session(session) { ++session.batching_; }
        ~Batch() { if (--session.batching_ == 0) session.flushOut(); }
        Batch(const Batch&) = delete;
        Batch& operator=(const Batch&) = delete;
        IrcSession& session;
    };
    void flushOut();
    std::string plainOut_;
    int batching_ = 0;
    void queue(const std::string& line);
    // Runs an incoming event past flood protection; true when it should be hidden.
    bool flooded(comic_flood::Event event, const std::string& prefix, const std::string& text = {});
    void writeWire(const void* data, size_t size);
    void handleTls(const char* error, const void* output);
    void plain(std::string_view bytes);
    void handle(const ircv3::Message& message);
    void fail(const std::string& reason);
    static std::string nickOf(const std::string& prefix);
};

// Reads a PEM bundle (such as /etc/ssl/cert.pem) into DER certificates.
std::vector<std::string> readPemBundle(const std::string& path);

} // namespace comic_native
