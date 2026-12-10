#include "ircv3.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace ircv3 {
namespace {

// IRCv3 allows the tag header in addition to the normal 512-byte IRC message.
constexpr std::size_t max_tag_header = 8191;
constexpr std::size_t max_tagged_line = max_tag_header + 512;
constexpr std::size_t max_legacy_line = 8192;
constexpr std::string_view request_prefix = "CAP REQ :";

bool command_is(std::string_view text, std::string_view upper) {
    return text.size() == upper.size() && std::equal(text.begin(), text.end(), upper.begin(),
        [](char a, char b) { return (a >= 'a' && a <= 'z' ? a - 'a' + 'A' : a) == b; });
}

std::string unescape(std::string_view value) {
    // Most tag values have nothing escaped.
    if (value.find('\\') == std::string_view::npos) return std::string(value);
    std::string result;
    result.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\') {
            result += value[i];
            continue;
        }
        if (++i == value.size()) break;
        switch (value[i]) {
        case ':': result += ';'; break;
        case 's': result += ' '; break;
        case 'r': result += '\r'; break;
        case 'n': result += '\n'; break;
        default: result += value[i]; break;
        }
    }
    return result;
}

void apply_tokens(std::string_view list, auto action) {
    while (!list.empty()) {
        auto end = list.find(' ');
        auto token = list.substr(0, end);
        if (!token.empty()) action(token);
        if (end == std::string_view::npos) break;
        list.remove_prefix(end + 1);
    }
}

} // namespace

namespace {
bool ascii_equal(std::string_view a, std::string_view b) {
    const auto fold=[](char c){return c>='A' && c<='Z' ? char(c + ('a'-'A')) : c;};
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),
        [&](char x,char y){return fold(x)==fold(y);});
}

// Some legacy CASEMAPPING settings equate these ASCII pairs. Treat either
// spelling as a revocation. A permission grant still requires the queried name.
bool possibly_same_room(std::string_view a, std::string_view b) {
    const auto fold=[](char c) {
        switch(c) {case '[': return '{'; case ']': return '}'; case '\\': return '|'; case '^': return '~';}
        return c>='A' && c<='Z' ? char(c + ('a'-'A')) : c;
    };
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),
        [&](char x,char y){return fold(x)==fold(y);});
}

RoomEncryption policy_value(std::string_view value) {
    if (value=="off") return RoomEncryption::off;
    if (value=="optional") return RoomEncryption::optional;
    if (value=="required") return RoomEncryption::required;
    return RoomEncryption::unknown;
}

RoomEncryption computed_policy(std::string_view summary) {
    std::optional<RoomEncryption> value;
    bool duplicate=false;
    apply_tokens(summary,[&](std::string_view token){
        if (!token.starts_with("e2ee=")) return;
        if (value) duplicate=true;
        value=policy_value(token.substr(5));
    });
    return duplicate ? RoomEncryption::unknown : value.value_or(RoomEncryption::unknown);
}
}

void RoomPolicy::reset(bool onyx) {
    *this={};
    onyx_=onyx;
}

void RoomPolicy::select(std::string room) {
    if (!room.empty() && ((room.front()!='#' && room.front()!='&') ||
        room.find_first_of(" ,:\r\n\a")!=room.npos || room.find('\0')!=room.npos)) room.clear();
    local_change_=false;
    room_=std::move(room);
    verdict_=RoomEncryption::unknown;
    // 818/819 carry no request ID. Drain an outstanding read before reusing
    // its room, including after a PART followed by a JOIN to the same room.
    if (!reading_.empty()) invalidated_=true;
    needs_read_=!room_.empty();
}

void RoomPolicy::hold_local_change(){
    local_change_=true;
    verdict_=RoomEncryption::unknown;
    reading_.clear();needs_read_=false;
}
std::optional<std::string> RoomPolicy::finish_local_change(){
    if(!local_change_)return {};
    local_change_=false;needs_read_=true;
    return query();
}
std::optional<std::string> RoomPolicy::query() {
    if(local_change_)return {};
    if (!onyx_ || !verified_ || server_.empty() || room_.empty()) return {};
    if (!asked_ircx_) {
        asked_ircx_=true;
        return "IRCX";
    }
    if (!ircx_ || !needs_read_ || !reading_.empty()) return {};
    reading_=room_;
    needs_read_=invalidated_=malformed_=false;
    computed_.reset();
    stored_.reset();
    return "PROP "+reading_+" SECURITY,encryption-policy";
}

std::optional<std::string> RoomPolicy::receive(const Message& m, bool verified_tls, std::string_view nick) {
    // A tagged live room-policy notification can invalidate an earlier grant.
    // Only a fresh, untagged direct property response may restore that grant.
    if ((m.tags.contains("batch") || m.tags.contains("label")) && !command_is(m.command,"PROP")) return {};
    const auto& p=m.parameters;
    if (command_is(m.command,"CAP") && p.size()>=3 &&
        (command_is(p[1],"LS") || command_is(p[1],"NEW"))) {
        apply_tokens(p.back(),[&](std::string_view cap){if (cap.starts_with("onyx/")) recognize();});
    }
    if (m.command=="001" && server_.empty() && !m.prefix.empty() &&
        m.prefix.find_first_of("!@")==std::string::npos && !p.empty() && ascii_equal(nick,p[0])) {
        server_=m.prefix;
        verified_=verified_tls;
    }
    if (local_change_ || !onyx_ || !verified_ || !verified_tls || server_.empty()) return {};
    if (command_is(m.command,"PROP") && p.size()>=2 && !room_.empty() && possibly_same_room(room_,p[0]) &&
        (ascii_equal(p[1],"encryption-policy") || ascii_equal(p[1],"SECURITY"))) {
        verdict_=RoomEncryption::unknown;
        needs_read_=true;
        if (!reading_.empty()) invalidated_=true;
    } else if (m.prefix==server_ && !p.empty() && ascii_equal(p[0],nick)) {
        if (m.command=="800" && asked_ircx_ && p.size()>=2) {
            ircx_=p[1]=="1";
            if (!ircx_) {
                verdict_=RoomEncryption::unknown;
                needs_read_=true;
                if (!reading_.empty()) invalidated_=true;
            }
        } else if (!reading_.empty() && p.size()>=2 && ascii_equal(reading_,p[1])) {
            if (m.command=="818") {
                if (p.size()!=4) malformed_=true;
                else if (ascii_equal(p[2],"SECURITY")) {
                    if (computed_) malformed_=true;
                    computed_=computed_policy(p[3]);
                } else if (ascii_equal(p[2],"encryption-policy")) {
                    if (stored_) malformed_=true;
                    stored_=policy_value(p[3]);
                }
            } else if (m.command=="819") {
                if (!invalidated_ && !malformed_ && ircx_ && computed_ && (!stored_ || *stored_==*computed_))
                    verdict_=*computed_;
                reading_.clear();
            }
        }
    }
    return query();
}

bool RoomPolicy::allows_message(std::string_view targets) const {
    if (!onyx_) return true;
    // This client only composes to the selected channel. Other destinations,
    // including multi-target and status-prefixed sends, have no verified read.
    return verified_ && !room_.empty() && ascii_equal(targets,room_) &&
           (verdict_==RoomEncryption::off || verdict_==RoomEncryption::optional);
}

namespace {
std::string ascii_key(std::string_view value) {
    std::string key(value);
    for (auto& c:key) if(c>='A' && c<='Z') c=char(c+'a'-'A');
    return key;
}
}

void ClassicRoomPolicies::reset(bool explicit_onyx) {
    *this={};
    seed_.reset(explicit_onyx);
}

void ClassicRoomPolicies::invalidate() {
    disabled_=true;
    rooms_.clear();
    prop_requests_.clear();
}

void ClassicRoomPolicies::issue(Slot& slot,std::string command,Result& result) {
    if (command=="IRCX") {
        if (ircx_reply_) {
            if (auto next=slot.policy.receive(*ircx_reply_,verified_,nick_))
                issue(slot,std::move(*next),result);
            return;
        }
        if (asked_ircx_) return;
        asked_ircx_=true;
    } else {
        const auto target=command.substr(5,command.find(' ',5)-5);
        auto& queue=prop_requests_[ascii_key(target)];
        if (queue.size()>=64) {disabled_=true;return;}
        queue.push_back(true);
    }
    result.send.push_back(std::move(command));
}

