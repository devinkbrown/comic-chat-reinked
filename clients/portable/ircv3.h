#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ircv3 {

// A message's tags, sorted by key in one block of memory: a line carries a
// handful, so this is one allocation where a map needs one per tag, and
// lookups take a string_view without building a std::string. The interface
// is the part of std::map the clients use.
class Tags {
public:
    using value_type = std::pair<std::string, std::optional<std::string>>;
    using iterator = std::vector<value_type>::iterator;
    using const_iterator = std::vector<value_type>::const_iterator;

    iterator begin() { return items_.begin(); }
    iterator end() { return items_.end(); }
    const_iterator begin() const { return items_.begin(); }
    const_iterator end() const { return items_.end(); }
    bool empty() const { return items_.empty(); }
    std::size_t size() const { return items_.size(); }
    void clear() { items_.clear(); }
    void reserve(std::size_t count) { items_.reserve(count); }

    iterator find(std::string_view key) {
        const auto at = lower(key);
        return at != items_.end() && at->first == key ? at : items_.end();
    }
    const_iterator find(std::string_view key) const {
        const auto at = const_cast<Tags*>(this)->lower(key);
        return at != items_.end() && at->first == key ? const_iterator(at) : items_.cend();
    }
    bool contains(std::string_view key) const { return find(key) != end(); }
    std::size_t count(std::string_view key) const { return contains(key) ? 1 : 0; }
    const std::optional<std::string>& at(std::string_view key) const {
        const auto found = find(key);
        if (found == end()) throw std::out_of_range("no such message tag");
        return found->second;
    }
    std::optional<std::string>& operator[](std::string_view key) {
        return emplace(std::string(key), std::nullopt).first->second;
    }
    template <class Value>
    std::pair<iterator, bool> insert_or_assign(std::string key, Value&& value) {
        auto [at, made] = emplace(std::move(key), std::nullopt);
        at->second = std::forward<Value>(value);
        return {at, made};
    }
    std::pair<iterator, bool> emplace(const value_type& item) { return emplace(item.first, item.second); }
    std::pair<iterator, bool> emplace(std::string key, std::optional<std::string> value) {
        // Servers usually send tags in order: then this appends.
        if (items_.empty() || items_.back().first < key) {
            items_.emplace_back(std::move(key), std::move(value));
            return {items_.end() - 1, true};
        }
        const auto at = lower(key);
        if (at != items_.end() && at->first == key) return {at, false};
        return {items_.emplace(at, std::move(key), std::move(value)), true};
    }
    friend bool operator==(const Tags& a, const Tags& b) { return a.items_ == b.items_; }

private:
    iterator lower(std::string_view key) {
        return std::lower_bound(items_.begin(), items_.end(), key,
                                [](const value_type& item, std::string_view wanted) { return item.first < wanted; });
    }
    std::vector<value_type> items_;
};

struct Message {
    Tags tags;
    std::string prefix;
    std::string command;
    std::vector<std::string> parameters;
};

// Parses one IRC line, optionally terminated by CRLF. Limits bound memory use.
std::optional<Message> parse(std::string_view line);

// Reassembles CRLF-terminated messages from arbitrary transport reads.
// After invalid input, the buffer must be reset before accepting more data.
class LineBuffer {
public:
    bool append(std::string_view bytes, std::vector<std::string>& lines);
    void reset();

private:
    std::string pending_;
    bool failed_ = false;
};

// Standard base64 (RFC 4648) with padding, as SASL uses on the wire.
std::string base64_encode(std::string_view data);
std::optional<std::string> base64_decode(std::string_view text);

// Channel-mode syntax from RPL_ISUPPORT (005): member prefixes, which modes
// take an argument, and how many changes one MODE line may carry. Every
// common member symbol is recognised even when 005 omits it or never comes:
// Onyx * and !, owner ~ and IRCX ., admin &, operator @, half-operator %,
// voice +. With multi-prefix a nickname may carry several.
struct ModeChange {
    bool add{true};
    char mode{};
    std::string argument;
};

