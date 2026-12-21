// SPDX-License-Identifier: MIT
#include "irc_session.h"

#include "../scripting.h"

#include "../../../armortls/armor_tls.h"

#include <algorithm>
#include <cctype>
#include <random>
#if defined(__APPLE__)
#include <sys/random.h>
#elif !defined(_WIN32)
#include <unistd.h>
#endif
#include <ctime>
#include <fstream>
#include <sstream>

namespace comic_native {

std::vector<SavedServer> defaultServers() {
    // irc.koach.com's certificate names another host, so its TLS port is used
    // without checking the certificate.
    return {{"Eshmaki", "eshmaki.me", 6697, true, "#root", false},
            {"Koach", "irc.koach.com", 6697, true, "", true}};
}

std::string serverLabel(const SavedServer& server) {
    std::string label = (server.network.empty() ? server.host : server.network) + " — " + server.host + ":" +
                        std::to_string(server.port);
    if (!server.channel.empty()) label += "  " + server.channel;
    if (server.tls) label += server.insecure ? "  (TLS, unchecked)" : "  (TLS)";
    return label;
}

namespace {
cc_armor_bytes bytesOf(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}
// ASCII case-insensitive comparison, for account names.
bool sameWord(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}
} // namespace

std::set<std::string> IrcSession::wantedCapabilities() const {
    std::set<std::string> wanted{"multi-prefix", "server-time", "message-tags", "chghost"};
    // Room history arrives in labelled batches.
    if (options_.history) wanted.insert({"batch", "draft/chathistory", "labeled-response"});
    // Your own messages come back with their msgid, for replies and edits.
    wanted.insert({"echo-message", "draft/message-editing"});
    // Read markers and removing messages belong to an account.
    if (authWanted()) wanted.insert({"draft/read-marker", "draft/message-redaction"});
    // Protected rooms attribute messages to accounts.
    if (!options_.account.empty()) wanted.insert({"account-notify", "account-tag"});
    // Away members are marked in the member list.
    if (events_.echo) wanted.insert("away-notify");
    return wanted;
}

// A server-time tag that may go back into a line as it is.
static bool timestampSafe(const std::string& time) {
    if (time.empty() || time.size() > 40) return false;
    for (const char c : time)
        if (!std::isdigit(static_cast<unsigned char>(c)) && c != '-' && c != ':' && c != '.' && c != 'T' && c != 'Z' && c != '+')
            return false;
    return true;
}

std::vector<std::string> readPemBundle(const std::string& path) {
    std::ifstream file(path);
    std::vector<std::string> out;
    std::string line, body;
    bool inside = false;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "-----BEGIN CERTIFICATE-----") { inside = true; body.clear(); continue; }
        if (line == "-----END CERTIFICATE-----") {
            inside = false;
            if (auto der = ircv3::base64_decode(body); der && !der->empty()) out.push_back(std::move(*der));
            continue;
        }
        if (inside) body += line;
    }
    return out;
}

IrcSession::IrcSession(Options options, Events events)
    : options_(std::move(options)), events_(std::move(events)), nick_(options_.nick) {
    // A pinned certificate is verified, so it overrides accepting any.
    if (options_.pinned.size() != 32) options_.pinned.clear();
    if (!options_.pinned.empty()) options_.insecure = false;
    if (options_.mechanism != "EXTERNAL") options_.mechanism.clear();
}

IrcSession::~IrcSession() {
    cc_armor_destroy(tls_);
    std::fill(options_.identityPem.begin(), options_.identityPem.end(), '\0');
}

std::string parseFingerprint(const std::string& text) {
    std::string digits;
    for (const char c : text) {
        if (c == ':' || c == ' ' || c == '-' || c == '\t') continue;
        if (!std::isxdigit(static_cast<unsigned char>(c))) return {};
        digits += c;
    }
    if (digits.size() != 64) return {};
    std::string out;
    for (size_t i = 0; i < 64; i += 2) out += char(std::stoi(digits.substr(i, 2), nullptr, 16));
    return out;
}

std::string hexFingerprint(const std::string& digest) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : digest) {
        if (!out.empty()) out += ':';
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}

std::string IrcSession::nickOf(const std::string& prefix) {
    const auto bang = prefix.find('!');
    return bang == std::string::npos ? prefix : prefix.substr(0, bang);
}

void IrcSession::fail(const std::string& reason) {
    if (closing_) return;
    closing_ = true;
    if (events_.status) events_.status(reason);
    if (events_.closed) events_.closed(reason);
}

comic_sysinfo::ClientStats IrcSession::stats() const {
    comic_sysinfo::ClientStats s;
    s.network = network_.empty() ? options_.host : network_;
    s.security = options_.tls ? (protection_.empty() ? std::string("TLS") : protection_) : std::string("not encrypted");
    if (registered_)
        s.connectedSeconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - registeredAt_).count();
    s.bytesIn = bytesIn_;
    s.bytesOut = bytesOut_;
    s.linesIn = linesIn_;
    s.linesOut = linesOut_;
    s.rooms = int(roster_.rooms().size());
    return s;
}

void IrcSession::writeWire(const void* data, size_t size) {
    bytesOut_ += size;
    if (size && events_.send) events_.send(std::string_view(static_cast<const char*>(data), size));
}

void IrcSession::writeLine(const std::string& line) {
    if (closing_ || line.empty()) return;
    ++linesOut_;
    if (tls_ && !secure_) return;
    plainOut_ += line;
    plainOut_ += "\r\n";
    if (!batching_) flushOut();
}

void IrcSession::flushOut() {
    if (plainOut_.empty()) return;
    std::string wire;
    wire.swap(plainOut_);
    if (!closing_) {
        if (!tls_) writeWire(wire.data(), wire.size());
        else {
            // ArmorTLS seals as many records as the batch needs.
            cc_armor_output out{};
            if (const char* error = cc_armor_send(tls_, bytesOf(wire), &out)) fail(std::string("TLS failed: ") + error);
            else writeWire(out.wire.data, out.wire.size);
        }
    }
    // The batch may hold a password (PASS, AUTHENTICATE): wipe it.
    std::fill(wire.begin(), wire.end(), '\0');
}

void IrcSession::queue(const std::string& line) {
    if (closing_ || line.empty()) return;
    outbox_.push_back(line);
    tick();
}

void IrcSession::tick() {
    Batch batch(*this);
    const auto now = std::chrono::steady_clock::now();
    if (identifyPending_ && now > identifyDeadline_) {
        fail("The server did not answer the two-factor code");
        return;
    }
    if (historyDeadline_ != std::chrono::steady_clock::time_point{} && now > historyDeadline_) {
        historyDeadline_ = {};
        history_.expire();
        if (events_.status) events_.status("The room history request timed out");
    }
    if (events_.lag && registered_ && !closing_ && now - pinged_ >= std::chrono::seconds(30)) {
        pinged_ = now;
        pingToken_ = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        writeLine("PING :cc-lag-" + std::to_string(pingToken_));
    }
    while (!outbox_.empty() && !closing_) {
        const std::size_t bytes = outbox_.front().size() + 2;
        if (options_.flood && options_.flood->sendDelay(bytes).count() > 0) return;
        if (options_.flood) options_.flood->sent(bytes);
        const std::string line = std::move(outbox_.front());
        outbox_.pop_front();
        writeLine(line);
    }
}

bool IrcSession::flooded(comic_flood::Event event, const std::string& prefix, const std::string& text) {
    if (!options_.flood || prefix.empty()) return false;
    const std::string who = nickOf(prefix);
    if (fold(who) == fold(nick_)) return false;
    const auto bang = prefix.find('!');
    const std::string userhost = bang == std::string::npos ? std::string() : prefix.substr(bang + 1);
    const auto verdict = options_.flood->incoming(event, who, userhost, text);
    if (verdict.ignoredNow && events_.status)
        events_.status("Flood protection: ignoring " + verdict.mask + " (" + who + ") for " +
                       std::to_string(options_.flood->settings().ignoreMinutes) + " minutes for flooding with " +
                       verdict.reason + ". /unignore " + who + " lets them back.");
    return verdict.drop;
}