ClassicRoomPolicies::Result ClassicRoomPolicies::receive(const Message& message,bool tls) {
    Result result;
    const auto& p=message.parameters;
    // The original client does not use tagged numeric replies to grant room
    // permissions. Even a replayed PROP can safely force a new direct read.
    if ((message.tags.contains("batch") || message.tags.contains("label")) &&
        !command_is(message.command, "PROP") && !command_is(message.command, "PART") &&
        !command_is(message.command, "KICK")) return result;
    if (command_is(message.command,"CAP")) {
        const bool was_active=active();
        seed_.receive(message,tls,nick_);
        if (!was_active && active()) for (auto& [name,slot]:rooms_) {
            slot.policy.recognize();
            if (auto cmd=slot.policy.query()) issue(slot,std::move(*cmd),result);
        }
        if (p.size()==3 && command_is(p[1],"LS") && server_.empty()) result.send.emplace_back("CAP END");
        result.consumed=true;
        return result;
    }
    if (message.command=="421" && p.size()>=2 && command_is(p[1],"CAP")) {result.consumed=true;return result;}
    if (message.command=="001" && server_.empty() && !p.empty() && !message.prefix.empty() &&
        message.prefix.find_first_of("!@")==std::string::npos) {
        nick_=p[0]; server_=message.prefix; verified_=tls;
        seed_.receive(message,tls,nick_);
    }
    if (server_.empty() || p.empty() || disabled_) return result;
    if (message.command=="005" && verified_ && tls && message.prefix==server_ && ascii_equal(p[0],nick_)) {
        for(const auto& option:p){
            if(option=="-CASEMAPPING") case_mapping_.clear();
            if(option.starts_with("CASEMAPPING=")){
                const auto value=option.substr(12);
                case_mapping_=(value=="ascii"||value=="rfc1459"||value=="strict-rfc1459")?value:"";
            }
        }
    }
    const auto from=std::string_view(message.prefix).substr(0,message.prefix.find('!'));
    if (command_is(message.command,"NICK") && ascii_equal(from,nick_)) {nick_=p[0];return result;}
    if (command_is(message.command,"JOIN") && ascii_equal(from,nick_)) {
        const auto key=ascii_key(p[0]);
        if (!rooms_.contains(key) && rooms_.size()>=128) {invalidate(); return result;}
        auto [it,inserted]=rooms_.try_emplace(key);
        auto& slot=it->second;
        if (inserted) slot.policy=seed_;
        if (!slot.joined) {
            slot.joined=true;
            slot.policy.select(p[0]);
            if (auto cmd=slot.policy.query()) issue(slot,std::move(*cmd),result);
        }
        return result;
    }
    if ((command_is(message.command,"PART") && ascii_equal(from,nick_)) ||
        (command_is(message.command,"KICK") && p.size()>=2 && ascii_equal(p[1],nick_))) {
        for (auto it=rooms_.begin();it!=rooms_.end();) {
            if (!possibly_same_room(it->first,p[0])) {++it;continue;}
            it->second.joined=false;
            it->second.changing=false;
            it->second.policy.select({});
            if (!prop_requests_.contains(it->first)) it=rooms_.erase(it);
            else ++it;
        }
        return result;
    }
    if ((!active() || !verified_ || !tls) && message.command!="818" && message.command!="819") return result;
    if (message.command=="800" && asked_ircx_ && message.prefix==server_ && ascii_equal(p[0],nick_) && p.size()>=2) {
        if (!ircx_reply_) result.consumed=true;
        ircx_reply_=message;
        for (auto& [name,slot]:rooms_) if (auto cmd=slot.policy.receive(message,tls,nick_)) issue(slot,std::move(*cmd),result);
    } else if (command_is(message.command,"PROP")) {
        for (auto& [name,slot]:rooms_) if (auto cmd=slot.policy.receive(message,tls,nick_)) issue(slot,std::move(*cmd),result);
    } else if ((message.command=="818" || message.command=="819") && message.prefix==server_ && ascii_equal(p[0],nick_) && p.size()>=2) {
        const auto key=ascii_key(p[1]);
        auto pending=prop_requests_.find(key);
        if (pending==prop_requests_.end() || pending->second.empty()) return result;
        const bool ours=pending->second.front();
        if (message.command=="819") {
            pending->second.pop_front();
            if (pending->second.empty()) prop_requests_.erase(pending);
        }
        auto it=rooms_.find(key);
        if (ours && it!=rooms_.end() && verified_ && tls) {
            result.consumed=true;
            if (auto cmd=it->second.policy.receive(message,tls,nick_)) issue(it->second,std::move(*cmd),result);
        }
        if (!ours && message.command=="819" && it!=rooms_.end() && it->second.joined)
            if (auto cmd=it->second.policy.query()) issue(it->second,std::move(*cmd),result);
        if (it!=rooms_.end() && !it->second.joined && !prop_requests_.contains(key)) rooms_.erase(it);
    }
    return result;
}

bool ClassicRoomPolicies::allows(std::string_view channel) const {
    if (!active()) return true;
    auto it=rooms_.find(ascii_key(channel));
    return !disabled_ && it!=rooms_.end() && it->second.joined && it->second.policy.allows_message(channel);
}

const ClassicRoomPolicies::Slot* ClassicRoomPolicies::protected_slot(std::string_view room) const {
    const auto key=ascii_key(room);
    auto fold=[&](std::string value){
        if(case_mapping_=="strict-rfc1459" || case_mapping_=="rfc1459"){
            for(char& c:value){
                if(c=='[')c='{';else if(c==']')c='}';else if(c=='\\')c='|';
                else if(c=='^' && case_mapping_=="rfc1459")c='~';
            }
        }
        return value;
    };
    const auto canonical=fold(key);
    const Slot* result=nullptr;
    for(const auto& [name,slot]:rooms_){
        if(!slot.joined || fold(name)!=canonical)continue;
        if(result)return nullptr; // Ambiguous local state cannot select an epoch.
        result=&slot;
    }
    return result;
}
ClassicRoomPolicies::Slot* ClassicRoomPolicies::protected_slot(std::string_view room) {
    return const_cast<Slot*>(std::as_const(*this).protected_slot(room));
}
RoomEncryption ClassicRoomPolicies::encryption(std::string_view room) const {
    const auto* slot=protected_slot(room);
    return !disabled_ && verified_ && active() && slot ? slot->policy.encryption() : RoomEncryption::unknown;
}
bool ClassicRoomPolicies::redact_content(std::string_view targets) const {
    if (!active()) return false;
    while (!targets.empty()) {
        const auto comma=targets.find(',');
        auto target=targets.substr(0,comma);
        // IRC status prefixes may precede a channel. A leading & can also
        // denote a local channel, so preserve it unless directly followed by #.
        while (!target.empty() && std::string_view("~@%+!").find(target.front())!=target.npos)
            target.remove_prefix(1);
        if(target.starts_with("&#"))target.remove_prefix(1);
        if (!target.empty() && (target.front()=='#' || target.front()=='&') && !allows(target)) return true;
        if (comma==targets.npos)break;
        targets.remove_prefix(comma+1);
    }
    return false;
}
void ClassicRoomPolicies::hold_policy_change(std::string_view room) {
    auto* slot=protected_slot(room);
    if(!slot)return;
    slot->changing=true;
    slot->policy.hold_local_change();
}
std::vector<std::string> ClassicRoomPolicies::finish_policy_change(std::string_view room) {
    auto* slot=protected_slot(room);
    if(!slot || !slot->changing)return {};
    slot->changing=false;
    Result result;
    if(auto cmd=slot->policy.finish_local_change())issue(*slot,std::move(*cmd),result);
    return result.send;
}

bool ClassicRoomPolicies::queued_allowed() const {
    return std::all_of(queued_rooms_.begin(),queued_rooms_.end(),[&](const auto& room){return allows(room);});
}

bool ClassicRoomPolicies::outbound(std::string_view raw) {
    if (raw.ends_with("\r\n")) raw.remove_suffix(2);
    if (raw.find_first_of("\r\n")!=raw.npos) return false;
    auto word=[&] {
        while (raw.starts_with(' ')) raw.remove_prefix(1);
        auto end=raw.find(' ');
        auto token=raw.substr(0,end);
        raw.remove_prefix(end==raw.npos ? raw.size() : end);
        return token;
    };
    auto cmd=word();
    if (cmd.starts_with('@')) cmd=word();
    if (cmd.starts_with(':')) cmd=word();
    if (command_is(cmd,"PROP")) {
        const auto target=word();
        if (!disabled_ && !target.empty() && (target.front()=='#' || target.front()=='&')) {
            auto key=ascii_key(target);
            if (!prop_requests_.contains(key) && prop_requests_.size()>=256) {invalidate();return false;}
            auto& queue=prop_requests_[key];
            if (queue.size()>=64) {invalidate();return false;}
            queue.push_back(false);
            const auto property=word();
            if ((ascii_equal(property,"encryption-policy") || ascii_equal(property,"SECURITY")) &&
                raw.find_first_not_of(' ')!=raw.npos) {
                for (auto& [name,slot]:rooms_) if (slot.joined && !slot.changing && possibly_same_room(name,target))
                    slot.policy.select(name);
            }
        }
        return true;
    }
    if (!active()) return true;
    for (const auto content:{"PRIVMSG","NOTICE","DATA","WHISPER","TAGMSG","CPRIVMSG","CNOTICE","EDIT","EDITMSG","REDACT","REACT"})
        if (command_is(cmd,content)) {
            const auto room=word();
            if (!allows(room)) return false;
            queued_rooms_.insert(ascii_key(room));
            return true;
        }
    return true;
}

bool encrypted_room_message(const Message& message) {
    return message.parameters.size()>=2 && (message.parameters[1].starts_with("ONYXROOM1 ") ||
        message.tags.contains("+onyx/e2ee"));
}

std::string display_room_message(const Message& message) {
    return encrypted_room_message(message) ? "[Encrypted room message]" : message.parameters.at(1);
}