class ServerSyntax {
public:
    void apply_isupport(const std::vector<std::string>& tokens);
    // Removes leading member-status symbols and returns their mode letters.
    std::string strip_prefixes(std::string_view& nick) const;
    // 3 owner and higher, 2 operator (admin, operator, half-operator), 1 voice,
    // 0 not a member status.
    int rank(char mode) const;
    bool is_prefix_mode(char mode) const;
    // The member-status symbol shown for a prefix mode, or 0.
    char symbol(char mode) const
    {
        const auto at = prefix_modes_.find(mode);
        return at == std::string::npos || at >= prefix_symbols_.size() ? 0 : prefix_symbols_[at];
    }
    std::vector<ModeChange> parse(std::string_view flags, const std::vector<std::string>& arguments) const;
    // MODE lines for the changes, at most MODES changes and 510 bytes each.
    std::vector<std::string> format(std::string_view target, const std::vector<ModeChange>& changes) const;
    std::size_t modes_per_line() const { return modes_; }
    const std::string& prefix_modes() const { return prefix_modes_; }
    // CHANTYPES: whether a target names a channel (# and & until 005 says).
    bool is_channel(std::string_view name) const
    {
        return !name.empty() && chantypes_.find(name.front()) != std::string::npos;
    }
    // STATUSMSG: "@#room" reaches the room's operators only. Returns the room
    // and puts the leading symbols in status, or returns the target unchanged.
    std::string_view status_target(std::string_view target, std::string* status = nullptr) const;

private:
    bool takes_argument(char mode, bool add) const;
    std::string prefix_modes_{"YQqqaohv"}, prefix_symbols_{"*!.~&@%+"};
    std::string always_{"bk"}, on_set_{"l"};
    std::string chantypes_{"#&"}, statusmsg_;
    std::size_t modes_{0};
};

// Folds a nickname or channel name for comparison under an ISUPPORT
// CASEMAPPING: ascii, rfc1459 (the default) or strict-rfc1459.
std::string fold_name(std::string_view name, std::string_view casemapping = "rfc1459");

// The nickname to try after registration was refused with 432 (erroneous),
// 433 (in use) or 437 (temporarily unavailable, as Solanum and UnrealIRCd
// hold a nickname after a collision). attempt counts from 0; nothing after
// five tries or for another numeric.
std::optional<std::string> alternate_nick(std::string_view refused, std::string_view numeric, unsigned attempt);

// SCRAM-SHA-256 / SCRAM-SHA-512 client (RFC 5802, RFC 7677) without channel
// binding. Messages are raw, not base64. The password is wiped after use.
class Scram {
public:
    static bool supported(std::string_view mechanism);
    // client_nonce: at least 16 printable characters from a secure random source.
    Scram(std::string_view mechanism, std::string_view user, std::string_view password, std::string_view client_nonce);
    ~Scram();
    Scram(const Scram&) = delete;
    Scram& operator=(const Scram&) = delete;
    std::string client_first() const;
    // The client-final message, or nothing when the server's reply is malformed,
    // does not extend the client nonce, or uses an unsafe iteration count.
    std::optional<std::string> respond(std::string_view server_first);
    // True when the server proved it knows the password verifier.
    bool verify(std::string_view server_final) const;

private:
    bool sha512_ = false, answered_ = false;
    std::string password_, nonce_, bare_, server_signature_;
};

// begin() starts negotiation for a new connection and returns its first command.
// receive() returns complete outbound commands without CRLF. Without begin(),
// the object remains a passive tracker for callers that drive negotiation.
class Capabilities {
public:
    // second_factor: the server accepted the password but requires a 2FA code
    // through IDENTIFY after registration (Onyx `onyx/2fa=IDENTIFY`).
    enum class Auth { off, negotiating, challenge, payload, result, second_factor, authenticated, failed };
    // mechanism may be a comma-separated preference list. The first one the
    // server offers is used; after a 904 the next offered one is tried.
    std::string begin(std::set<std::string> implemented, std::string mechanism = {});
    std::vector<std::string> receive(const Message& message);
    std::vector<std::string> requestable(const std::set<std::string>& implemented) const;
    bool enabled(std::string_view name) const;
    std::vector<std::string> request_group_features();
    bool listing_complete() const { return listing_complete_; }
    Auth auth() const { return auth_; }
    // The mechanism in use; changes when a 904 makes the exchange fall back.
    const std::string& mechanism() const { return mechanism_; }
    // The complete decoded server challenge for the current payload step. Empty
    // for the first step of every mechanism. Nothing if the data is not base64.
    std::optional<std::string> server_data() const { return base64_decode(server_data_); }
    // final_ack: this payload answered a SCRAM server-final message. Onyx has
    // already finished SASL by then and replies 907, which absorbs() takes.
    void payload_sent(bool final_ack = false) {
        if (auth_ == Auth::payload) { auth_ = Auth::result; final_ack_ = final_ack; }
    }
    bool absorbs(const Message& message);
    // The 2FA code was accepted, proved by the registration server.
    void second_factor_passed() { if (auth_ == Auth::second_factor) auth_ = Auth::authenticated; }
    const std::map<std::string, std::string>& offered() const { return offered_; }

private:
    enum class Phase { passive, listing, requesting, finished, unavailable };
    Phase phase_ = Phase::passive;
    Auth auth_ = Auth::off;
    std::string mechanism_;
    std::vector<std::string> fallbacks_;
    std::string server_data_, collecting_;
    bool final_ack_ = false;
    bool exchanging() const {
        return auth_ == Auth::negotiating || auth_ == Auth::challenge || auth_ == Auth::payload || auth_ == Auth::result;
    }
    bool offers_mechanism(const std::string& name) const;
    std::set<std::string> implemented_;
    std::set<std::string> pending_;
    std::set<std::string> declined_;
    std::vector<std::string> requests();
    std::map<std::string, std::string> offered_;
    std::set<std::string> enabled_;
    bool listing_complete_ = false;
    bool listing_in_progress_ = false;
};