void IrcSession::connected() {
    Batch batch(*this);
    if (options_.mechanism == "EXTERNAL" && (!options_.tls || options_.identityPem.empty())) {
        fail("Signing in with a client certificate needs TLS and a certificate file");
        return;
    }
    // A password goes only where the server has proved who it is.
    if (!options_.account.empty() && options_.mechanism.empty() && (!options_.tls || options_.insecure)) {
        forgetPassword();
        fail(options_.tls ? "Account sign-in needs a verified certificate; it is off for this server"
                          : "Account sign-in needs TLS; turn it on for this server");
        return;
    }
    if (!options_.tls) {
        if (events_.status) events_.status("Connected to " + options_.host + " (not encrypted); registering " + nick_ + "…");
        writeLine(caps_.begin(wantedCapabilities(), authMechanisms()));
        writeLine("NICK " + nick_);
        writeLine(userRegistrationLine());
        return;
    }
    std::vector<cc_armor_bytes> roots;
    for (const auto& root : options_.roots) roots.push_back(bytesOf(root));
    // Unchecked mode still needs one anchor to create the client; it is not used.
    static const std::string placeholder("\x30\x03\x02\x01\x00", 5);
    if (roots.empty() && (options_.insecure || !options_.pinned.empty())) roots.push_back(bytesOf(placeholder));
    if (roots.empty()) { fail("No trusted certificate authorities were found for TLS"); return; }
    if (const char* error = cc_armor_create(&tls_, bytesOf(options_.host), roots.data(), roots.size(),
                                            std::int64_t(std::time(nullptr)), 0)) {
        fail(std::string("TLS could not start: ") + error);
        return;
    }
    if (!options_.identityPem.empty()) {
        std::uint8_t fingerprint[32];
        const char* error = cc_armor_set_client_identity(tls_, bytesOf(options_.identityPem), fingerprint);
        std::fill(options_.identityPem.begin(), options_.identityPem.end(), '\0');
        options_.identityPem.clear();
        if (error) { fail(std::string("The client certificate could not be used: ") + error); return; }
        clientFp_ = hexFingerprint(std::string(reinterpret_cast<const char*>(fingerprint), sizeof fingerprint));
    }
    // A pin replaces the certificate authority check; the fingerprint is
    // compared once the handshake is done.
    if (options_.insecure || !options_.pinned.empty()) {
        if (const char* error = cc_armor_allow_unverified(tls_)) { fail(std::string("TLS could not start: ") + error); return; }
    }
    if (events_.status) events_.status("TLS 1.3 handshake with " + options_.host + "…");
    cc_armor_output out{};
    handleTls(cc_armor_start(tls_, &out), &out);
}

void IrcSession::handleTls(const char* error, const void* output) {
    if (error) { fail(std::string("TLS failed: ") + error); return; }
    const auto& out = *static_cast<const cc_armor_output*>(output);
    writeWire(out.wire.data, out.wire.size);
    if (out.ready && !secure_) {
        std::uint8_t fingerprint[32];
        if (cc_armor_peer_fingerprint(tls_, fingerprint) == 1)
            serverFp_ = hexFingerprint(std::string(reinterpret_cast<const char*>(fingerprint), sizeof fingerprint));
        if (!options_.pinned.empty() &&
            (serverFp_.empty() || std::string(reinterpret_cast<const char*>(fingerprint), sizeof fingerprint) != options_.pinned)) {
            fail(options_.host + " presented a different certificate than the trusted one (SHA-256 " + serverFp_ +
                 "); the connection was closed");
            return;
        }
        secure_ = true;
        uint16_t group = 0, suite = 0;
        const bool known = cc_armor_session_info(tls_, &group, &suite) == 1;
        const char* text = known ? cc_armor_describe(group, suite) : nullptr;
        const std::string protection = text ? text : "TLS 1.3";
        const bool pq = known && cc_armor_group_is_post_quantum(group);
        protection_ = protection + (pq && protection.find("post-quantum") == std::string::npos ? ", post-quantum" : "");
        if (events_.secured) events_.secured(protection, !options_.insecure, pq);
        if (events_.status)
            events_.status((options_.insecure ? "Encrypted, certificate not checked (SHA-256 " + serverFp_ + "): "
                            : !options_.pinned.empty() ? std::string("Encrypted, trusted certificate: ")
                            : std::string("Encrypted: ")) + protection);
        writeLine(caps_.begin(wantedCapabilities(), authMechanisms()));
        writeLine("NICK " + nick_);
        writeLine(userRegistrationLine());
    }
    if (out.plain.size) plain(std::string_view(reinterpret_cast<const char*>(out.plain.data), out.plain.size));
    if (out.peer_closed) fail("The server closed the connection");
}

std::string IrcSession::userRegistrationLine() const {
    std::string cleanIdent;
    for (unsigned char c : options_.ident) {
        if (c <= ' ' || c == ':' || c == 0x7f) continue;
        if (cleanIdent.size() >= 64) break;
        cleanIdent.push_back(static_cast<char>(c));
    }
    if (cleanIdent.empty()) cleanIdent = nick_;
    std::string cleanReal;
    for (unsigned char c : options_.realName) {
        if (c == '\r' || c == '\n' || c == '\0') continue;
        if (cleanReal.size() >= 200) break;
        cleanReal.push_back(static_cast<char>(c));
    }
    while (!cleanReal.empty() && cleanReal.back() == ' ') cleanReal.pop_back();
    size_t start = 0;
    while (start < cleanReal.size() && cleanReal[start] == ' ') ++start;
    if (start) cleanReal.erase(0, start);
    if (cleanReal.empty()) cleanReal = COMIC_CHAT_PRODUCT;
    return "USER " + cleanIdent + " 0 * :" + cleanReal;
}

void IrcSession::receive(std::string_view bytes) {
    if (closing_) return;
    Batch batch(*this);
    bytesIn_ += bytes.size();
    if (!tls_) { plain(bytes); return; }
    cc_armor_output out{};
    handleTls(cc_armor_receive(tls_, bytesOf(bytes), &out), &out);
}

void IrcSession::disconnected(const std::string& reason) {
    const bool was = closing_;
    closing_ = true;
    registered_ = false;
    secondFactor_ = identifyPending_ = false;
    forgetPassword();
    outbox_.clear();
    history_.select({});
    historyDeadline_ = {};
    if (options_.flood) options_.flood->reset();
    for (const auto& room : roster_.rooms()) roomEvent(room, events_.left, room);
    roster_.reset(nick_);
    pendingNames_.clear();
    awayNicks_.clear();
    pendingWho_.clear();
    pingToken_ = 0;
    pinged_ = {};
    profileRequests_.clear();
    backdropPairs_.clear();
    noteOperator();
    if (!was && events_.status) events_.status(reason.empty() ? "Disconnected" : reason);
}

void IrcSession::plain(std::string_view bytes) {
    std::vector<std::string> received;
    if (!lines_.append(bytes, received)) { fail("The server sent a line that is too long"); return; }
    for (const auto& line : received) {
        if (closing_) return;
        ++linesIn_;
        auto message = ircv3::parse(line);
        if (!message) continue;
        // History replay is shown as history and never changes live state.
        const auto replay = history_.receive(*message);
        using Kind = ircv3::HistoryResult::Kind;
        if (replay.kind != Kind::live) {
            if (replay.kind == Kind::invalid) { fail("The server sent invalid IRC batch framing"); return; }
            if (replay.kind == Kind::page || replay.kind == Kind::failed) {
                historyDeadline_ = {};
                if (replay.kind == Kind::failed) {
                    if (events_.status) events_.status(replay.detail);
                } else if (!replay.entries.empty() && !historyRoom_.empty()) {
                    roomEvent(historyRoom_, events_.history, replay.entries);
                }
            }
            continue;
        }
        line_ = &line;
        scriptsSaw_ = held_ = false;
        handling_ = &*message;
        handle(*message);
        handling_ = nullptr;
        noteOperator();
        if (!closing_ && events_.line) events_.line(*message);
        if (!closing_ && !held_) scripted();
        line_ = nullptr;
    }
}

bool IrcSession::scripted() {
    if (scriptsSaw_ || !line_ || !options_.scripts) return false;
    scriptsSaw_ = true;
    return options_.scripts->incoming(*line_);
}