bool LineBuffer::append(std::string_view bytes, std::vector<std::string>& lines) {
    if (failed_) return false;
    const auto fail = [this] {
        failed_ = true;
        pending_.clear();
        return false;
    };
    // A whole line at a time: memchr finds the ends, and a line that arrives in
    // one read is copied once, straight into its own string.
    while (!bytes.empty()) {
        // A CR that ended the previous read must be followed by LF.
        if (!pending_.empty() && pending_.back() == '\r' && bytes.front() != '\n') return fail();
        const void* found = std::memchr(bytes.data(), '\n', bytes.size());
        const std::size_t length = found ? std::size_t(static_cast<const char*>(found) - bytes.data()) + 1 : bytes.size();
        const std::string_view piece = bytes.substr(0, length);
        const std::string_view body = found ? piece.substr(0, length - 1) : piece;
        if (std::memchr(body.data(), '\0', body.size())) return fail();
        // CR only as the last byte before LF (or of this read, with LF to come).
        const void* cr = std::memchr(body.data(), '\r', body.size());
        if (cr && static_cast<const char*>(cr) != body.data() + body.size() - 1) return fail();
        if (found && !cr && (!body.empty() || pending_.empty() || pending_.back() != '\r')) return fail();
        const char first = pending_.empty() ? piece.front() : pending_.front();
        if (pending_.size() + piece.size() > (first == '@' ? max_tagged_line : max_legacy_line)) return fail();
        if (!found) {
            pending_.append(piece);
            break;
        }
        if (pending_.empty()) lines.emplace_back(piece);
        else {
            pending_.append(piece);
            lines.push_back(std::move(pending_));
            pending_.clear();
        }
        bytes.remove_prefix(length);
    }
    return true;
}

void LineBuffer::reset() {
    pending_.clear();
    failed_ = false;
}

std::optional<Message> parse(std::string_view line) {
    if (line.size() > (line.starts_with('@') ? max_tagged_line : max_legacy_line)) return std::nullopt;
    if (line.ends_with("\r\n")) line.remove_suffix(2);
    if (line.empty() || line.find_first_of("\r\n\0", 0, 3) != std::string_view::npos)
        return std::nullopt;

    Message result;
    if (line.front() == '@') {
        auto end = line.find(' ');
        if (end == std::string_view::npos || end == 1 || end + 1 > max_tag_header) return std::nullopt;
        auto tags = line.substr(1, end - 1);
        result.tags.reserve(std::size_t(std::count(tags.begin(), tags.end(), ';')) + 1);
        while (!tags.empty()) {
            auto separator = tags.find(';');
            auto item = tags.substr(0, separator);
            auto equals = item.find('=');
            auto key = item.substr(0, equals);
            if (key.empty()) return std::nullopt;
            std::optional<std::string> value;
            if (equals != std::string_view::npos) value = unescape(item.substr(equals + 1));
            result.tags.insert_or_assign(std::string(key), std::move(value));
            if (separator == std::string_view::npos) break;
            tags.remove_prefix(separator + 1);
            if (tags.empty()) return std::nullopt;
        }
        line.remove_prefix(end + 1);
    }
    while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    if (line.empty()) return std::nullopt;
    if (line.front() == ':') {
        auto end = line.find(' ');
        if (end == std::string_view::npos || end == 1) return std::nullopt;
        result.prefix = line.substr(1, end - 1);
        line.remove_prefix(end + 1);
    }
    while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
    auto end = line.find(' ');
    result.command = line.substr(0, end);
    if (result.command.empty()) return std::nullopt;
    // RFC 1459/IRCv3 commands are either alphabetic names or exactly three
    // decimal digits (numeric replies). A mixed alphanumeric token is not a
    // command, even though it is easy to mistake for one when parsing loosely.
    const bool alphabetic = std::all_of(result.command.begin(), result.command.end(),
        [](unsigned char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); });
    const bool numeric = result.command.size() == 3 &&
        std::all_of(result.command.begin(), result.command.end(),
            [](unsigned char c) { return c >= '0' && c <= '9'; });
    // Onyx v2 delivers group control records with these three dotted commands.
    // Parsing the envelope is independent of capability negotiation and trust.
    // The device directory command is used both by the reviewed writer and
    // by native raw-command fencing. IRC command names are case-insensitive.
    for (char& c : result.command)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - ('a' - 'A'));
    const bool onyx_record = result.command=="E2EEKEY" || result.command=="E2EEGROUP" || result.command == "E2EE.KEYPACKAGE" || result.command == "E2EE.COMMIT" ||
                             result.command == "E2EE.WELCOME";
    if (!alphabetic && !numeric && !onyx_record) return std::nullopt;
    if (end == std::string_view::npos) return result;
    line.remove_prefix(end + 1);
    result.parameters.reserve(4);
    while (!line.empty()) {
        while (!line.empty() && line.front() == ' ') line.remove_prefix(1);
        if (line.empty()) break;
        if (result.parameters.size() == 15) return std::nullopt;
        if (line.front() == ':') {
            result.parameters.emplace_back(line.substr(1));
            break;
        }
        end = line.find(' ');
        result.parameters.emplace_back(line.substr(0, end));
        if (end == std::string_view::npos) break;
        line.remove_prefix(end + 1);
    }
    return result;
}

std::string Capabilities::begin(std::set<std::string> implemented, std::string mechanism) {
    std::vector<std::string> candidates;
    for (size_t start = 0; !mechanism.empty() && start <= mechanism.size();) {
        const size_t comma = mechanism.find(',', start);
        std::string name = mechanism.substr(start, comma == mechanism.npos ? mechanism.npos : comma - start);
        if (name != "PLAIN" && name != "SESSION-TOKEN" && name != "EXTERNAL" && !Scram::supported(name))
            throw std::invalid_argument("unsupported SASL mechanism");
        candidates.push_back(std::move(name));
        if (comma == mechanism.npos) break;
        start = comma + 1;
    }
    if (!mechanism.empty()) implemented.insert("sasl");
    constexpr std::string_view allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-./";
    for (const auto& name : implemented) {
        if (name.empty() || name.front() == '-' || name.size() > 510 - request_prefix.size() ||
            name.find_first_not_of(allowed) != name.npos)
            throw std::invalid_argument("invalid IRC capability name");
    }
    *this = Capabilities{};
    implemented_ = std::move(implemented);
    if (!candidates.empty()) {
        mechanism_ = candidates.front();
        fallbacks_.assign(candidates.begin() + 1, candidates.end());
        auth_ = Auth::negotiating;
    }
    phase_ = Phase::listing;
    return "CAP LS 302";
}

std::vector<std::string> Capabilities::requests() {
    std::vector<std::string> lines;
    for (const auto& name : requestable(implemented_)) {
        if (declined_.contains(name) || !pending_.insert(name).second) continue;
        if (lines.empty() || lines.back().size() + 1 + name.size() > 510)
            lines.emplace_back(request_prefix);
        else
            lines.back() += ' ';
        lines.back() += name;
    }
    return lines;
}

