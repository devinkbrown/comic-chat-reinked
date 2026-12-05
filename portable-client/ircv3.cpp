#include "ircv3.h"

#include <algorithm>
#include <charconv>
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
    std::string result;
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
    for (char byte : bytes) {
        if (byte == '\0' || (byte == '\n' && (pending_.empty() || pending_.back() != '\r')) ||
            (!pending_.empty() && pending_.back() == '\r' && byte != '\n')) {
            failed_ = true;
            pending_.clear();
            return false;
        }
        pending_ += byte;
        if (pending_.size() > (pending_.front() == '@' ? max_tagged_line : max_legacy_line)) {
            failed_ = true;
            pending_.clear();
            return false;
        }
        if (byte == '\n') {
            lines.push_back(std::move(pending_));
            pending_.clear();
        }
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
        while (!tags.empty()) {
            auto separator = tags.find(';');
            auto item = tags.substr(0, separator);
            auto equals = item.find('=');
            auto key = item.substr(0, equals);
            if (key.empty()) return std::nullopt;
            std::optional<std::string> value;
            if (equals != std::string_view::npos) value = unescape(item.substr(equals + 1));
            result.tags[std::string(key)] = std::move(value);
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
    if (!mechanism.empty() && mechanism != "PLAIN" && mechanism != "SESSION-TOKEN" &&
        mechanism != "EXTERNAL")
        throw std::invalid_argument("unsupported SASL mechanism");
    if (!mechanism.empty()) implemented.insert("sasl");
    constexpr std::string_view allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-./";
    for (const auto& name : implemented) {
        if (name.empty() || name.front() == '-' || name.size() > 510 - request_prefix.size() ||
            name.find_first_not_of(allowed) != name.npos)
            throw std::invalid_argument("invalid IRC capability name");
    }
    *this = Capabilities{};
    implemented_ = std::move(implemented);
    mechanism_ = std::move(mechanism);
    if (!mechanism_.empty()) auth_ = Auth::negotiating;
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
    if (auth_ == Auth::authenticated && message.command == "901") return failed();
    if (auth_ != Auth::off && auth_ != Auth::authenticated) {
        if (message.command == "001" || message.command == "902" || message.command == "904" ||
            message.command == "905" || message.command == "906" || message.command == "907" ||
            (message.command == "421" && message.parameters.size() > 1 &&
             (command_is(message.parameters[1], "CAP") || command_is(message.parameters[1], "AUTHENTICATE"))))
            return failed();
        if (command_is(message.command, "AUTHENTICATE")) {
            if (auth_ != Auth::challenge || message.parameters.size() != 1 || message.parameters[0] != "+")
                return failed();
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
        if (name.empty() || (active && name != "cap-notify" && !deferredGroup && !implemented_.contains(name))) return;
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
    if (auth_ != Auth::off && auth_ != Auth::authenticated) {
        const auto sasl = offered_.find("sasl");
        if (sasl == offered_.end() || declined_.contains("sasl")) return failed();
        if (!sasl->second.empty() &&
            ("," + sasl->second + ",").find("," + mechanism_ + ",") == std::string::npos) return failed();
        if (auth_ == Auth::negotiating && enabled("sasl")) {
            auth_ = Auth::challenge;
            lines.emplace_back("AUTHENTICATE " + mechanism_);
        }
    }
    if (action == "LS" || action == "NEW") {
        if (phase_ == Phase::listing) phase_ = Phase::requesting;
        lines = requests();
    }
    if (phase_ == Phase::requesting && pending_.empty() && (auth_ == Auth::off || auth_ == Auth::authenticated)) {
        lines.emplace_back("CAP END");
        phase_ = Phase::finished;
    }
    return lines;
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
    registered_ = false;
    members_.clear();
}

std::string Session::fold(std::string_view name) const {
    std::string result(name);
    for (char& c : result) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        else if (casemapping_ != "ascii") {
            if (c == '[') c = '{';
            else if (c == ']') c = '}';
            else if (c == '\\') c = '|';
            else if (c == '^' && casemapping_ == "rfc1459") c = '~';
        }
    }
    return result;
}

bool Session::same(std::string_view a, std::string_view b) const {
    return a.size() == b.size() && fold(a) == fold(b);
}

bool Session::add(std::string_view nick) {
    if (!valid_nick(nick) || (members_.size() >= max_members && !member(nick))) return false;
    members_.insert_or_assign(fold(nick), std::string(nick));
    return true;
}

std::vector<std::string> Session::members() const {
    std::vector<std::string> result;
    result.reserve(members_.size());
    for (const auto& [key, shown] : members_) result.push_back(shown);
    return result;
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
        for (std::size_t i = 1; i + 1 < p.size(); ++i) {
            const std::string_view option = p[i];
            if (!option.starts_with("CASEMAPPING=")) continue;
            const auto value = option.substr(12);
            if (value != "ascii" && value != "rfc1459" && value != "strict-rfc1459") continue;
            casemapping_ = std::string(value);
            std::map<std::string, std::string, std::less<>> refolded;
            for (auto& [key, shown] : members_) refolded.insert_or_assign(fold(shown), std::move(shown));
            members_ = std::move(refolded);
        }
        return change;
    }
    const std::string who(nick_of(message.prefix));
    if (command == "JOIN" && !p.empty()) {
        const auto& room = p[0];
        if (room.empty() || (room[0] != '#' && room[0] != '&')) return change;
        change.who = who;
        if (same(who, nick_)) {
            change.kind = Kind::joined;
            change.self = true;
            change.changed = !joined() || !same(room, channel_);
            channel_ = room;
            if (change.changed) members_.clear();
            add(nick_);
        } else if (joined() && same(room, channel_) && add(who)) {
            change.kind = Kind::member_joined;
            change.changed = true;
        }
        return change;
    }
    if (command == "353" && joined() && p.size() >= 4 && same(p[2], channel_)) {
        change.kind = Kind::members;
        std::string_view list = p[3];
        while (!list.empty()) {
            const auto space = list.find(' ');
            auto entry = list.substr(0, space);
            list = space == std::string_view::npos ? std::string_view{} : list.substr(space + 1);
            while (!entry.empty() && std::string_view("~&@%+").find(entry.front()) != std::string_view::npos)
                entry.remove_prefix(1);
            entry = nick_of(entry);
            if (add(entry)) change.members.emplace_back(entry);
        }
        return change;
    }
    if ((command == "PART" || command == "KICK") && joined() && !p.empty() && same(p[0], channel_)) {
        if (command == "KICK" && p.size() < 2) return change;
        change.who = command == "KICK" ? p[1] : who;
        change.self = same(change.who, nick_);
        if (change.self) {
            change.kind = Kind::left;
            change.changed = true;
            channel_.clear();
            members_.clear();
        } else {
            change.kind = Kind::member_left;
            change.changed = members_.erase(fold(change.who)) != 0;
        }
        return change;
    }
    if (command == "NICK" && !p.empty() && valid_nick(p[0])) {
        change.kind = Kind::renamed;
        change.who = who;
        change.name = p[0];
        change.self = same(who, nick_);
        if (change.self) nick_ = p[0];
        const auto existing = members_.find(fold(who));
        if (existing != members_.end()) {
            members_.erase(existing);
            members_.insert_or_assign(fold(p[0]), p[0]);
            change.changed = true;
        }
        return change;
    }
    if (command == "QUIT" && !who.empty()) {
        change.kind = Kind::quit;
        change.who = who;
        change.self = same(who, nick_);
        change.changed = members_.erase(fold(who)) != 0;
        return change;
    }
    return change;
}

} // namespace ircv3