void IrcSession::handle(const ircv3::Message& m) {
    const auto& p = m.parameters;
    const std::string& cmd = m.command;
    const std::string who = nickOf(m.prefix);
    auto param = [&](size_t i) { return i < p.size() ? p[i] : std::string{}; };
    const auto change = roster_.receive(m);
    using Kind = ircv3::Session::Change::Kind;
    // The joined room a parameter names, as first joined, or empty.
    auto joinedRoom = [&](const std::string& name) {
        for (const auto& room : roster_.rooms())
            if (fold(room) == fold(name)) return room;
        return std::string{};
    };
    for (const auto& reply : caps_.receive(m)) writeLine(reply);
    if (!signIn()) return;
    if (secondFactorReply(m)) return;
    {
        // Onyx room policy, read only from the server that registered us.
        const auto before = policy_.encryption();
        const std::string& self = cmd == "001" && !p.empty() ? p[0] : nick_;
        if (const auto reply = policy_.receive(m, secure_ && !options_.insecure, self)) writeLine(*reply);
        if (before != policy_.encryption()) {
            if (events_.policy) events_.policy(historyRoom_, policy_.encryption());
            if (canSpeak() && announcePending_.erase(fold(channel()))) announceCharacter();
        }
    }
    if (cmd == "CAP") return;
    if (cmd == "PING") { writeLine("PONG :" + param(0)); return; }
    // The answer to the lag PING above.
    if (cmd == "PONG" && !p.empty() && pingToken_ && param(p.size() - 1) == "cc-lag-" + std::to_string(pingToken_)) {
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const long long took = now - pingToken_;
        pingToken_ = 0;
        if (events_.lag) events_.lag(int(std::clamp<long long>(took, 0, 3600000)));
        return;
    }
    if (events_.topicSet && cmd == "333" && p.size() >= 4 && !joinedRoom(param(1)).empty())
        events_.topicSet(joinedRoom(param(1)), nickOf(param(2)), std::atoll(param(3).c_str()));
    if (events_.topicSet && cmd == "TOPIC" && p.size() >= 2 && !joinedRoom(param(0)).empty())
        events_.topicSet(joinedRoom(param(0)), nickOf(m.prefix), static_cast<long long>(std::time(nullptr)));
    if (cmd == "ERROR") { fail(param(0).empty() ? "The server ended the connection" : param(0)); return; }
    if (events_.echo) echoLine(m, change);
    if (cmd == "001") {
        registered_ = true;
        registeredAt_ = std::chrono::steady_clock::now();
        if (!param(0).empty()) nick_ = param(0);
        if (!m.prefix.empty() && m.prefix.find_first_of("!@") == std::string::npos) server_ = m.prefix;
        if (caps_.auth() == ircv3::Capabilities::Auth::second_factor) {
            secondFactor_ = true;
            if (events_.status) events_.status("Registered on " + options_.host + " as " + nick_ + "; waiting for the two-factor code");
            if (events_.secondFactor) events_.secondFactor(options_.account);
            return;
        }
        if (events_.status) events_.status("Registered on " + options_.host + " as " + nick_);
        joinRooms();
        return;
    }
    if (cmd == "005") {
        if (p.size() > 2) syntax_.apply_isupport(std::vector<std::string>(p.begin() + 1, p.end() - 1));
        for (const auto& token : p) {
            if (token.rfind("NETWORK=", 0) == 0) {
                network_ = token.substr(8);
                if (events_.network) events_.network(network_);
            }
            if (token == "CASEMAPPING=ascii" || token == "CASEMAPPING=rfc1459" || token == "CASEMAPPING=strict-rfc1459")
                casemapping_ = token.substr(12);
            if (token == "MONITOR" || token.rfind("MONITOR=", 0) == 0) monitorSupported_ = true;
        }
        if (monitorSupported_ && !watchSent_) {
            watchSent_ = true;
            watch(options_.watch, true);
        }
        return;
    }
    // Before registration a refused nickname gets another try: in use (433),
    // held after a collision (437, Solanum and UnrealIRCd) or erroneous (432).
    if ((cmd == "432" || cmd == "433" || cmd == "437") && !registered_) {
        const auto next = ircv3::alternate_nick(param(1).empty() || param(1) == "*" ? nick_ : param(1), cmd, nickAttempts_++);
        if (!next) { fail("The server refused the nickname " + nick_ + ": " + param(p.size() - 1)); return; }
        if (events_.status) events_.status(param(p.size() - 1) + " (" + param(1) + "); trying " + *next);
        nick_ = *next;
        writeLine("NICK " + nick_);
        return;
    }
    if (cmd == "353") {
        if (change.kind != Kind::members) return;
        auto& pending = pendingNames_[fold(change.room)];
        std::istringstream names(param(p.size() ? p.size() - 1 : 0));
        std::string nick;
        while (names >> nick && pending.size() < ircv3::Session::max_members) {
            std::string_view name = nick;
            syntax_.strip_prefixes(name);
            // userhost-in-names: nick!user@host
            name = name.substr(0, name.find('!'));
            if (!name.empty()) pending.emplace_back(name);
        }
        return;
    }
    if (cmd == "366") {
        const std::string room = joinedRoom(param(1));
        const auto pending = pendingNames_.find(fold(param(1)));
        if (!room.empty() && pending != pendingNames_.end()) roomEvent(room, events_.names, pending->second);
        if (pending != pendingNames_.end()) pendingNames_.erase(pending);
        return;
    }
    if (cmd == "JOIN") {
        if (change.kind == Kind::joined) {
            const std::string& room = change.room;
            pendingNames_.erase(fold(room));
            if (change.changed) {
                if (options_.flood) options_.flood->reset();
                backdropPairs_[fold(room)].reset();
                roomEvent(room, events_.joined, room);
                echo(Events::Echo::Where::room, Events::Echo::Kind::join, room, "Now talking in " + room);
                if (events_.status && !events_.echo) events_.status("Joined " + room);
                comicPeers_.clear();
                selectRoom(channel());
            }
            announceCharacter();
        } else if (change.kind == Kind::member_joined) {
            flooded(comic_flood::Event::join, m.prefix);
            roomEvent(change.room, events_.userJoined, who);
        }
        return;
    }
    if (cmd == "PART" || cmd == "KICK") {
        if (change.kind == Kind::left) {
            pendingNames_.erase(fold(change.room));
            backdropPairs_.erase(fold(change.room));
            historyAsked_.erase(fold(change.room));
            roomEvent(change.room, events_.left, change.room);
            if (events_.status && !events_.echo)
                events_.status(cmd == "KICK" ? who + " removed you from " + change.room +
                                                   (param(2).empty() ? std::string() : " (" + param(2) + ")")
                                             : "Left " + change.room);
            if (fold(historyRoom_) == fold(change.room)) selectRoom(channel());
        } else if (change.kind == Kind::member_left) {
            if (cmd == "PART") flooded(comic_flood::Event::part, m.prefix);
            if (cmd == "KICK" && events_.kicked) roomEvent(change.room, events_.kicked, who, change.who, param(2));
            else roomEvent(change.room, events_.userLeft, change.who, cmd == "KICK" ? param(2) : param(1));
        }
        return;
    }
    if (cmd == "QUIT") {
        flooded(comic_flood::Event::part, m.prefix);
        for (const auto& room : change.rooms) roomEvent(room, events_.userLeft, who, param(0));
        return;
    }
    if (cmd == "NICK") {
        if (fold(who) == fold(nick_)) nick_ = param(0);
        else flooded(comic_flood::Event::nick, m.prefix, param(0));
        if (events_.renamed) events_.renamed(who, param(0));
        return;
    }
    if ((cmd == "PROP" && p.size() >= 3) || (cmd == "818" && p.size() >= 4)) {
        const std::string room = joinedRoom(cmd == "PROP" ? param(0) : param(1));
        const std::string& key = cmd == "PROP" ? p[1] : p[2];
        if (!room.empty() && key.size() == 2 && (key[0] == 'b' || key[0] == 'B') && (key[1] == 'k' || key[1] == 'K')) {
            const auto backdrop = comic_data::backdrop_of_property(p.back());
            if (!backdrop.empty()) roomEvent(room, events_.backdrop, std::string{}, backdrop);
            return;
        }
    }
    if (cmd == "INVITE" && p.size() >= 2) {
        if (events_.status && !events_.echo) events_.status(who + " invites you to " + param(1));
        return;
    }
    if (cmd == "TOPIC" && p.size() >= 2 && !joinedRoom(param(0)).empty()) {
        if (events_.topic) roomEvent(joinedRoom(param(0)), events_.topic, who, param(1));
        else if (events_.status && !events_.echo) events_.status(who + " changed the topic of " + param(0) + " to: " + param(1));
        return;
    }
    if (cmd == "332" && p.size() >= 3 && !joinedRoom(param(1)).empty() && events_.topic) {
        roomEvent(joinedRoom(param(1)), events_.topic, std::string{}, param(2));
        return;
    }
    if (cmd == "321" && events_.listBegin) { events_.listBegin(); return; }
    if (cmd == "322" && p.size() >= 3 && events_.listEntry) {
        events_.listEntry(param(1), std::atoi(param(2).c_str()), param(3));
        return;
    }
    if (cmd == "323" && events_.listEnd) { events_.listEnd(); return; }
    if (cmd == "324" && p.size() >= 3 && events_.roomModes) {
        events_.roomModes(param(1), param(2), std::vector<std::string>(p.begin() + 3, p.end()));
        return;
    }
    if ((cmd == "305" || cmd == "306") && events_.away) events_.away(cmd == "306");
    if ((cmd == "730" || cmd == "731") && p.size() >= 2) {
        if (events_.watched) {
            std::string_view list = p.back();
            while (!list.empty()) {
                const auto comma = list.find(',');
                const std::string_view target = list.substr(0, comma);
                const std::string nick(target.substr(0, target.find('!')));
                if (!nick.empty()) events_.watched(nick, cmd == "730");
                if (comma == std::string_view::npos) break;
                list.remove_prefix(comma + 1);
            }
        }
        return;
    }
    if (cmd == "MODE" && p.size() >= 2 && syntax_.is_channel(param(0))) {
        std::string text;
        for (size_t i = 1; i < p.size(); ++i) text += (i > 1 ? " " : "") + p[i];
        const std::string room = joinedRoom(param(0));
        if (!room.empty() && events_.modeChanged) roomEvent(room, events_.modeChanged, who, text);
        else if (events_.status && !events_.echo) events_.status(who + " sets mode " + text + " on " + param(0));
        return;
    }
    // An operator removed a message (Onyx REDACT) in the room in focus.
    if (cmd == "REDACT") {
        if (signedIn_ && caps_.enabled("draft/message-redaction") && caps_.enabled("message-tags") &&
            history_.accept_redaction(m, server_) && !historyRoom_.empty())
            roomEvent(historyRoom_, events_.removed, p[1]);
        return;
    }
    // Typing notices, and the newest message time of each room for MARKREAD.
    if ((cmd == "TAGMSG" || cmd == "PRIVMSG") && !p.empty() && m.prefix.find('!') != std::string::npos) {
        const std::string room = joinedRoom(std::string(syntax_.status_target(param(0))));
        if (!room.empty()) {
            if (cmd == "PRIVMSG") {
                const auto time = m.tags.find("time");
                if (time != m.tags.end() && time->second && timestampSafe(*time->second) &&
                    (latestTime_.size() < 512 || latestTime_.count(fold(room))))
                    latestTime_[fold(room)] = *time->second;
            }
            // A reaction: +draft/react or +draft/unreact on +draft/reply.
            if (cmd == "TAGMSG" && caps_.enabled("message-tags") && roomAllowed(room)) {
                const std::string parent = tag("+draft/reply");
                const auto added = m.tags.find("+draft/react"), removed = m.tags.find("+draft/unreact");
                const auto& which = added != m.tags.end() ? added : removed;
                if (safeId(parent) && which != m.tags.end() && which->second && !which->second->empty() &&
                    which->second->size() <= 32 && which->second->find_first_of(" ;\\\r\n") == std::string::npos)
                    roomEvent(room, events_.reaction, who, parent, *which->second, added != m.tags.end());
            }
            // An edit: the new words under the original msgid.
            if (cmd == "PRIVMSG" && caps_.enabled("message-tags") && m.tags.count("+draft/edit") && p.size() >= 2) {
                const std::string original = tag("+draft/edit");
                if (safeId(original) && roomAllowed(room) && !ircv3::encrypted_room_message(m) && !scripted())
                    roomEvent(room, events_.edited, who, original, p[1]);
                return;
            }
            auto typing = m.tags.find("+typing");
            if (typing == m.tags.end()) typing = m.tags.find("+draft/typing");
            if (fold(who) != fold(nick_)) {
                if (typing != m.tags.end() && typing->second)
                    roomEvent(room, events_.typing, who, *typing->second == "active");
                else if (cmd == "PRIVMSG")
                    roomEvent(room, events_.typing, who, false);  // a message ends typing
            }
        }
        if (cmd == "TAGMSG") return;
    }
    if (cmd == "PRIVMSG" || cmd == "NOTICE") {
        // STATUSMSG (PRIVMSG @#room) still belongs to the room.
        const std::string target(syntax_.status_target(param(0)));
        std::string text = param(1);
        bool action = false;
        if (text.size() > 8 && text.rfind("\001ACTION ", 0) == 0) {
            action = true;
            text = text.substr(8);
            if (!text.empty() && text.back() == '\001') text.pop_back();
        } else if (!text.empty() && text.front() == '\001') {
            // VERSION is always answered, as in mIRC: a script can add its own
            // reply but cannot block this one. Others are answered by scripts.
            held_ = flooded(cmd == "NOTICE" ? comic_flood::Event::ctcpReply : comic_flood::Event::ctcp, m.prefix, text);
            if (!held_ && cmd == "PRIVMSG" && (text == "\001VERSION\001" || text == "\001VERSION") &&
                m.prefix.find('!') != std::string::npos && fold(who) != fold(nick_))
                queue("NOTICE " + who + " :\001VERSION " COMIC_CHAT_VERSION_REPLY "\001");
            if (!held_ && cmd == "NOTICE" && events_.echo) {
                std::string reply = text.substr(1);
                if (!reply.empty() && reply.back() == '\001') reply.pop_back();
                const auto space = reply.find(' ');
                const std::string kind = reply.substr(0, space);
                std::string value = space == std::string::npos ? std::string() : reply.substr(space + 1);
                if (kind == "PING" && !value.empty()) {
                    const long long sent = std::atoll(value.c_str());
                    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    if (sent > 0 && now >= sent && now - sent < 3600000)
                        value = std::to_string((now - sent) / 1000) + "." + std::to_string((now - sent) / 100 % 10) + " seconds";
                }
                echo(Events::Echo::Where::active, Events::Echo::Kind::ctcp, who, "[" + who + " " + kind + " reply]: " + value);
            }
            return;
        }
        // Lines from servers and services (no user@host) are never held back.
        if (m.prefix.find('!') != std::string::npos && flooded(comic_flood::Event::message, m.prefix, text)) {
            held_ = true;
            return;
        }
        const bool own = fold(who) == fold(nick_) && m.prefix.find('!') != std::string::npos;
        if (own) scriptsSaw_ = true;  // your own echo is not news to scripts
        else if (scripted()) return;
        const std::string room = joinedRoom(target);
        if (cmd == "PRIVMSG" && !action && m.prefix.find('!') != std::string::npos && fold(who) != fold(nick_)) {
            if (fold(target) == fold(nick_) && privateComicData(who, text)) return;
            if (!room.empty() && text.rfind("# Appears as ", 0) == 0) answerComicUser(who);
            // A backdrop for the room counts only from an operator; it is never
            // shown. Your own comes back with echo-message: you have it already.
            if (!room.empty() && comic_data::is_backdrop(text)) {
                const auto backdrop = comic_data::backdrop_of(text);
                if (backdrop && !backdrop->empty() && fold(who) != fold(nick_) && roster_.is_operator(room, who) &&
                    backdropPairs_[fold(room)].fresh(fold(who), text, *backdrop))
                    roomEvent(room, events_.backdrop, who, *backdrop);
                return;
            }
        }
        // Your own private message or notice, echoed back: already shown.
        if (own && room.empty() && !syntax_.is_channel(target) && fold(target) != fold(nick_)) return;
        if (cmd == "NOTICE" && events_.echo) {
            const std::string from = who.empty() ? options_.host : who;
            if (!room.empty())
                echo(Events::Echo::Where::room, Events::Echo::Kind::notice, room, text, from);
            else
                // Server notices stay in status; a person's follow you around.
                echo(m.prefix.find('!') == std::string::npos ? Events::Echo::Where::status : Events::Echo::Where::active,
                     Events::Echo::Kind::notice, from, text, from);
            if (!room.empty() && events_.roomNotice) roomEvent(room, events_.roomNotice, from, text);
            return;
        }
        if (cmd == "PRIVMSG" && !room.empty()) {
            // A sealed message is never shown as text; ProtectedBridge opens it.
            if (ircv3::encrypted_room_message(m)) {
                text = "[Encrypted room message]";
                action = false;
            }
            roomEvent(room, events_.message, who, text, action, own);
        } else if (cmd == "PRIVMSG" && events_.privateMessage && fold(target) == fold(nick_) &&
                   m.prefix.find('!') != std::string::npos) {
            events_.privateMessage(who, text, action);
        } else if (cmd == "NOTICE" && !room.empty() && events_.roomNotice) {
            roomEvent(room, events_.roomNotice, who.empty() ? options_.host : who, text);
        } else if (events_.status) {
            const std::string from = who.empty() ? options_.host : who;
            events_.status((cmd == "NOTICE" ? "-" + from + "- " : "Private message from " + from + ": ") + text);
        }
        return;
    }
    // Other numerics: show the human-readable part.
    if (!cmd.empty() && std::isdigit(static_cast<unsigned char>(cmd[0])) && p.size() > 1 && events_.status && !events_.echo) {
        std::string text;
        for (size_t i = 1; i < p.size(); ++i) text += (i > 1 ? " " : "") + p[i];
        events_.status(text);
    }
}