std::vector<std::string> Capabilities::receive(const Message& message) {
    const bool active = phase_ != Phase::passive;
    const auto failed = [&] {
        auth_ = Auth::failed;
        phase_ = Phase::unavailable;
        return std::vector<std::string>{};
    };
    if (auth_ == Auth::failed) return {};
    if ((auth_ == Auth::authenticated || auth_ == Auth::second_factor) && message.command == "901") return failed();
    if (message.command == "904" && (auth_ == Auth::challenge || auth_ == Auth::payload || auth_ == Auth::result)) {
        const std::string_view reason = message.parameters.empty() ? std::string_view() : message.parameters.back();
        if (offered_.contains("onyx/2fa") && reason.starts_with("Two-factor authentication required")) {
            // The password was right. Registration continues so IDENTIFY can carry the code.
            auth_ = Auth::second_factor;
            server_data_.clear();
            collecting_.clear();
            if (phase_ == Phase::requesting && pending_.empty()) {
                phase_ = Phase::finished;
                return {"CAP END"};
            }
            return {};
        }
        while (!fallbacks_.empty()) {
            std::string next = std::move(fallbacks_.front());
            fallbacks_.erase(fallbacks_.begin());
            if (!offers_mechanism(next)) continue;
            mechanism_ = std::move(next);
            auth_ = Auth::challenge;
            server_data_.clear();
            collecting_.clear();
            return {"AUTHENTICATE " + mechanism_};
        }
        return failed();
    }
    if (exchanging()) {
        if (message.command == "001" || message.command == "902" || message.command == "904" ||
            message.command == "905" || message.command == "906" || message.command == "907" ||
            (message.command == "421" && message.parameters.size() > 1 &&
             (command_is(message.parameters[1], "CAP") || command_is(message.parameters[1], "AUTHENTICATE"))))
            return failed();
        if (command_is(message.command, "AUTHENTICATE")) {
            if (message.parameters.size() != 1) return failed();
            const std::string& data = message.parameters[0];
            if (auth_ == Auth::challenge) {
                if (data != "+") return failed();
                server_data_.clear();
                auth_ = Auth::payload;
                return {};
            }
            // SCRAM continues with server challenges, sent in 400-byte chunks.
            if (auth_ != Auth::result || !Scram::supported(mechanism_) || data.empty() || data.size() > 400)
                return failed();
            if (data != "+") collecting_ += data;
            if (collecting_.size() > 8192) return failed();
            if (data.size() == 400) return {};
            if (collecting_.empty()) return failed();
            server_data_ = std::move(collecting_);
            collecting_.clear();
            auth_ = Auth::payload;
            return {};
        }
        if (message.command == "903") {
            if (auth_ != Auth::result) return failed();
            auth_ = Auth::authenticated;
            if (phase_ == Phase::requesting && pending_.empty()) {
                phase_ = Phase::finished;
                return {"CAP END"};
            }
            return {};
        }
    }
    if (active && (phase_ == Phase::listing || phase_ == Phase::requesting)) {
        // Legacy servers may reject CAP or finish registration without replying to LS.
        if (message.command == "001" || (message.command == "421" && message.parameters.size() >= 2 &&
                                          command_is(message.parameters[1], "CAP"))) {
            phase_ = Phase::unavailable;
            offered_.clear();
            enabled_.clear();
            pending_.clear();
            listing_complete_ = false;
        }
    }
    if (phase_ == Phase::unavailable || !command_is(message.command, "CAP") || message.parameters.size() < 3)
        return {};
    std::string action = message.parameters[1];
    for (char& c : action) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    const bool continuation = message.parameters.size() == 4 && message.parameters[2] == "*";
    if (message.parameters.size() != 3 && !(action == "LS" && continuation)) return {};
    if (action == "LS") {
        if (active && phase_ != Phase::listing) return {};
        if (!listing_in_progress_) offered_.clear();
        listing_in_progress_ = continuation;
        listing_complete_ = !continuation;
    } else if (action != "NEW" && action != "DEL" && action != "ACK" && action != "NAK") {
        return {};
    }

    apply_tokens(message.parameters.back(), [&](std::string_view token) {
        const bool remove = token.starts_with('-');
        if (remove) token.remove_prefix(1);
        const auto equals = token.find('=');
        if (equals != token.npos && action != "LS" && action != "NEW") return;
        const std::string name(token.substr(0, equals));
        const bool deferredGroup = !mechanism_.empty() && (name=="onyx/e2ee" || name=="account-notify");
        // onyx/2fa only describes the server; it is never requested.
        const bool informational = name == "onyx/2fa";
        if (name.empty() || (active && name != "cap-notify" && !deferredGroup && !informational && !implemented_.contains(name))) return;
        if (action == "LS" || action == "NEW") {
            if (remove) return;
            offered_[name] = equals == token.npos ? "" : std::string(token.substr(equals + 1));
            if (action == "NEW") declined_.erase(name);
            if (active && name == "cap-notify") enabled_.insert(name); // implicit with CAP 302
        } else if (action == "DEL") {
            offered_.erase(name);
            enabled_.erase(name);
            pending_.erase(name);
            declined_.erase(name);
        } else if (action == "ACK") {
            const bool requested = pending_.erase(name) != 0;
            if (remove) enabled_.erase(name);
            else if (!active || requested) enabled_.insert(name);
        } else if (pending_.erase(name)) {
            declined_.insert(name);
        }
    });

    std::vector<std::string> lines;
    if (!active || !listing_complete_) return lines;
    if (exchanging()) {
        const auto sasl = offered_.find("sasl");
        if (sasl == offered_.end() || declined_.contains("sasl")) return failed();
        if (auth_ == Auth::negotiating) {
            // Use the first preferred mechanism the server offers.
            while (!offers_mechanism(mechanism_)) {
                if (fallbacks_.empty()) return failed();
                mechanism_ = std::move(fallbacks_.front());
                fallbacks_.erase(fallbacks_.begin());
            }
        } else if (!offers_mechanism(mechanism_)) {
            return failed();
        }
        if (auth_ == Auth::negotiating && enabled("sasl")) {
            auth_ = Auth::challenge;
            lines.emplace_back("AUTHENTICATE " + mechanism_);
        }
    }
    if (action == "LS" || action == "NEW") {
        if (phase_ == Phase::listing) phase_ = Phase::requesting;
        lines = requests();
    }
    if (phase_ == Phase::requesting && pending_.empty() &&
        (auth_ == Auth::off || auth_ == Auth::authenticated || auth_ == Auth::second_factor)) {
        lines.emplace_back("CAP END");
        phase_ = Phase::finished;
    }
    return lines;
}

bool Capabilities::offers_mechanism(const std::string& name) const {
    const auto sasl = offered_.find("sasl");
    if (sasl == offered_.end()) return false;
    return sasl->second.empty() || ("," + sasl->second + ",").find("," + name + ",") != std::string::npos;
}

bool Capabilities::absorbs(const Message& message) {
    if (!final_ack_ || message.command != "907") return false;
    final_ack_ = false;
    return true;
}

std::vector<std::string> Capabilities::request_group_features() {
    if (phase_!=Phase::finished || auth_!=Auth::authenticated || !offered_.contains("onyx/e2ee") ||
        !offered_.contains("account-notify") || !enabled("message-tags") || !enabled("account-tag")) return {};
    implemented_.insert({"onyx/e2ee","account-notify"});
    return requests();
}

std::vector<std::string> Capabilities::requestable(const std::set<std::string>& implemented) const {
    std::vector<std::string> result;
    if (!listing_complete_) return result;
    const auto available = [&](const char* name) {
        return offered_.contains(name) && implemented.contains(name) && !declined_.contains(name);
    };
    for (const auto& name : implemented) {
        if (name == "draft/message-redaction" && !available("message-tags")) continue;
        if (phase_ != Phase::passive && (name == "draft/chathistory" || name == "labeled-response" || name == "onyx/bouncer") &&
            (!available("batch") || !available("message-tags"))) continue;
        if (phase_ != Phase::passive && (name == "draft/chathistory" || name == "onyx/bouncer") && !available("server-time")) continue;
        if (offered_.contains(name) && !enabled_.contains(name)) result.push_back(name);
    }
    return result;
}

bool Capabilities::enabled(std::string_view name) const {
    return enabled_.contains(std::string(name));
}

namespace {

std::string tag_value(const Message& message, const char* key) {
    const auto it = message.tags.find(key);
    return it != message.tags.end() && it->second ? *it->second : std::string{};
}

bool wire_atom(std::string_view value) {
    return !value.empty() && value.size() <= 256 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > 32 && c != 127; });
}

} // namespace

void ChannelHistory::cancel() {
    pending_.reset();
}

void ChannelHistory::expire() {
    // Without a label, a late reply cannot be distinguished from a retry.
    if (pending_ && pending_->label.empty()) exhausted_ = true;
    cancel();
}

void ChannelHistory::select(std::string channel) {
    cancel();
    cursor_.clear();
    rewind_.reset();
    exhausted_ = false;
    channel_ = wire_atom(channel) && channel.front() != ':' && channel.find(',') == channel.npos
        ? std::move(channel) : std::string{};
}

std::optional<std::string> ChannelHistory::request(bool labeled) {
    if (!can_request()) return std::nullopt;
    Request request;
    if (labeled) request.label = "cc" + std::to_string(++next_label_);
    std::string line = labeled ? "@label=" + request.label + " " : "";
    line += cursor_.empty() ? "CHATHISTORY LATEST " : "CHATHISTORY BEFORE ";
    line += channel_ + " " + (cursor_.empty() ? "*" : cursor_) + " " + std::to_string(limit_);
    if (line.size() > 510) return std::nullopt;
    pending_ = std::move(request);
    return line;
}

char ChannelHistory::fold_channel_char(char c) const {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    if (case_mapping_ != "ascii") {
        if (c == '[') return '{';
        if (c == ']') return '}';
        if (c == '\\') return '|';
        if (c == '^' && case_mapping_ == "rfc1459") return '~';
    }
    return c;
}

std::string ChannelHistory::channel_key(std::string_view name) const {
    std::string result(name);
    for (char& c : result) c = fold_channel_char(c);
    return result;
}

bool ChannelHistory::same_channel(std::string_view a, std::string_view b) const {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [&](char x, char y) { return fold_channel_char(x) == fold_channel_char(y); });
}

bool ChannelHistory::accept_redaction(const Message& m, std::string_view server) {
    if (!command_is(m.command, "REDACT") || server.empty() || channel_.empty() ||
        m.parameters.size() < 2 || m.parameters.size() > 3 || m.tags.contains("batch") ||
        m.tags.contains("label") || !same_channel(channel_, m.parameters[0])) return false;
    // Onyx checks channel-operator authority, then broadcasts the command with
    // the operator's full prefix. A NOTICE or PRIVMSG has no such authority.
    const auto bang = m.prefix.find('!');
    const auto at = m.prefix.find('@');
    if (m.prefix != server && (bang == 0 || bang == m.prefix.npos || at == m.prefix.npos ||
        at <= bang + 1 || at + 1 == m.prefix.size())) return false;
    const auto& id = m.parameters[1];
    if (id.empty() || id.size()>256 ||
        !std::all_of(id.begin(),id.end(),[](unsigned char c){return c>=0x21 && c<=0x7e;}))
        return false;
    const auto room=redaction_room_key();
    if (redactions_[room].insert(id).second) {
        redaction_order_.emplace_back(room,id);
        if (redaction_order_.size()>2048) {
            const auto& oldest=redaction_order_.front();
            auto prior=redactions_.find(oldest.first);
            prior->second.erase(oldest.second);
            if (prior->second.empty()) redactions_.erase(prior);
            redaction_order_.pop_front();
        }
    }
    const auto matches=[&](const HistoryEntry& entry){return entry.msgid==id;};
    if (pending_) std::erase_if(pending_->entries,matches);
    if (rewind_) std::erase_if(*rewind_,matches);
    return true;
}