enum class RoomEncryption { unknown, off, optional, required };

// One selected room per session. A property notification revokes the previous
// verdict until the authenticated server completes a fresh IRCX property read.
class RoomPolicy {
public:
    void reset(bool onyx = false);
    void recognize() { onyx_ = true; }
    void select(std::string room);
    void hold_local_change();
    std::optional<std::string> finish_local_change();
    std::optional<std::string> receive(const Message& message, bool verified_tls, std::string_view nick);
    std::optional<std::string> query();
    bool active() const { return onyx_; }
    RoomEncryption encryption() const { return verdict_; }
    bool allows_message(std::string_view targets) const;

private:
    bool onyx_ = false, verified_ = false, asked_ircx_ = false, ircx_ = false;
    bool local_change_=false;
    bool needs_read_ = false, invalidated_ = false, malformed_ = false;
    std::string server_, room_, reading_;
    RoomEncryption verdict_ = RoomEncryption::unknown;
    std::optional<RoomEncryption> computed_, stored_;
};

// The classic client supports many rooms and also uses PROP for normal IRCX
// operations. Numeric replies have no request ID. Track their wire order.
class ClassicRoomPolicies {
public:
    struct Result { std::vector<std::string> send; bool consumed=false; };
    void reset(bool explicit_onyx=false);
    Result receive(const Message& message,bool verified_tls);
    bool outbound(std::string_view line);
    void output_drained() {queued_rooms_.clear();}
    bool queued_allowed() const;
    bool allows(std::string_view room) const;
    RoomEncryption encryption(std::string_view room) const;
    bool redact_content(std::string_view targets) const;
    void hold_policy_change(std::string_view room);
    std::vector<std::string> finish_policy_change(std::string_view room);
    bool active() const {return seed_.active();}
private:
    struct Slot { RoomPolicy policy; bool joined=false; bool changing=false; };
    void issue(Slot& slot,std::string command,Result& result);
    void invalidate();
    Slot* protected_slot(std::string_view room);
    const Slot* protected_slot(std::string_view room) const;
    std::string case_mapping_;
    RoomPolicy seed_;
    std::map<std::string,Slot> rooms_;
    std::map<std::string,std::deque<bool>> prop_requests_;
    std::optional<Message> ircx_reply_;
    std::set<std::string> queued_rooms_;
    std::string nick_,server_;
    bool asked_ircx_=false,verified_=false,disabled_=false;
};

bool encrypted_room_message(const Message& message);
std::string display_room_message(const Message& message);

struct HistoryEntry {
    std::string sender, text, msgid, time;
    std::optional<Message> sealed;
};

struct HistoryResult {
    enum class Kind { live, consumed, page, rewind, failed, invalid };
    Kind kind = Kind::consumed;
    std::vector<HistoryEntry> entries{};
    std::string detail{};
};

// One connection, one selected channel and one outstanding history request.
// Batch members are classified before the caller applies live IRC state changes.
class ChannelHistory {
public:
    void select(std::string channel);
    void cancel();
    void expire();
    bool can_request() const { return !channel_.empty() && !pending_ && !exhausted_; }
    bool pending() const { return pending_.has_value(); }
    std::optional<std::string> request(bool labeled);
    HistoryResult receive(const Message& message, bool onyx_bouncer = false);
    bool accept_redaction(const Message& message, std::string_view server);
    bool redacted(std::string_view id) const;
    // Keep room aliases from separate IRC case mappings in separate indexes.
    std::string redaction_room_key() const {return case_mapping_+'\0'+channel_key(channel_);}
    using RedactionLookup=std::function<bool(const std::string&,std::string_view)>;
    void set_redaction_lookup(RedactionLookup lookup) {stored_redaction_=std::move(lookup);}
    void clear_redactions() {stored_redaction_={};redactions_.clear();redaction_order_.clear();}

private:
    struct Batch {
        std::string parent, label, history_id;
        bool history_response = false;
    };
    struct Request {
        std::string label, root, history_id;
        bool history_closed = false;
        bool end_of_history = false;
        std::vector<HistoryEntry> entries;
    };
    HistoryResult batch(const Message& message, const std::string& parent, const std::string& label, bool onyx_bouncer);
    HistoryResult finish();
    void isupport(const Message& message);
    bool same_channel(std::string_view a, std::string_view b) const;
    bool issued_label(std::string_view label) const;