void IrcSession::echo(Events::Echo::Where where, Events::Echo::Kind kind, const std::string& target,
                      const std::string& text, const std::string& who) {
    if (events_.echo) events_.echo(Events::Echo{where, kind, target, who, text});
}

void IrcSession::ctcp(const std::string& nick, const std::string& command) {
    if (!registered_ || nick.empty() || nick.find_first_of(" ,\r\n") != std::string::npos ||
        command.empty() || command.find_first_of(" \r\n\001") != std::string::npos) return;
    std::string body = command;
    if (command == "PING")
        body += " " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                         std::chrono::system_clock::now().time_since_epoch()).count());
    queue("PRIVMSG " + nick + " :\001" + body + "\001");
}

// Event lines as mIRC words them.
void IrcSession::echoLine(const ircv3::Message& m, const ircv3::Session::Change& change) {
    using Where = Events::Echo::Where;
    using Kind = Events::Echo::Kind;
    using Changed = ircv3::Session::Change::Kind;
    const auto& p = m.parameters;
    const std::string& cmd = m.command;
    const std::string who = nickOf(m.prefix);
    auto param = [&](size_t i) { return i < p.size() ? p[i] : std::string{}; };
    const auto bang = m.prefix.find('!');
    const std::string address = bang == std::string::npos ? std::string() : " (" + m.prefix.substr(bang + 1) + ")";
    auto reason = [](const std::string& text) { return text.empty() ? std::string() : " (" + text + ")"; };
    auto joined = [&](const std::string& name) {
        for (const auto& room : roster_.rooms())
            if (fold(room) == fold(name)) return room;
        return std::string{};
    };
    const bool self = fold(who) == fold(nick_);

    if (cmd == "JOIN") {
        if (change.kind == Changed::member_joined)
            echo(Where::room, Kind::join, change.room, who + address + " has joined " + change.room);
        return;
    }
    if (cmd == "PART") {
        if (change.kind == Changed::left)
            echo(Where::status, Kind::part, change.room, "You have left " + change.room + reason(param(1)));
        else if (change.kind == Changed::member_left)
            echo(Where::room, Kind::part, change.room, change.who + address + " has left " + change.room + reason(param(1)));
        return;
    }
    if (cmd == "KICK") {
        if (change.kind == Changed::left)
            echo(Where::status, Kind::kick, change.room, "You were kicked from " + change.room + " by " + who + reason(param(2)));
        else if (change.kind == Changed::member_left)
            echo(Where::room, Kind::kick, change.room, change.who + " was kicked by " + who + reason(param(2)));
        return;
    }
    if (cmd == "QUIT") {
        awayNicks_.erase(fold(who));
        const std::string line = who + address + " Quit" + reason(param(0));
        for (const auto& room : change.rooms) echo(Where::room, Kind::quit, room, line);
        echo(Where::query, Kind::quit, who, line);
        return;
    }
    if (cmd == "NICK") {
        if (awayNicks_.erase(fold(who))) awayNicks_.insert(fold(param(0)));
        // nick_ still holds the old name here.
        const std::string line = self ? "Your nick is now " + param(0) : who + " is now known as " + param(0);
        for (const auto& room : change.rooms) echo(Where::room, Kind::nick, room, line);
        if (self) echo(Where::status, Kind::nick, {}, line);
        else echo(Where::query, Kind::nick, who, line);
        return;
    }
    if (cmd == "AWAY") {
        const bool changed = param(0).empty() ? awayNicks_.erase(fold(who)) > 0
                                              : awayNicks_.size() < 8192 && awayNicks_.insert(fold(who)).second;
        if (changed && events_.memberChanged) events_.memberChanged();
        return;
    }
    if (cmd == "MODE" && p.size() >= 2) {
        std::string text;
        for (size_t i = 1; i < p.size(); ++i) text += (i > 1 ? " " : "") + p[i];
        const std::string room = joined(param(0));
        if (!room.empty()) echo(Where::room, Kind::mode, room, who + " sets mode: " + text);
        else echo(Where::status, Kind::mode, param(0), who + " sets mode: " + text);
        return;
    }
    if (cmd == "TOPIC" && p.size() >= 2) {
        const std::string room = joined(param(0));
        if (!room.empty()) echo(Where::room, Kind::topic, room, who + " changes topic to '" + param(1) + "'");
        return;
    }
    if (cmd == "INVITE" && p.size() >= 2) {
        echo(Where::active, Kind::invite, who, who + address + " invites you to join " + param(1));
        return;
    }
    if (cmd.size() != 3 || !std::isdigit(static_cast<unsigned char>(cmd[0])) || p.size() < 2) return;

    // Numerics. p[0] is you.
    const int number = std::atoi(cmd.c_str());
    std::string rest;
    for (size_t i = 1; i < p.size(); ++i) rest += (i > 1 ? " " : "") + p[i];
    const std::string nick = param(1);
    auto whois = [&](const std::string& text) { echo(Where::active, Kind::whois, nick, text); };
    switch (number) {
    case 332: {
        const std::string room = joined(param(1));
        if (!room.empty()) echo(Where::room, Kind::topic, room, "Topic is '" + param(2) + "'");
        return;
    }
    case 333: {
        const std::string room = joined(param(1));
        const std::time_t at = std::time_t(std::atoll(param(3).c_str()));
        char when[64] = {};
        if (at > 0)
            if (const std::tm* local = std::localtime(&at)) std::strftime(when, sizeof when, " on %a %b %d %H:%M", local);
        if (!room.empty()) echo(Where::room, Kind::topic, room, "Set by " + nickOf(param(2)) + when);
        return;
    }
    case 352:
        // The WHO sent on joining, for who is away.
        if (pendingWho_.count(fold(param(1)))) {
            if (p.size() > 6 && !p[6].empty() && p[6][0] == 'G' && awayNicks_.size() < 8192) awayNicks_.insert(fold(p[5]));
            else if (p.size() > 6) awayNicks_.erase(fold(p[5]));
            return;
        }
        break;
    case 315:
        if (pendingWho_.erase(fold(param(1)))) {
            if (events_.memberChanged) events_.memberChanged();
            return;
        }
        break;
    case 366: {
        const std::string room = joined(param(1));
        if (!room.empty() && caps_.enabled("away-notify") && pendingWho_.insert(fold(room)).second) queue("WHO " + room);
        return;
    }
    case 353: case 324: case 329: case 321: case 322: case 323: case 730: case 731:
        return;  // shown by the member list and dialogs
    case 301: whois(nick + " is away: " + param(2)); return;
    case 305: case 306: echo(Where::active, Kind::info, {}, param(1)); return;
    case 311: case 314: whois(nick + " is " + param(2) + "@" + param(3) + " * " + param(5)); return;
    case 312: whois(nick + " using " + param(2) + " " + param(3)); return;
    case 317: {
        const long long idle = std::atoll(param(2).c_str());
        whois(nick + " has been idle " + (idle >= 60 ? std::to_string(idle / 60) + "mins " : std::string()) +
              std::to_string(idle % 60) + "secs");
        return;
    }
    case 318: whois(nick + " End of /WHOIS list."); return;
    case 319: whois(nick + " on " + param(2)); return;
    case 307: case 310: case 313: case 320: case 330: case 335: case 338: case 378: case 379: case 671: {
        std::string tail;
        for (size_t i = 2; i < p.size(); ++i) tail += " " + (number == 330 && i == 2 ? param(3) + " " + param(2) : p[i]);
        if (number == 330) tail = " " + param(3) + " " + param(2);
        whois(nick + tail);
        return;
    }
    case 341: echo(Where::active, Kind::invite, nick, "Inviting " + param(1) + " to " + param(2)); return;
    case 372: case 375: case 376: case 422: echo(Where::status, Kind::motd, {}, param(p.size() - 1)); return;
    default: break;
    }
    if (number >= 400 && number < 600) {
        // Refusals show where you are.
        echo(registered_ ? Where::active : Where::status, Kind::error, nick, rest);
        return;
    }
    echo(Where::status, Kind::info, {}, rest);
}