bool ChannelHistory::redacted(std::string_view id) const {
    if (id.empty() || channel_.empty()) return false;
    const auto key=redaction_room_key();
    const auto room=redactions_.find(key);
    return (room != redactions_.end() && room->second.contains(id)) || (stored_redaction_ && stored_redaction_(key,id));
}

bool ChannelHistory::issued_label(std::string_view label) const {
    if (!label.starts_with("cc")) return false;
    label.remove_prefix(2);
    std::uint64_t id = 0;
    const auto end = label.data() + label.size();
    const auto parsed = std::from_chars(label.data(), end, id);
    return parsed.ec == std::errc{} && parsed.ptr == end && id > 0 && id <= next_label_;
}

void ChannelHistory::isupport(const Message& message) {
    for (const std::string& param : message.parameters) {
        const std::string_view token = param;
        if (token.starts_with("CHATHISTORY=")) {
            const auto number = token.substr(12);
            unsigned value = 0;
            const auto parsed = std::from_chars(number.data(), number.data() + number.size(), value);
            if (parsed.ec == std::errc{} && parsed.ptr == number.data() + number.size())
                limit_ = value ? std::min(value, 50U) : 50;
        } else if (token.starts_with("MSGREFTYPES=")) {
            refs_.clear();
            auto names = token.substr(12);
            while (!names.empty()) {
                auto comma = names.find(',');
                const auto name = names.substr(0, comma);
                if (name == "msgid" || name == "timestamp") refs_.emplace_back(name);
                if (comma == names.npos) break;
                names.remove_prefix(comma + 1);
            }
        } else if (token.starts_with("CASEMAPPING=")) {
            auto value = token.substr(12);
            if (value == "ascii" || value == "rfc1459" || value == "strict-rfc1459") case_mapping_ = value;
        } else if (token == "-CHATHISTORY") limit_ = 50;
        else if (token == "-MSGREFTYPES") refs_ = {"msgid", "timestamp"};
    }
}

HistoryResult ChannelHistory::finish() {
    auto request = std::move(*pending_);
    cancel();
    if (!request.history_closed)
        return {HistoryResult::Kind::failed, {}, "The server returned no history batch."};
    std::string next;
    if (!request.entries.empty()) {
        const auto& first = request.entries.front();
        for (const auto& ref : refs_) {
            const auto& value = ref == "msgid" ? first.msgid : first.time;
            if (wire_atom(value)) { next = ref + "=" + value; break; }
        }
    }
    exhausted_ = request.end_of_history || next.empty() || next == cursor_;
    cursor_ = std::move(next);
    return {HistoryResult::Kind::page, std::move(request.entries), {}};
}

HistoryResult ChannelHistory::batch(const Message& message, const std::string& parent, const std::string& label, bool onyx_bouncer) {
    const auto& params = message.parameters;
    if (params.empty() || params.front().size() < 2) return {HistoryResult::Kind::invalid};
    const std::string id = params.front().substr(1);
    if (!wire_atom(id)) return {HistoryResult::Kind::invalid};
    if (params.front().front() == '+') {
        if (params.size() < 2 || batches_.size() >= 64 || batches_.contains(id))
            return {HistoryResult::Kind::invalid};
        Batch node;
        if (!parent.empty()) node = batches_.at(parent);
        node.parent = parent;
        if (!label.empty()) {
            if (!node.label.empty() && node.label != label) return {HistoryResult::Kind::invalid};
            node.label = label;
        }
        const bool matching = pending_ && node.label == pending_->label;
        if (issued_label(label)) node.history_response = true;
        if (matching && !label.empty() && pending_->root.empty()) pending_->root = id;
        if (params[1] == "chathistory" && node.history_id.empty()) {
            node.history_id = id;
            if (onyx_bouncer && id == "rewind" && parent.empty() && label.empty() &&
                params.size() == 3 && same_channel(params[2], channel_)) {
                rewind_.emplace();
            } else if (matching && params.size() >= 3 && same_channel(params[2], channel_) && pending_->history_id.empty()) {
                pending_->history_id = id;
                if (pending_->root.empty()) pending_->root = id;
                pending_->end_of_history = message.tags.contains("draft/chathistory-end");
            }
        } else if (params[1] == "draft/chathistory-targets") {
            node.history_id = id; // Target listings are replay data too.
        }
        batches_.emplace(id, std::move(node));
        return {};
    }
    if (params.front().front() != '-' || params.size() != 1) return {HistoryResult::Kind::invalid};
    const auto it = batches_.find(id);
    if (it == batches_.end() || it->second.parent != parent) return {HistoryResult::Kind::invalid};
    for (const auto& [child, node] : batches_) if (node.parent == id) return {HistoryResult::Kind::invalid};
    batches_.erase(it);
    if (id == "rewind" && rewind_) {
        auto entries = std::move(*rewind_);
        rewind_.reset();
        return {HistoryResult::Kind::rewind, std::move(entries), {}};
    }
    if (pending_ && pending_->history_id == id) pending_->history_closed = true;
    if (pending_ && pending_->root == id) return finish();
    return {};
}

HistoryResult ChannelHistory::receive(const Message& message, bool onyx_bouncer) {
    if (!onyx_bouncer) rewind_.reset();
    const auto parent = tag_value(message, "batch");
    const auto it = batches_.find(parent);
    if (message.tags.contains("batch") && it == batches_.end()) return {};
    const auto label = tag_value(message, "label");
    if (command_is(message.command, "BATCH")) return batch(message, parent, label, onyx_bouncer);
    if (it != batches_.end() && !it->second.history_id.empty()) {
        // Replay of JOIN, CAP, PING, and other control events never affects live state.
        if ((!command_is(message.command, "PRIVMSG") && !command_is(message.command, "NOTICE")) ||
            message.parameters.size() != 2 || !same_channel(message.parameters[0], channel_)) return {};
        const bool rewind = rewind_ && parent == "rewind";
        if (!rewind && (!pending_ || pending_->history_closed || pending_->history_id != it->second.history_id ||
            pending_->label != it->second.label)) return {};
        auto& entries = rewind ? *rewind_ : pending_->entries;
        if (redacted(tag_value(message,"msgid"))) return {};
        if (entries.size() >= (rewind ? 64U : 256U)) return {HistoryResult::Kind::invalid};
        entries.push_back({message.prefix.substr(0, message.prefix.find('!')),
                                     display_room_message(message), tag_value(message, "msgid"), tag_value(message, "time"), {}});
        if(command_is(message.command,"PRIVMSG") && message.parameters[1].starts_with("ONYXROOM1 ") &&
           message.parameters[1].size()<=4096)entries.back().sealed=message;
        return {};
    }
    const std::string& effective = label.empty() && it != batches_.end() ? it->second.label : label;
    const bool matched = pending_ && effective == pending_->label;
    const bool failure = command_is(message.command, "FAIL") && !message.parameters.empty() &&
                         command_is(message.parameters[0], "CHATHISTORY");
    const bool numeric_error = message.command.size() == 3 &&
                               (message.command[0] == '4' || message.command[0] == '5');
    if (matched && (failure || (!effective.empty() && (numeric_error || command_is(message.command, "ACK"))))) {
        cancel();
        return {HistoryResult::Kind::failed, {}, (failure || numeric_error) && !message.parameters.empty()
            ? message.parameters.back() : "The server acknowledged the request without returning history."};
    }
    // A response to the outstanding history query cannot drive registration or membership.
    if (issued_label(effective) || (it != batches_.end() && it->second.history_response) ||
        command_is(message.command, "ACK")) return {};
    if (message.command == "005") isupport(message);
    return {HistoryResult::Kind::live};
}

namespace {
std::string_view nick_of(std::string_view prefix) {
    return prefix.substr(0, prefix.find_first_of("!@"));
}
bool valid_nick(std::string_view nick) {
    return !nick.empty() && nick.size() <= 64 && nick.find_first_of(" ,*?!@\r\n\0", 0, 9) == std::string_view::npos &&
           nick.front() != '#' && nick.front() != '&' && nick.front() != ':';
}
} // namespace

void Session::reset(std::string nick) {
    nick_ = std::move(nick);
    channel_.clear();
    server_.clear();
    casemapping_ = "rfc1459";
    syntax_ = {};
    registered_ = false;
    joins_ = 0;
    rooms_.clear();
}