    std::map<std::string, Batch> batches_;
    std::optional<Request> pending_;
    std::optional<std::vector<HistoryEntry>> rewind_;
    std::string channel_, cursor_;
    std::uint64_t next_label_ = 0;
    unsigned limit_ = 50;
    bool exhausted_ = false;
    std::vector<std::string> refs_{"msgid", "timestamp"};
    std::string case_mapping_ = "rfc1459";
    std::map<std::string, std::set<std::string, std::less<>>> redactions_;
    std::deque<std::pair<std::string,std::string>> redaction_order_;
    RedactionLookup stored_redaction_;
    char fold_channel_char(char value) const;
    std::string channel_key(std::string_view name) const;
};

// Connection state, independent of any widget: registration, the client's own
// nickname, the rooms it has joined and their members. One joined room is in
// focus (the one on screen); channel(), member(), members() and is_operator()
// without a room mean that one. Joining a room focuses it; leaving the focused
// room leaves none in focus until focus() picks another.
// Names compare with the casemapping the registration server advertised.
// Only live traffic belongs here; history replay must not be applied.
class Session {
public:
    struct Change {
        enum class Kind { none, registered, joined, members, member_joined, member_left, left, renamed, quit };
        Kind kind = Kind::none;
        std::string who;        // the acting nickname, as the server sent it
        std::string name;       // the new nickname for renamed
        std::string room;       // joined, members, member_joined, member_left, left: the room, as first joined
        bool self = false;      // the change concerns this client
        // joined: a room not joined before; member_left: a listed member;
        // renamed/quit: a member of the focused room.
        bool changed = false;
        std::vector<std::string> members;
        std::vector<std::string> rooms;  // renamed/quit: every joined room that listed them
    };
    // Starts a new connection (or ends one) with the requested nickname.
    void reset(std::string nick);
    Change receive(const Message& message);
    bool registered() const { return registered_; }
    bool joined() const { return !channel_.empty(); }
    const std::string& nick() const { return nick_; }
    const std::string& channel() const { return channel_; }
    const std::string& server() const { return server_; }
    const std::string& casemapping() const { return casemapping_; }
    const ServerSyntax& syntax() const { return syntax_; }
    bool same(std::string_view a, std::string_view b) const;
    bool member(std::string_view nick) const { return member(channel_, nick); }
    std::vector<std::string> members() const { return members(channel_); }
    // A room operator (or higher: admin, owner), from NAMES and MODE. Half-
    // operators and voiced members are not. The original Comic Chat accepts a
    // room's backdrop only from one of these.
    bool is_operator(std::string_view nick) const { return is_operator(channel_, nick); }
    // The same for any joined room.
    bool in_room(std::string_view room) const { return find(room) != nullptr; }
    bool member(std::string_view room, std::string_view nick) const;
    std::vector<std::string> members(std::string_view room) const;
    bool is_operator(std::string_view room, std::string_view nick) const;
    // The member's highest status symbol in the room (~ & @ % +), or 0.
    char symbol(std::string_view room, std::string_view nick) const;
    // The joined rooms, in the order they were joined.
    std::vector<std::string> rooms() const;
    // Puts a joined room in focus; false (and no change) for one not joined.
    bool focus(std::string_view room);
    static constexpr std::size_t max_members = 4096;
    static constexpr std::size_t max_rooms = 64;

private:
    struct Room {
        std::string name;    // as the server first sent it
        std::size_t order = 0;
        std::map<std::string, std::string, std::less<>> members;  // folded -> displayed
        std::map<std::string, std::string, std::less<>> status;   // folded -> member mode letters
    };
    std::string fold(std::string_view name) const;
    const Room* find(std::string_view room) const;
    Room* find(std::string_view room);
    bool add(Room& room, std::string_view nick);
    std::string nick_, channel_, server_, casemapping_ = "rfc1459";
    ServerSyntax syntax_;
    bool registered_ = false;
    std::size_t joins_ = 0;
    std::map<std::string, Room, std::less<>> rooms_;  // folded room name -> room
};

} // namespace ircv3