void IrcSession::listRooms() {
    if (registered_) queue("LIST");
}

void IrcSession::requestModes() {
    if (!channel().empty()) queue("MODE " + channel());
}

bool IrcSession::setTopic(const std::string& topic) {
    if (channel().empty() || topic.find_first_of("\r\n") != std::string::npos) return false;
    queue("TOPIC " + channel() + " :" + topic);
    return true;
}

bool IrcSession::setModes(const std::string& change) {
    if (channel().empty() || !isOperator() || change.empty() || change.find_first_of("\r\n") != std::string::npos) return false;
    queue("MODE " + channel() + " " + change);
    return true;
}

namespace {
bool plainWord(const std::string& word) {
    return !word.empty() && word.size() <= 64 && word.find_first_of(" \r\n,") == std::string::npos;
}
} // namespace

void IrcSession::whois(const std::string& nick) {
    if (registered_ && plainWord(nick)) queue("WHOIS " + nick + " " + nick);
}

void IrcSession::invite(const std::string& nick, const std::string& room) {
    const std::string where = room.empty() ? channel() : room;
    if (registered_ && plainWord(nick) && plainWord(where)) queue("INVITE " + nick + " " + where);
}

bool IrcSession::memberMode(const std::string& nick, const std::string& mode) {
    if (mode != "+o" && mode != "-o" && mode != "+v" && mode != "-v") return false;
    if (channel().empty() || !isOperator() || !plainWord(nick)) return false;
    queue("MODE " + channel() + " " + mode + " " + nick);
    return true;
}