std::string fold_name(std::string_view name, std::string_view casemapping) {
    std::string result(name);
    for (char& c : result) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        else if (casemapping != "ascii") {
            if (c == '[') c = '{';
            else if (c == ']') c = '}';
            else if (c == '\\') c = '|';
            else if (c == '^' && casemapping == "rfc1459") c = '~';
        }
    }
    return result;
}

std::optional<std::string> alternate_nick(std::string_view refused, std::string_view numeric, unsigned attempt) {
    if (attempt >= 5 || (numeric != "432" && numeric != "433" && numeric != "437")) return std::nullopt;
    constexpr std::string_view special = "[]\\`_^{|}";
    std::string nick;
    for (const char c : refused) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool later = (c >= '0' && c <= '9') || c == '-';
        if (letter || special.find(c) != std::string_view::npos || (later && !nick.empty())) nick += c;
    }
    if (numeric == "432") {
        // Too long, a bad character, or a name the server reserves: a short
        // clean name, which every server accepts (RFC 1459 allows nine).
        if (nick.size() > 9) nick.resize(9);
        if (nick.empty() || nick == refused) nick = "ComicUser";
        if (nick == refused) nick = "ComicUse" + std::string(1, char('0' + attempt));
        return nick;
    }
    if (nick.empty()) nick = "ComicUser";
    // Name_ first, then Name1, Name2... at the same length, so a server with a
    // short NICKLEN does not answer 432 next.
    if (attempt == 0) return nick + '_';
    nick.back() = char('0' + attempt);
    return nick;
}

std::string Session::fold(std::string_view name) const {
    return fold_name(name, casemapping_);
}

bool Session::same(std::string_view a, std::string_view b) const {
    return a.size() == b.size() && fold(a) == fold(b);
}

const Session::Room* Session::find(std::string_view room) const {
    if (room.empty()) return nullptr;
    const auto found = rooms_.find(fold(room));
    return found == rooms_.end() ? nullptr : &found->second;
}

Session::Room* Session::find(std::string_view room) {
    return const_cast<Room*>(std::as_const(*this).find(room));
}

bool Session::add(Room& room, std::string_view nick) {
    const auto key = fold(nick);
    if (!valid_nick(nick) || (room.members.size() >= max_members && !room.members.contains(key))) return false;
    room.members.insert_or_assign(key, std::string(nick));
    return true;
}

bool Session::member(std::string_view room, std::string_view nick) const {
    const Room* found = find(room);
    return found && found->members.contains(fold(nick));
}

bool Session::is_operator(std::string_view room, std::string_view nick) const {
    const Room* found = find(room);
    if (!found) return false;
    const auto status = found->status.find(fold(nick));
    if (status == found->status.end()) return false;
    for (const char mode : status->second)
        if (mode != 'h' && syntax_.rank(mode) >= 2) return true;
    return false;
}

char Session::symbol(std::string_view room, std::string_view nick) const {
    const Room* found = find(room);
    if (!found) return 0;
    const auto status = found->status.find(fold(nick));
    if (status == found->status.end()) return 0;
    // PREFIX lists the modes from the highest down.
    for (const char mode : syntax_.prefix_modes())
        if (status->second.find(mode) != std::string::npos) return syntax_.symbol(mode);
    return 0;
}

std::vector<std::string> Session::members(std::string_view room) const {
    std::vector<std::string> result;
    const Room* found = find(room);
    if (!found) return result;
    result.reserve(found->members.size());
    for (const auto& [key, shown] : found->members) result.push_back(shown);
    return result;
}

std::vector<std::string> Session::rooms() const {
    std::vector<const Room*> joined;
    for (const auto& [key, room] : rooms_) joined.push_back(&room);
    std::sort(joined.begin(), joined.end(), [](const Room* a, const Room* b) { return a->order < b->order; });
    std::vector<std::string> result;
    for (const Room* room : joined) result.push_back(room->name);
    return result;
}

bool Session::focus(std::string_view room) {
    const Room* found = find(room);
    if (!found) return false;
    channel_ = found->name;
    return true;
}

Session::Change Session::receive(const Message& message) {
    using Kind = Change::Kind;
    Change change;
    std::string command = message.command;
    for (char& c : command) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    const auto& p = message.parameters;
    if (command == "001") {
        if (registered_ || p.empty() || !valid_nick(p[0])) return change;
        registered_ = true;
        nick_ = p[0];
        server_ = message.prefix;
        change.kind = Kind::registered;
        change.self = true;
        change.who = nick_;
        return change;
    }
    if (!registered_) return change;
    if (command == "005") {
        // Only the registration server's own ISUPPORT may change how names
        // compare. Members already listed are refolded under the new rule.
        if (message.prefix != server_ || message.tags.contains("batch")) return change;
        if (p.size() > 2) syntax_.apply_isupport(std::vector<std::string>(p.begin() + 1, p.end() - 1));
        for (std::size_t i = 1; i + 1 < p.size(); ++i) {
            const std::string_view option = p[i];
            if (!option.starts_with("CASEMAPPING=")) continue;
            const auto value = option.substr(12);
            if (value != "ascii" && value != "rfc1459" && value != "strict-rfc1459") continue;
            casemapping_ = std::string(value);
            std::map<std::string, Room, std::less<>> rooms;
            for (auto& [key, room] : rooms_) {
                std::map<std::string, std::string, std::less<>> members, status;
                // Status is keyed like the members: refold both from the shown name.
                for (auto& [nick, shown] : room.members) {
                    const auto key = fold(shown);
                    if (const auto modes = room.status.find(nick); modes != room.status.end())
                        status.insert_or_assign(key, std::move(modes->second));
                    members.insert_or_assign(key, std::move(shown));
                }
                room.members = std::move(members);
                room.status = std::move(status);
                const auto folded = fold(room.name);
                rooms.insert_or_assign(folded, std::move(room));
            }
            rooms_ = std::move(rooms);
        }
        return change;
    }
    const std::string who(nick_of(message.prefix));
    if (command == "JOIN" && !p.empty()) {
        const auto& name = p[0];
        if (!syntax_.is_channel(name)) return change;
        change.who = who;
        if (same(who, nick_)) {
            Room* room = find(name);
            change.changed = room == nullptr;
            if (!room) {
                if (rooms_.size() >= max_rooms) return change;
                room = &rooms_[fold(name)];
                room->name = name;
                room->order = joins_++;
            }
            change.kind = Kind::joined;
            change.self = true;
            change.room = room->name;
            channel_ = room->name;
            add(*room, nick_);
        } else if (Room* room = find(name); room && add(*room, who)) {
            change.kind = Kind::member_joined;
            change.room = room->name;
            change.changed = true;
        }
        return change;
    }
    if (command == "353" && p.size() >= 4) {
        Room* room = find(p[2]);
        if (!room) return change;
        change.kind = Kind::members;
        change.room = room->name;
        std::string_view list = p[3];
        while (!list.empty()) {
            const auto space = list.find(' ');
            auto entry = list.substr(0, space);
            list = space == std::string_view::npos ? std::string_view{} : list.substr(space + 1);
            auto modes = syntax_.strip_prefixes(entry);
            // Symbols the server's PREFIX did not list, in the usual order.
            static constexpr std::string_view symbols = "~&@%+", letters = "qaohv";
            while (!entry.empty() && symbols.find(entry.front()) != std::string_view::npos) {
                modes += letters[symbols.find(entry.front())];
                entry.remove_prefix(1);
            }
            entry = nick_of(entry);
            if (add(*room, entry)) {
                change.members.emplace_back(entry);
                if (modes.empty()) room->status.erase(fold(entry));
                else room->status.insert_or_assign(fold(entry), std::move(modes));
            }
        }
        return change;
    }
    if ((command == "PART" || command == "KICK") && !p.empty()) {
        Room* room = find(p[0]);
        if (!room || (command == "KICK" && p.size() < 2)) return change;
        change.who = command == "KICK" ? p[1] : who;
        change.self = same(change.who, nick_);
        change.room = room->name;
        if (change.self) {
            change.kind = Kind::left;
            change.changed = true;
            if (same(room->name, channel_)) channel_.clear();
            rooms_.erase(fold(room->name));
        } else {
            change.kind = Kind::member_left;
            change.changed = room->members.erase(fold(change.who)) != 0;
            room->status.erase(fold(change.who));
        }
        return change;
    }
    // Member status changes: +o, -o and the rest of the server's PREFIX modes.
    if (command == "MODE" && p.size() >= 2) {
        Room* room = find(p[0]);
        if (!room) return change;
        const std::vector<std::string> arguments(p.begin() + 2, p.end());
        for (const auto& item : syntax_.parse(p[1], arguments)) {
            if (!syntax_.is_prefix_mode(item.mode) || !room->members.contains(fold(item.argument))) continue;
            auto& modes = room->status[fold(item.argument)];
            const auto at = modes.find(item.mode);
            if (item.add && at == std::string::npos) modes += item.mode;
            else if (!item.add && at != std::string::npos) modes.erase(at, 1);
            if (modes.empty()) room->status.erase(fold(item.argument));
        }
        return change;
    }
    // A rename or quit reaches every room the member was in.
    auto listedIn = [&](std::string_view nick) {
        std::vector<Room*> found;
        for (auto& [key, room] : rooms_)
            if (room.members.contains(fold(nick))) found.push_back(&room);
        std::sort(found.begin(), found.end(), [](const Room* a, const Room* b) { return a->order < b->order; });
        return found;
    };
    if (command == "NICK" && !p.empty() && valid_nick(p[0])) {
        change.kind = Kind::renamed;
        change.who = who;
        change.name = p[0];
        change.self = same(who, nick_);
        if (change.self) nick_ = p[0];
        for (Room* room : listedIn(who)) {
            room->members.erase(fold(who));
            room->members.insert_or_assign(fold(p[0]), p[0]);
            if (const auto status = room->status.find(fold(who)); status != room->status.end()) {
                auto modes = std::move(status->second);
                room->status.erase(status);
                room->status.insert_or_assign(fold(p[0]), std::move(modes));
            }
            change.rooms.push_back(room->name);
            if (same(room->name, channel_)) change.changed = true;
        }
        return change;
    }
    if (command == "QUIT" && !who.empty()) {
        change.kind = Kind::quit;
        change.who = who;
        change.self = same(who, nick_);
        for (Room* room : listedIn(who)) {
            room->members.erase(fold(who));
            room->status.erase(fold(who));
            change.rooms.push_back(room->name);
            if (same(room->name, channel_)) change.changed = true;
        }
        return change;
    }
    return change;
}