bool IrcSession::kick(const std::string& nick, const std::string& reason) {
    if (channel().empty() || !isOperator() || !plainWord(nick) || reason.find_first_of("\r\n") != std::string::npos) return false;
    queue("KICK " + channel() + " " + nick + (reason.empty() ? std::string() : " :" + reason));
    return true;
}

bool IrcSession::ban(const std::string& nick, const std::string& reason) {
    if (channel().empty() || !isOperator() || !plainWord(nick)) return false;
    queue("MODE " + channel() + " +b " + nick + "!*@*");
    return kick(nick, reason);
}

void IrcSession::sendPrivate(const std::string& nick, const std::string& text) {
    if (!registered_ || !plainWord(nick) || text.empty() || text.find_first_of("\r\n") != std::string::npos) return;
    queue("PRIVMSG " + nick + " :" + text);
}

void IrcSession::setAway(const std::string& message) {
    if (!registered_ || message.find_first_of("\r\n") != std::string::npos) return;
    queue(message.empty() ? std::string("AWAY") : "AWAY :" + message);
}

void IrcSession::watch(const std::vector<std::string>& nicks, bool add) {
    if (!registered_ || !monitorSupported_) return;
    std::string line;
    auto flushLine = [&] {
        if (!line.empty()) queue(std::string("MONITOR ") + (add ? "+ " : "- ") + line);
        line.clear();
    };
    for (const auto& nick : nicks) {
        if (!plainWord(nick)) continue;
        if (line.size() + nick.size() > 400) flushLine();
        line += (line.empty() ? "" : ",") + nick;
    }
    flushLine();
}

void IrcSession::say(const std::string& text, SpeechMode mode, const std::string& annotation,
                     const std::string& announcement) {
    const std::string room = channel();
    if (room.empty() || text.empty()) return;
    if (!canSpeak()) {
        if (events_.status) events_.status(speechBlocked());
        return;
    }
    Batch batch(*this);
    if (mode == SpeechMode::action) {
        queue("PRIVMSG " + room + " :\001ACTION " + text + "\001");
        if (!caps_.enabled("echo-message")) roomEvent(room, events_.message, nick_, text, true, true);
        return;
    }
    speak({}, text, annotation, announcement);
}

// A line to the room in focus, after its announcement; the server's echo
// shows it when it has echo-message (with its msgid), otherwise it is shown now.
void IrcSession::speak(const std::string& tags, const std::string& text, const std::string& annotation,
                       const std::string& announcement) {
    const std::string room = channel();
    const bool echo = caps_.enabled("echo-message");
    if (!announcement.empty()) {
        queue("PRIVMSG " + room + " :" + announcement);
        if (!echo) roomEvent(room, events_.message, nick_, announcement, false, true);
    }
    queue(tags + "PRIVMSG " + room + " :" + annotation + text);
    if (!echo) roomEvent(room, events_.message, nick_, annotation + text, false, true);
}

std::string IrcSession::tag(const char* name) const {
    if (!handling_) return {};
    const auto it = handling_->tags.find(name);
    return it != handling_->tags.end() && it->second ? *it->second : std::string();
}

std::string IrcSession::messageId() const {
    return caps_.enabled("message-tags") ? tag("msgid") : std::string();
}

std::string IrcSession::replyTo() const {
    if (!caps_.enabled("message-tags")) return {};
    const std::string parent = tag("+draft/reply");
    return safeId(parent) ? parent : std::string();
}

bool IrcSession::safeId(const std::string& id) {
    return !id.empty() && id.size() <= 256 && std::all_of(id.begin(), id.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u > 0x20 && u < 0x7f && c != ';' && c != '\\';
    });
}

bool IrcSession::canTag() const { return canSpeak() && caps_.enabled("message-tags"); }
bool IrcSession::canEdit() const { return canTag() && caps_.enabled("draft/message-editing"); }
bool IrcSession::canRemove() const {
    return canTag() && signedIn_ && caps_.enabled("draft/message-redaction");
}

bool IrcSession::reply(const std::string& id, const std::string& text, const std::string& annotation,
                       const std::string& announcement) {
    if (!canTag() || !safeId(id) || text.empty() || text.find_first_of("\r\n") != std::string::npos) return false;
    Batch batch(*this);
    speak("@+draft/reply=" + id + " ", text, annotation, announcement);
    return true;
}

bool IrcSession::editMessage(const std::string& id, const std::string& text) {
    if (!canEdit() || !safeId(id) || text.empty() || text.find_first_of("\r\n") != std::string::npos) return false;
    queue("EDIT " + channel() + " " + id + " :" + text);
    if (!caps_.enabled("echo-message")) roomEvent(channel(), events_.edited, nick_, id, text);
    return true;
}

bool IrcSession::react(const std::string& id, const std::string& emoji, bool add) {
    if (!canTag() || !safeId(id) || emoji.empty() || emoji.size() > 32 ||
        emoji.find_first_of(" ;\\\r\n") != std::string::npos)
        return false;
    queue(std::string("@") + (add ? "+draft/react=" : "+draft/unreact=") + emoji + ";+draft/reply=" + id +
          " TAGMSG " + channel());
    if (!caps_.enabled("echo-message")) roomEvent(channel(), events_.reaction, nick_, id, emoji, add);
    return true;
}

bool IrcSession::removeMessage(const std::string& id) {
    if (!canRemove() || !safeId(id)) return false;
    queue("REDACT " + channel() + " " + id);
    return true;
}

void IrcSession::announceCharacter() {
    const std::string room = channel();
    if (room.empty() || !events_.announce) return;
    // On Onyx the announcement waits until the room's policy allows it.
    if (!roomAllowed(room)) {
        if (announcePending_.size() < 4096) announcePending_.insert(fold(room));
        return;
    }
    // The announcement is the room's: the interface may keep one per room.
    std::string outer = std::exchange(eventRoom_, room);
    const std::string announcement = events_.announce();
    eventRoom_ = std::move(outer);
    if (announcement.empty()) return;
    queue("PRIVMSG " + room + " :" + announcement);
    roomEvent(room, events_.message, nick_, announcement, false, true);
}

// The original answers a new Comic Chat user's announcement in the room with
// its own, privately (protsupp.cpp, "# Appears as").
void IrcSession::answerComicUser(const std::string& who) {
    if (who.empty() || comicPeers_.size() >= 4096 || !comicPeers_.insert(fold(who)).second) return;
    const std::string name = events_.character ? events_.character() : std::string();
    if (!name.empty()) queue("PRIVMSG " + who + " :# Appears as " + name);
}

bool IrcSession::privateComicData(const std::string& who, const std::string& text) {
    if (text.rfind("# Appears as ", 0) == 0) {
        comicPeers_.insert(fold(who));
        // Their character, for every room you share (the room in focus when
        // no room lists them yet).
        bool placed = false;
        for (const auto& room : roster_.rooms())
            if (roster_.member(room, who)) {
                roomEvent(room, events_.message, who, text, false, false);
                placed = true;
            }
        if (!placed && !channel().empty()) roomEvent(channel(), events_.message, who, text, false, false);
        return true;
    }
    if (text.rfind("# GetCharInfo", 0) == 0) {
        const std::string name = events_.character ? events_.character() : std::string();
        if (!name.empty()) queue("PRIVMSG " + who + " :# Appears as " + name);
        return true;
    }
    if (text.rfind("# GetInfo", 0) == 0) {
        queue("PRIVMSG " + who + " :" + comic_data::profile_reply(events_.profile ? events_.profile() : std::string()));
        return true;
    }
    if (const auto profile = comic_data::profile_of(text)) {
        // Only answers to a request of ours are shown (the original's Beta1 fix).
        const auto asked = profileRequests_.find(fold(who));
        if (asked != profileRequests_.end()) {
            if (--asked->second <= 0) profileRequests_.erase(asked);
            if (events_.profileArrived) events_.profileArrived(who, *profile);
            else if (events_.status) events_.status(who + "'s profile:  " + *profile);
        }
        return true;
    }
    return false;
}

bool IrcSession::requestProfile(const std::string& nick) {
    if (nick.empty() || nick.find_first_of(" ,:\r\n") != std::string::npos || !registered_) return false;
    if (fold(nick) == fold(nick_)) {
        // Your own needs no round trip.
        if (events_.profileArrived)
            events_.profileArrived(nick_, comic_data::clean_profile(events_.profile ? events_.profile() : std::string()));
        return true;
    }
    const auto key = fold(nick);
    const auto found = profileRequests_.find(key);
    if (found == profileRequests_.end() ? profileRequests_.size() >= 256 : found->second >= 4) return false;
    ++profileRequests_[key];
    queue("PRIVMSG " + nick + " :" + std::string(comic_data::get_info));
    return true;
}

void IrcSession::noteOperator() {
    const bool now = registered_ && !channel().empty() && roster_.is_operator(nick_);
    if (now == operator_) return;
    operator_ = now;
    if (events_.operatorChanged) events_.operatorChanged(now);
}

bool IrcSession::syncBackdrop(const std::string& backdrop) {
    const auto key = comic_data::backdrop_key(backdrop);
    if (channel().empty() || key.empty() || !roster_.is_operator(nick_) || !roomAllowed(channel())) return false;
    for (const auto& line : comic_data::backdrop_messages(key)) queue("PRIVMSG " + channel() + " :" + line);
    return true;
}

void IrcSession::join(const std::string& channel) {
    if (channel.empty() || channel.find_first_of(" ,\r\n") != std::string::npos || secondFactor_) return;
    if (!options_.multipleRooms && !this->channel().empty() && fold(this->channel()) != fold(channel)) part();
    // Already there: just bring it into focus.
    if (focus(channel)) return;
    writeLine("JOIN " + channel);
}

bool IrcSession::focus(const std::string& room) {
    if (!roster_.focus(room)) return false;
    noteOperator();
    if (fold(historyRoom_) != fold(channel())) selectRoom(channel());
    return true;
}

void IrcSession::joinRooms() {
    Batch batch(*this);
    ready_ = true;
    if (!options_.channel.empty()) join(options_.channel);
    for (const auto& room : options_.rooms)
        if (fold(room) != fold(options_.channel)) join(room);
}

// The room in focus changed: its policy is read again and its history asked
// for once. A history request still on its way is dropped and asked again
// the next time the room is shown.
void IrcSession::selectRoom(const std::string& room) {
    if (history_.pending() && !historyRoom_.empty()) historyAsked_.erase(fold(historyRoom_));
    historyRoom_ = room;
    historyDeadline_ = {};
    history_.select(room);
    policy_.select(room);
    if (const auto reply = policy_.query()) writeLine(*reply);
    if (events_.policy) events_.policy(room, policy_.encryption());
    autoHistory();
}

void IrcSession::autoHistory() {
    if (!options_.history || historyRoom_.empty() || !historyAvailable()) return;
    if (historyAsked_.size() < 4096 && historyAsked_.insert(fold(historyRoom_)).second) requestHistory();
}

bool IrcSession::historyAvailable() const {
    return registered_ && !secondFactor_ && !closing_ && !historyRoom_.empty() && caps_.enabled("batch") &&
           caps_.enabled("server-time") && caps_.enabled("message-tags") && caps_.enabled("draft/chathistory");
}

bool IrcSession::requestHistory() {
    if (!historyAvailable() || history_.pending()) return false;
    const auto request = history_.request(caps_.enabled("labeled-response"));
    if (!request) return false;
    writeLine(*request);
    historyDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    return true;
}

bool IrcSession::sendTyping(bool active) {
    if (!canSpeak() || !caps_.enabled("message-tags")) return false;
    queue(std::string("@+typing=") + (active ? "active" : "done") + " TAGMSG " + channel());
    return true;
}

bool IrcSession::canMarkRead() const {
    return registered_ && !secondFactor_ && !closing_ && signedIn_ && !channel().empty() &&
           caps_.enabled("draft/read-marker") && latestTime_.count(fold(channel()));
}

bool IrcSession::markRead() {
    if (!canMarkRead()) return false;
    queue("MARKREAD " + channel() + " timestamp=" + latestTime_.at(fold(channel())));
    return true;
}

bool IrcSession::roomAllowed(const std::string& room) const {
    return !policy_.active() || policy_.allows_message(room);
}

bool IrcSession::canSpeak() const {
    return registered_ && !secondFactor_ && !closing_ && !channel().empty() && roomAllowed(channel());
}

std::string IrcSession::speechBlocked() const {
    if (canSpeak()) return {};
    if (!registered_ || closing_) return "Not connected";
    if (secondFactor_) return "Waiting for two-factor sign-in";
    if (channel().empty()) return "Join a room first";
    if (!secure_ || options_.insecure)
        return "This Onyx room's policy can be read only over TLS with a verified certificate";
    switch (policy_.encryption()) {
    case ircv3::RoomEncryption::required:
        if (!options_.protectedRooms)
            return "This room requires end-to-end encryption; open it in the Qt client to take part";
        return groupVerified()
                   ? "This room requires end-to-end encryption: use Room > Protected Room to take part"
                   : "This room requires end-to-end encryption: sign in to your Onyx account (with a password, "
                     "over TLS with a verified certificate) to take part";
    case ircv3::RoomEncryption::unknown: return "Reading this room's encryption policy…";
    default: return "This room does not allow plain messages now";
    }
}

bool IrcSession::groupVerified() const {
    return registered_ && !secondFactor_ && !closing_ && signedIn_ && secure_ && !options_.insecure &&
           caps_.auth() == ircv3::Capabilities::Auth::authenticated && policy_.active() && !server_.empty() &&
           server_.find_first_of("!@ ") == std::string::npos && !options_.account.empty() &&
           options_.mechanism.empty();
}

bool IrcSession::groupCapable() const {
    return groupVerified() && caps_.enabled("onyx/e2ee") && caps_.enabled("account-notify") &&
           caps_.enabled("account-tag") && caps_.enabled("message-tags");
}

bool IrcSession::groupRequired() const {
    return groupVerified() && !channel().empty() && policy_.encryption() == ircv3::RoomEncryption::required;
}

bool IrcSession::requestGroupFeatures() {
    if (!groupVerified()) return false;
    const auto commands = caps_.request_group_features();
    Batch batch(*this);
    for (const auto& command : commands) writeLine(command);
    return !commands.empty();
}

void IrcSession::holdPolicy() { policy_.hold_local_change(); }

void IrcSession::readPolicy() {
    if (const auto command = policy_.finish_local_change()) {
        Batch batch(*this);
        writeLine(*command);
    }
}

namespace {
bool oneLine(const std::string& line) {
    return !line.empty() && line.size() <= 8192 && line.find_first_of(std::string("\r\n\0", 3)) == std::string::npos;
}
} // namespace

bool IrcSession::sendOnyxCommand(const std::string& line) {
    if (!groupVerified() || !oneLine(line)) return false;
    Batch batch(*this);
    writeLine(line);
    return true;
}