// SCRAM client (RFC 5802, RFC 7677). The hash, HMAC and PBKDF2 code is kept
// here so every build of both clients has it, including builds without TLS.
namespace {
constexpr char base64_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

struct Sha256 {
    static constexpr size_t block = 64, digest = 32;
    uint32_t h[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    unsigned char buffer[64]{};
    uint64_t length = 0;
    size_t used = 0;
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void compress(const unsigned char* p) {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 | uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = hh + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(std::string_view data) {
        for (unsigned char byte : data) {
            buffer[used++] = byte;
            if (used == block) { compress(buffer); used = 0; }
        }
        length += data.size();
    }
    std::string finish() {
        const uint64_t bits = length * 8;
        update(std::string_view("\x80", 1));
        while (used != 56) update(std::string_view("\0", 1));
        for (int i = 7; i >= 0; --i) { buffer[used++] = static_cast<unsigned char>(bits >> (i * 8)); }
        compress(buffer);
        std::string out(digest, '\0');
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j) out[i * 4 + j] = static_cast<char>(h[i] >> (24 - j * 8));
        return out;
    }
};

struct Sha512 {
    static constexpr size_t block = 128, digest = 64;
    uint64_t h[8]{0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull,
                  0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
    unsigned char buffer[128]{};
    uint64_t length = 0;
    size_t used = 0;
    static uint64_t rotr(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }
    void compress(const unsigned char* p) {
        static constexpr uint64_t k[80] = {
            0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
            0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
            0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
            0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
            0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
            0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
            0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
            0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
            0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
            0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
            0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
            0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
            0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
            0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
            0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
            0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
            0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
            0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
            0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
            0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};
        uint64_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int j = 0; j < 8; ++j) w[i] = (w[i] << 8) | p[i * 8 + j];
        }
        for (int i = 16; i < 80; ++i) {
            const uint64_t s0 = rotr(w[i - 15], 1) ^ rotr(w[i - 15], 8) ^ (w[i - 15] >> 7);
            const uint64_t s1 = rotr(w[i - 2], 19) ^ rotr(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 80; ++i) {
            const uint64_t t1 = hh + (rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint64_t t2 = (rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(std::string_view data) {
        for (unsigned char byte : data) {
            buffer[used++] = byte;
            if (used == block) { compress(buffer); used = 0; }
        }
        length += data.size();
    }
    std::string finish() {
        const uint64_t bits = length * 8;
        update(std::string_view("\x80", 1));
        while (used != 112) update(std::string_view("\0", 1));
        for (int i = 0; i < 8; ++i) buffer[used++] = 0;  // high 64 bits of the 128-bit length
        for (int i = 7; i >= 0; --i) buffer[used++] = static_cast<unsigned char>(bits >> (i * 8));
        compress(buffer);
        std::string out(digest, '\0');
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 8; ++j) out[i * 8 + j] = static_cast<char>(h[i] >> (56 - j * 8));
        return out;
    }
};

void wipe(std::string& secret) {
    volatile char* p = secret.data();
    for (size_t i = 0; i < secret.size(); ++i) p[i] = 0;
    secret.clear();
}

template <class Hash>
std::string hash(std::string_view data) {
    Hash h;
    h.update(data);
    return h.finish();
}

template <class Hash>
std::string hmac(std::string_view key, std::string_view message) {
    std::string block = key.size() > Hash::block ? hash<Hash>(key) : std::string(key);
    block.resize(Hash::block, '\0');
    std::string inner = block, outer = block;
    for (auto& c : inner) c ^= 0x36;
    for (auto& c : outer) c ^= 0x5c;
    Hash first;
    first.update(inner);
    first.update(message);
    std::string digest = first.finish();
    Hash second;
    second.update(outer);
    second.update(digest);
    std::string result = second.finish();
    wipe(block); wipe(inner); wipe(outer); wipe(digest);
    return result;
}

template <class Hash>
std::string pbkdf2(std::string_view password, std::string_view salt, uint32_t iterations) {
    std::string u = hmac<Hash>(password, std::string(salt) + std::string("\0\0\0\1", 4));
    std::string result = u;
    for (uint32_t i = 1; i < iterations; ++i) {
        std::string next = hmac<Hash>(password, u);
        wipe(u);
        u = std::move(next);
        for (size_t j = 0; j < result.size(); ++j) result[j] ^= u[j];
    }
    wipe(u);
    return result;
}

bool same_secret(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

// The SCRAM attribute value for a name: ',' and '=' are escaped.
std::string sasl_name(std::string_view name) {
    std::string out;
    for (char c : name) {
        if (c == ',') out += "=2C";
        else if (c == '=') out += "=3D";
        else out += c;
    }
    return out;
}
} // namespace

std::string base64_encode(std::string_view data) {
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const uint32_t n = uint32_t(uint8_t(data[i])) << 16 | uint32_t(uint8_t(data[i + 1])) << 8 | uint8_t(data[i + 2]);
        out += base64_alphabet[n >> 18];
        out += base64_alphabet[(n >> 12) & 63];
        out += base64_alphabet[(n >> 6) & 63];
        out += base64_alphabet[n & 63];
    }
    if (i < data.size()) {
        uint32_t n = uint32_t(uint8_t(data[i])) << 16;
        if (i + 1 < data.size()) n |= uint32_t(uint8_t(data[i + 1])) << 8;
        out += base64_alphabet[n >> 18];
        out += base64_alphabet[(n >> 12) & 63];
        out += i + 1 < data.size() ? base64_alphabet[(n >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::optional<std::string> base64_decode(std::string_view text) {
    if (text.size() % 4) return std::nullopt;
    std::string out;
    out.reserve(text.size() / 4 * 3);
    for (size_t i = 0; i < text.size(); i += 4) {
        uint32_t n = 0;
        int padding = 0;
        for (int j = 0; j < 4; ++j) {
            const char c = text[i + j];
            int value;
            if (c == '=') {
                if (i + 4 != text.size() || j < 2) return std::nullopt;
                ++padding;
                value = 0;
            } else {
                if (padding) return std::nullopt;
                const char* found = c ? std::strchr(base64_alphabet, c) : nullptr;
                if (!found) return std::nullopt;
                value = static_cast<int>(found - base64_alphabet);
            }
            n = (n << 6) | static_cast<uint32_t>(value);
        }
        // Bits hidden by padding must be zero, so each value has one encoding.
        if ((padding == 1 && (n & 0xff)) || (padding == 2 && (n & 0xffff))) return std::nullopt;
        out += static_cast<char>(n >> 16);
        if (padding < 2) out += static_cast<char>((n >> 8) & 0xff);
        if (padding < 1) out += static_cast<char>(n & 0xff);
    }
    return out;
}

bool Scram::supported(std::string_view mechanism) {
    return mechanism == "SCRAM-SHA-256" || mechanism == "SCRAM-SHA-512";
}

Scram::Scram(std::string_view mechanism, std::string_view user, std::string_view password, std::string_view client_nonce)
    : sha512_(mechanism == "SCRAM-SHA-512"), password_(password), nonce_(client_nonce) {
    if (!supported(mechanism)) throw std::invalid_argument("unsupported SCRAM mechanism");
    if (client_nonce.size() < 16 || client_nonce.find(',') != std::string_view::npos)
        throw std::invalid_argument("invalid SCRAM nonce");
    for (unsigned char c : client_nonce)
        if (c < 0x21 || c > 0x7e) throw std::invalid_argument("invalid SCRAM nonce");
    bare_ = "n=" + sasl_name(user) + ",r=" + nonce_;
}

Scram::~Scram() {
    wipe(password_);
    wipe(server_signature_);
}

std::string Scram::client_first() const { return "n,," + bare_; }

std::optional<std::string> Scram::respond(std::string_view server_first) {
    if (answered_ || password_.empty() || server_first.size() > 4096) return std::nullopt;
    std::string nonce, salt64;
    std::optional<uint32_t> iterations;
    size_t position = 0;
    int index = 0;
    while (position <= server_first.size()) {
        const size_t comma = server_first.find(',', position);
        const std::string_view field = server_first.substr(position, comma == server_first.npos ? server_first.npos : comma - position);
        if (field.size() < 2 || field[1] != '=') return std::nullopt;
        const std::string_view value = field.substr(2);
        if (index == 0 && field[0] != 'r') return std::nullopt;  // also rejects mandatory "m=" extensions
        if (field[0] == 'r' && index == 0) nonce = value;
        else if (field[0] == 's' && index == 1) salt64 = value;
        else if (field[0] == 'i' && index == 2) {
            if (value.empty() || value.size() > 9 || value.find_first_not_of("0123456789") != value.npos) return std::nullopt;
            iterations = static_cast<uint32_t>(std::stoul(std::string(value)));
        } else if (index < 3) return std::nullopt;
        ++index;
        if (comma == server_first.npos) break;
        position = comma + 1;
    }
    // The server must extend our nonce, and a cheap iteration count would let a
    // hostile server collect proofs that are easy to attack offline.
    if (nonce.size() <= nonce_.size() || nonce.compare(0, nonce_.size(), nonce_) != 0 ||
        nonce.find_first_of(",") != nonce.npos || !iterations || *iterations < 4096 || *iterations > 10000000)
        return std::nullopt;
    for (unsigned char c : nonce)
        if (c < 0x21 || c > 0x7e) return std::nullopt;
    auto salt = base64_decode(salt64);
    if (!salt || salt->empty()) return std::nullopt;
    const std::string without_proof = "c=biws,r=" + nonce;
    const std::string auth_message = bare_ + "," + std::string(server_first) + "," + without_proof;
    std::string salted = sha512_ ? pbkdf2<Sha512>(password_, *salt, *iterations) : pbkdf2<Sha256>(password_, *salt, *iterations);
    wipe(password_);
    std::string client_key = sha512_ ? hmac<Sha512>(salted, "Client Key") : hmac<Sha256>(salted, "Client Key");
    std::string stored_key = sha512_ ? hash<Sha512>(client_key) : hash<Sha256>(client_key);
    std::string signature = sha512_ ? hmac<Sha512>(stored_key, auth_message) : hmac<Sha256>(stored_key, auth_message);
    std::string server_key = sha512_ ? hmac<Sha512>(salted, "Server Key") : hmac<Sha256>(salted, "Server Key");
    server_signature_ = sha512_ ? hmac<Sha512>(server_key, auth_message) : hmac<Sha256>(server_key, auth_message);
    for (size_t i = 0; i < client_key.size(); ++i) client_key[i] ^= signature[i];
    std::string result = without_proof + ",p=" + base64_encode(client_key);
    wipe(salted); wipe(client_key); wipe(stored_key); wipe(signature); wipe(server_key);
    answered_ = true;
    return result;
}

bool Scram::verify(std::string_view server_final) const {
    if (!answered_ || !server_final.starts_with("v=")) return false;
    const std::string_view value = server_final.substr(2, server_final.find(',') == server_final.npos ? server_final.npos
                                                                                                  : server_final.find(',') - 2);
    const auto signature = base64_decode(value);
    return signature && same_secret(*signature, server_signature_);
}

void ServerSyntax::apply_isupport(const std::vector<std::string>& tokens) {
    for (const auto& token : tokens) {
        const auto eq = token.find('=');
        const std::string key = token.substr(0, eq);
        const std::string value = eq == std::string::npos ? std::string{} : token.substr(eq + 1);
        if (key == "PREFIX") {
            if (value.empty()) { prefix_modes_.clear(); prefix_symbols_.clear(); continue; }
            const auto close = value.find(')');
            if (value.front() != '(' || close == std::string::npos) continue;
            const std::string modes = value.substr(1, close - 1), symbols = value.substr(close + 1);
            if (modes.size() != symbols.size() || modes.size() > 16) continue;
            prefix_modes_ = modes;
            prefix_symbols_ = symbols;
        } else if (key == "CHANMODES") {
            std::vector<std::string> groups(1);
            for (const char c : value) {
                if (c == ',') groups.emplace_back(); else groups.back() += c;
            }
            if (groups.size() < 3) continue;
            always_ = groups[0] + groups[1];
            on_set_ = groups[2];
        } else if (key == "MODES") {
            if (value.empty()) { modes_ = 0; continue; }
            std::size_t n = 0;
            if (value.size() > 3 || !std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); }))
                continue;
            for (const char c : value) n = n * 10 + std::size_t(c - '0');
            if (n >= 1) modes_ = n;
        } else if (key == "-MODES") {
            modes_ = 0;
        } else if (key == "CHANTYPES") {
            if (value.size() <= 8) chantypes_ = value;
        } else if (key == "-CHANTYPES") {
            chantypes_ = "#&";
        } else if (key == "STATUSMSG") {
            if (value.size() <= 16) statusmsg_ = value;
        } else if (key == "-STATUSMSG") {
            statusmsg_.clear();
        }
    }
}

std::string_view ServerSyntax::status_target(std::string_view target, std::string* status) const {
    // A real channel name may begin with one of the symbols (IRCX %#room).
    if (is_channel(target)) return target;
    std::size_t at = 0;
    while (at < target.size() && statusmsg_.find(target[at]) != std::string::npos) ++at;
    if (at == 0 || !is_channel(target.substr(at))) return target;
    if (status) status->assign(target.substr(0, at));
    return target.substr(at);
}

bool ServerSyntax::is_prefix_mode(char mode) const {
    return mode && prefix_modes_.find(mode) != std::string::npos;
}

namespace {
// Member symbols in use across IRC servers. None may begin a nickname, so a
// symbol the server's 005 leaves out is still a status, not part of the name.
constexpr std::string_view known_prefix_symbols = "*!.~&@%+";
constexpr std::string_view known_prefix_modes = "YQqqaohv";
} // namespace

std::string ServerSyntax::strip_prefixes(std::string_view& nick) const {
    std::string modes;
    while (nick.size() > 1) {
        if (const auto at = prefix_symbols_.find(nick.front()); at != std::string::npos) {
            modes += prefix_modes_[at];
        } else if (const auto known = known_prefix_symbols.find(nick.front()); known != std::string_view::npos) {
            modes += known_prefix_modes[known];
        } else {
            break;
        }
        nick.remove_prefix(1);
    }
    return modes;
}

int ServerSyntax::rank(char mode) const {
    switch (mode) {
    case 'Y': case 'Q': case 'q': case 'y': return 3;
    case 'a': case 'o': case 'h': return 2;
    case 'v': return 1;
    default: break;
    }
    // An unfamiliar status letter ranks by its place in the server's order.
    const auto at = prefix_modes_.find(mode);
    if (!mode || at == std::string::npos) return 0;
    const auto op = prefix_modes_.find('o');
    return op == std::string::npos || at < op ? 2 : 1;
}

bool ServerSyntax::takes_argument(char mode, bool add) const {
    if (is_prefix_mode(mode) || always_.find(mode) != std::string::npos) return true;
    return add && on_set_.find(mode) != std::string::npos;
}

std::vector<ModeChange> ServerSyntax::parse(std::string_view flags, const std::vector<std::string>& arguments) const {
    std::vector<ModeChange> changes;
    bool add = true;
    std::size_t next = 0;
    for (const char c : flags) {
        if (c == '+' || c == '-') { add = c == '+'; continue; }
        if (changes.size() >= 64) break;
        ModeChange change{add, c, {}};
        if (takes_argument(c, add)) {
            if (next >= arguments.size()) {
                // A list query such as "MODE #room b" has no argument.
                if (is_prefix_mode(c)) continue;
            } else {
                change.argument = arguments[next++];
            }
        }
        changes.push_back(std::move(change));
    }
    return changes;
}

std::vector<std::string> ServerSyntax::format(std::string_view target, const std::vector<ModeChange>& changes) const {
    std::vector<std::string> lines;
    std::string flags, args;
    char sign = 0;
    std::size_t count = 0;
    const auto flush = [&] {
        if (count) lines.push_back("MODE " + std::string(target) + " " + flags + args);
        flags.clear();
        args.clear();
        sign = 0;
        count = 0;
    };
    for (const auto& change : changes) {
        if (!change.mode || change.mode == '+' || change.mode == '-' || change.mode == ' ') continue;
        const bool needs = takes_argument(change.mode, change.add);
        if (needs && (change.argument.empty() || change.argument.front() == ':' ||
                      change.argument.find_first_of(std::string_view(" \r\n\0", 4)) != std::string::npos)) continue;
        const std::string piece = needs ? " " + change.argument : std::string{};
        const char wanted = change.add ? '+' : '-';
        const std::size_t extra = (sign == wanted ? 1 : 2) + piece.size();
        if ((modes_ && count == modes_) || 6 + target.size() + flags.size() + args.size() + extra > 510) flush();
        if (sign != wanted) { flags += wanted; sign = wanted; }
        flags += change.mode;
        args += piece;
        ++count;
    }
    flush();
    return lines;
}

} // namespace ircv3