bool IrcSession::sendSealed(const std::string& line) {
    if (!groupCapable() || !groupRequired() || !oneLine(line)) return false;
    const auto parsed = ircv3::parse(line);
    if (!parsed || parsed->parameters.empty() || !parsed->prefix.empty() || fold(parsed->parameters[0]) != fold(channel()))
        return false;
    const auto& p = parsed->parameters;
    const bool control = parsed->command == "E2EEGROUP" && parsed->tags.empty() && p.size() >= 4 &&
                         (p[1] == "commit" || p[1] == "welcome");
    const auto e2ee = parsed->tags.find("+onyx/e2ee");
    const bool sealed = parsed->command == "PRIVMSG" && p.size() == 2 && p[1].rfind("ONYXROOM1 ", 0) == 0 &&
                        parsed->tags.size() == 1 && e2ee != parsed->tags.end() && e2ee->second &&
                        *e2ee->second == "mls";
    if (!control && !sealed) return false;
    Batch batch(*this);
    writeLine(line);
    return true;
}

bool IrcSession::canCall() const {
    return canSpeak() && secure_ && !options_.insecure && policy_.active() && !server_.empty();
}

void IrcSession::part(const std::string& room) {
    const std::string target = room.empty() ? channel() : room;
    if (target.empty() || !roster_.in_room(target)) return;
    writeLine("PART " + target);
}

// --- account sign-in (SASL), as the Qt client does it
std::string IrcSession::authMechanisms() const {
    if (options_.mechanism == "EXTERNAL") return "EXTERNAL";
    return options_.account.empty() ? std::string() : std::string("SCRAM-SHA-512,SCRAM-SHA-256,PLAIN");
}

void IrcSession::forgetPassword() {
    std::fill(options_.password.begin(), options_.password.end(), '\0');
    options_.password.clear();
    scram_.reset();
}

bool IrcSession::signIn() {
    if (!authWanted()) return true;
    using Auth = ircv3::Capabilities::Auth;
    switch (caps_.auth()) {
    case Auth::failed:
        forgetPassword();
        fail("Signing in to " + options_.account + " failed");
        return false;
    case Auth::second_factor:
        // The password was right; the code is asked for after registration,
        // and IDENTIFY carries both.
        if (!events_.secondFactor || options_.password.find(' ') != std::string::npos) {
            forgetPassword();
            fail(events_.secondFactor ? "Two-factor sign-in sends the password with IDENTIFY, which cannot carry spaces"
                                      : "This account uses two-factor sign-in, which this app cannot ask for");
            return false;
        }
        return true;
    case Auth::payload:
        if (!authPayload()) {
            forgetPassword();
            fail("Could not send the account sign-in");
            return false;
        }
        caps_.payload_sent(std::exchange(scramFinalAck_, false));
        return true;
    case Auth::authenticated:
        if (!signedIn_) {
            signedIn_ = true;
            forgetPassword();
            if (events_.status)
                events_.status(options_.account.empty() ? std::string("Signed in with your client certificate")
                                                        : "Signed in as " + options_.account);
        }
        return true;
    default:
        return true;
    }
}

bool IrcSession::authPayload() {
    const std::string& mechanism = caps_.mechanism();
    // The TLS client certificate is the credential.
    if (mechanism == "EXTERNAL") {
        if (!tls_ || !secure_ || clientFp_.empty() || options_.mechanism != "EXTERNAL") return false;
        writeLine("AUTHENTICATE +");
        return true;
    }
    if (!tls_ || !secure_ || options_.insecure) return false;
    if (ircv3::Scram::supported(mechanism)) {
        const auto challenge = caps_.server_data();
        if (!challenge) return false;
        std::string raw;
        if (challenge->empty()) {
            if (options_.password.empty()) return false;
            unsigned char random[24];
#if defined(_WIN32)
            std::random_device device;  // the system's cryptographic generator on Windows
            for (auto& byte : random) byte = static_cast<unsigned char>(device());
#else
            if (getentropy(random, sizeof random) != 0) return false;
#endif
            const std::string nonce = ircv3::base64_encode(std::string_view(reinterpret_cast<const char*>(random), sizeof random));
            try {
                scram_ = std::make_unique<ircv3::Scram>(mechanism, options_.account, options_.password, nonce);
            } catch (const std::invalid_argument&) { return false; }
            scramAnswered_ = false;
            raw = scram_->client_first();
        } else if (scram_ && !scramAnswered_) {
            auto reply = scram_->respond(*challenge);
            if (!reply) return false;
            scramAnswered_ = true;
            raw = std::move(*reply);
        } else {
            // The server must prove it holds this account's verifier.
            const bool proven = scram_ && scram_->verify(*challenge);
            scram_.reset();
            if (!proven) return false;
            scramFinalAck_ = true;
            writeLine("AUTHENTICATE +");
            return true;
        }
        sendAuthenticate(raw);
        return true;
    }
    if (mechanism != "PLAIN" || options_.password.empty()) return false;
    std::string raw;
    raw.reserve(options_.account.size() + options_.password.size() + 2);
    raw += '\0';
    raw += options_.account;
    raw += '\0';
    raw += options_.password;
    sendAuthenticate(raw);
    return true;
}

// One SASL response in 400-byte AUTHENTICATE pieces; every copy is wiped.
void IrcSession::sendAuthenticate(std::string& raw) {
    std::string encoded = ircv3::base64_encode(raw);
    std::fill(raw.begin(), raw.end(), '\0');
    for (std::size_t at = 0; at < encoded.size(); at += 400) {
        std::string frame = "AUTHENTICATE " + encoded.substr(at, 400);
        writeLine(frame);
        std::fill(frame.begin(), frame.end(), '\0');
    }
    if (encoded.size() % 400 == 0) writeLine("AUTHENTICATE +");
    std::fill(encoded.begin(), encoded.end(), '\0');
}

bool IrcSession::submitSecondFactor(const std::string& code) {
    if (!secondFactor_ || identifyPending_ || closing_) return false;
    if (code.size() < 6 || code.size() > 8 ||
        !std::all_of(code.begin(), code.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
    if (options_.password.empty()) {
        fail("Two-factor sign-in has no password to send");
        return false;
    }
    Batch batch(*this);
    std::string frame = "IDENTIFY " + options_.account + " " + options_.password + " " + code;
    forgetPassword();
    writeLine(frame);
    std::fill(frame.begin(), frame.end(), '\0');
    identifyPending_ = true;
    identifyDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    if (events_.status) events_.status("Checking the two-factor code…");
    return true;
}

void IrcSession::cancelSecondFactor() {
    if (!secondFactor_ || closing_) return;
    forgetPassword();
    fail("Two-factor sign-in was cancelled");
}

// Only the registration server's own reply to IDENTIFY completes two-factor
// sign-in, as in the Qt client.
bool IrcSession::secondFactorReply(const ircv3::Message& m) {
    if (!identifyPending_ || server_.empty() || m.prefix != server_ || m.tags.contains("batch") || m.tags.contains("label"))
        return false;
    const auto& p = m.parameters;
    const bool toMe = !p.empty() && fold(p[0]) == fold(nick_);
    if (m.command == "NOTICE" && toMe && p.size() == 2) {
        constexpr std::string_view identified = "You are now identified as ";
        if (std::string_view(p[1]).substr(0, identified.size()) == identified) {
            if (!sameWord(std::string_view(p[1]).substr(identified.size()), options_.account)) {
                fail("The server signed in a different account");
                return true;
            }
            identifyPending_ = secondFactor_ = false;
            caps_.second_factor_passed();
            signedIn_ = true;
            if (events_.status) events_.status("Signed in as " + options_.account + " (two-factor)");
            joinRooms();
            return true;
        }
        if (p[1].rfind("FAIL IDENTIFY ", 0) == 0) {
            fail("The two-factor code was not accepted");
            return true;
        }
    }
    if ((m.command == "FAIL" && !p.empty() && p[0] == "IDENTIFY") || (m.command == "464" && toMe)) {
        fail("The two-factor code was not accepted");
        return true;
    }
    return false;
}

void IrcSession::quit() {
    if (closing_) return;
    outbox_.clear();
    writeLine("QUIT :" COMIC_CHAT_PRODUCT);
    if (tls_ && secure_) {
        cc_armor_output out{};
        flushOut();  // QUIT goes before close_notify
        if (!cc_armor_close(tls_, &out)) writeWire(out.wire.data, out.wire.size);
    }
}

void IrcSession::raw(const std::string& line) { queue(line); }

} // namespace comic_native
