// ircmodern.cpp: the IRCv3 parts of the classic socket that every connection
// uses, signed in or not.
//
//  * Guests ask for the capabilities the text view can use (server times,
//    tags, batches, room history, every member status).
//  * After joining a room the client asks for its recent history and shows it
//    with the original times, then a short summary of the room and its topic.
//  * Typing notifications show as a line at the bottom of the text view.
#include "stdafx.h"
#include "../portable-client/ircv3.h"

#include "chatprot.h"
#include "chat.h"
#include "chatdoc.h"
#include "ircsock.h"
#include "textview.h"

#include <algorithm>
#include <cstdio>

const char *GetMyNickName();

namespace {

LONGLONG g_lineTime = 0;
bool g_lineHistory = false;

// The capabilities the client can use, guest or signed in.
// chghost: a cloak or vhost change arrives as CHGHOST, not as a fake QUIT
// and JOIN (UnrealIRCd, Solanum and InspIRCd all offer it).
const char* const kWanted[] = { "server-time", "message-tags", "batch", "draft/chathistory", "multi-prefix",
                                "draft/react", "draft/reply", "chghost" };

bool IsRoom(const std::string& target) { return !target.empty() && (target[0] == '#' || target[0] == '&'); }

// What was said, by message id, so replies and reactions can quote it.
struct Said { std::string nick, text; };
std::map<std::string, Said>& SaidById()
{
    static std::map<std::string, Said> said;
    return said;
}
std::vector<std::string>& SaidOrder()
{
    static std::vector<std::string> order;
    return order;
}

void RememberSaid(const std::string& msgid, const std::string& nick, std::string text)
{
    if (msgid.empty() || SaidById().count(msgid)) return;
    if (!_strnicmp(text.c_str(), "\x01" "ACTION ", 8)) {
        text = nick + text.substr(7);
        if (!text.empty() && text.back() == '\x01') text.pop_back();
    }
    SaidById()[msgid] = { nick, text };
    SaidOrder().push_back(msgid);
    if (SaidOrder().size() > 2000) {
        for (size_t i = 0; i < 500; ++i) SaidById().erase(SaidOrder()[i]);
        SaidOrder().erase(SaidOrder().begin(), SaidOrder().begin() + 500);
    }
}

// The start of a message, plain, cut at a character boundary.
std::string Snippet(const std::string& text)
{
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 3) {   // colour code and its numbers
            for (int digits = 0; digits < 2 && i + 1 < text.size() && isdigit(static_cast<unsigned char>(text[i + 1])); ++digits) ++i;
            if (i + 2 < text.size() && text[i + 1] == ',' && isdigit(static_cast<unsigned char>(text[i + 2]))) {
                ++i;
                for (int digits = 0; digits < 2 && i + 1 < text.size() && isdigit(static_cast<unsigned char>(text[i + 1])); ++digits) ++i;
            }
            continue;
        }
        if (c < 32) continue;
        plain += text[i];
    }
    if (plain.size() <= 64) return plain;
    size_t cut = 60;
    while (cut > 0 && (static_cast<unsigned char>(plain[cut]) & 0xC0) == 0x80) --cut;
    return plain.substr(0, cut) + "\xE2\x80\xA6";
}

std::string EscapeTag(const std::string& value)
{
    std::string out;
    for (char c : value) {
        switch (c) {
        case ';': out += "\\:"; break;
        case ' ': out += "\\s"; break;
        case '\\': out += "\\\\"; break;
        case '\r': out += "\\r"; break;
        case '\n': out += "\\n"; break;
        default: out += c;
        }
    }
    return out;
}

// The reply context of the line being handled, for the text view.
std::string g_replyNick, g_replyText;

std::string Lower(std::string text)
{
    for (char& c : text) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string NickOf(const std::string& prefix) { return prefix.substr(0, prefix.find('!')); }

const std::string* Tag(const ircv3::Message& message, const char* name)
{
    const auto it = message.tags.find(name);
    return it != message.tags.end() && it->second ? &*it->second : nullptr;
}

// "2026-12-05T01:23:45.678Z" as ms since 1970 UTC; 0 when it does not parse.
LONGLONG ParseServerTime(const std::string& text)
{
    SYSTEMTIME t = {};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0, ms = 0;
    const int fields = sscanf_s(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d.%3d", &year, &month, &day, &hour, &minute,
                                &second, &ms);
    if (fields < 6) return 0;
    t.wYear = static_cast<WORD>(year); t.wMonth = static_cast<WORD>(month); t.wDay = static_cast<WORD>(day);
    t.wHour = static_cast<WORD>(hour); t.wMinute = static_cast<WORD>(minute); t.wSecond = static_cast<WORD>(second);
    t.wMilliseconds = static_cast<WORD>(fields == 7 ? ms : 0);
    FILETIME ft;
    if (!SystemTimeToFileTime(&t, &ft)) return 0;
    const ULONGLONG ticks = (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return static_cast<LONGLONG>((ticks - 116444736000000000ULL) / 10000);
}

// The text view of a room, when it shows text rather than comics.
CTextView* RoomTextView(const char* channel)
{
    CChatDoc* doc = channel ? LookupDoc(channel) : nullptr;
    return doc && !doc->m_bComicView && doc->m_view ? static_cast<CTextView*>(doc->m_view) : nullptr;
}

// Who is typing where: room (lower case) -> nick -> when it lapses.
// Function statics: the socket can be reset before this file's globals exist.
std::map<std::string, std::map<std::string, ULONGLONG>>& Typers()
{
    static std::map<std::string, std::map<std::string, ULONGLONG>> typers;
    return typers;
}
std::map<std::string, std::string>& RoomNames()   // lower case -> as the server spells it
{
    static std::map<std::string, std::string> names;
    return names;
}
#define g_typing Typers()
#define g_roomNames RoomNames()
UINT_PTR g_typingTimer = 0;

void ShowTyping(const std::string& key)
{
    const auto room = g_roomNames.find(key);
    CTextView* view = room == g_roomNames.end() ? nullptr : RoomTextView(room->second.c_str());
    if (!view) return;
    std::vector<std::string> who;
    const auto typing = g_typing.find(key);
    if (typing != g_typing.end())
        for (const auto& [nick, until] : typing->second) who.push_back(nick);
    std::string text;
    if (who.size() == 1)
        text = who[0] + " is typing" "\xE2\x80\xA6";
    else if (who.size() == 2)
        text = who[0] + " and " + who[1] + " are typing" "\xE2\x80\xA6";
    else if (who.size() > 2)
        text = "Several people are typing" "\xE2\x80\xA6";
    view->m_transcript.Typing(text);
}

void CALLBACK TypingTick(HWND, UINT, UINT_PTR, DWORD);

void SetTyping(const std::string& room, const std::string& nick, ULONGLONG until)
{
    const std::string key = Lower(room);
    g_roomNames[key] = room;
    auto& typers = g_typing[key];
    const bool had = typers.count(nick) != 0;
    if (until)
        typers[nick] = until;
    else
        typers.erase(nick);
    if (typers.empty()) g_typing.erase(key);
    if (had != (until != 0)) ShowTyping(key);
    if (!g_typing.empty() && !g_typingTimer) g_typingTimer = SetTimer(nullptr, 0, 1000, TypingTick);
}

void CALLBACK TypingTick(HWND, UINT, UINT_PTR, DWORD)
{
    const ULONGLONG now = GetTickCount64();
    std::vector<std::string> changed;
    for (auto room = g_typing.begin(); room != g_typing.end();) {
        bool any = false;
        for (auto it = room->second.begin(); it != room->second.end();) {
            if (it->second <= now) { it = room->second.erase(it); any = true; }
            else ++it;
        }
        if (any) changed.push_back(room->first);
        room = room->second.empty() ? g_typing.erase(room) : std::next(room);
    }
    for (const auto& key : changed) ShowTyping(key);
    if (g_typing.empty() && g_typingTimer) {
        KillTimer(nullptr, g_typingTimer);
        g_typingTimer = 0;
    }
}

} // namespace

// Our own typing: the room we told, and when.
std::string g_myTypingRoom;
ULONGLONG g_myTypingSent = 0;

LONGLONG CurrentLineTime() { return g_lineTime; }
const char* CurrentLineReplyNick() { return g_replyNick.empty() ? nullptr : g_replyNick.c_str(); }
const char* CurrentLineReplyText() { return g_replyText.c_str(); }

// A message to the room ends our typing there without a "done".
void NoteSentLine(const char* line)
{
    if (g_myTypingRoom.empty() || !line) return;
    const char* at = line;
    if (*at == '@') { at = strchr(at, ' '); if (!at) return; ++at; }
    if (_strnicmp(at, "PRIVMSG ", 8) && _strnicmp(at, "NOTICE ", 7)) return;
    at = strchr(at, ' ');
    if (!at) return;
    ++at;
    const size_t n = g_myTypingRoom.size();
    if (!_strnicmp(at, g_myTypingRoom.c_str(), n) && at[n] == ' ') g_myTypingRoom.clear();
}
void EndCurrentLine() { g_lineTime = 0; g_lineHistory = false; g_replyNick.clear(); g_replyText.clear(); }
bool CurrentLineHistory() { return g_lineHistory; }

void CIrcSocket::ResetModern()
{
    m_guestCaps.clear();
    m_guestCapsOn.clear();
    m_guestCapPending = false;
    m_historyBatches.clear();
    m_historyWanted.clear();
    m_heldHistory.clear();
    g_myTypingRoom.clear();
    for (auto& [key, typers] : g_typing) typers.clear();
    for (const auto& [key, name] : g_roomNames) ShowTyping(key);
    g_typing.clear();
}

bool CIrcSocket::HasCap(const char* name) const
{
    if (CChatServer::UsesSasl(m_nAuthenticationType)) return m_capabilities->enabled(name);
    return m_guestCapsOn.count(name) != 0;
}

// Returns true when the line was handled here and the classic code should
// not see it.
bool CIrcSocket::HandleModernTraffic(const ircv3::Message& message, bool usesAccount)
{
    const auto& p = message.parameters;
    const auto is = [&](const char* name) { return !_stricmp(message.command.c_str(), name); };

    if (!m_replayingHistory) {
        const std::string* time = Tag(message, "time");
        g_lineTime = time ? ParseServerTime(*time) : 0;
        g_lineHistory = false;
    }

    // Guests: ask for what the client can use, then end the negotiation.
    if (!usesAccount && is("CAP") && p.size() >= 3) {
        const std::string sub = p[1];
        if (!_stricmp(sub.c_str(), "LS")) {
            const std::string& list = p.back();
            for (size_t at = 0; at < list.size();) {
                size_t end = list.find(' ', at);
                if (end == std::string::npos) end = list.size();
                const std::string cap = list.substr(at, end - at);
                if (!cap.empty()) m_guestCaps.insert(cap.substr(0, cap.find('=')));
                at = end + 1;
            }
            const bool final = !(p.size() >= 4 && p[2] == "*");
            if (final && !m_bRegistered && !m_guestCapPending) {
                std::string request;
                for (const char* cap : kWanted)
                    if (m_guestCaps.count(cap)) request += (request.empty() ? "" : " ") + std::string(cap);
                if (!request.empty()) {
                    m_guestCapPending = true;
                    CClassicIrcTransport::QueueLine(("CAP REQ :" + request + "\r\n").c_str());
                }
            }
        } else if (!_stricmp(sub.c_str(), "ACK") || !_stricmp(sub.c_str(), "NAK")) {
            if (!_stricmp(sub.c_str(), "ACK")) {
                const std::string& list = p.back();
                for (size_t at = 0; at < list.size();) {
                    size_t end = list.find(' ', at);
                    if (end == std::string::npos) end = list.size();
                    std::string cap = list.substr(at, end - at);
                    if (!cap.empty() && cap[0] == '-')
                        m_guestCapsOn.erase(cap.substr(1));
                    else if (!cap.empty())
                        m_guestCapsOn.insert(cap);
                    at = end + 1;
                }
            }
            if (m_guestCapPending) {
                m_guestCapPending = false;
                CClassicIrcTransport::QueueLine("CAP END\r\n");
            }
        }
        return false;   // the room policies follow the negotiation too
    }

    // A changed user@host means nothing to the classic member list.
    if (is("CHGHOST")) return true;

    // Batches: room history is collected and shown when it is complete;
    // the markers of other batches mean nothing to the classic code.
    if (is("BATCH") && !p.empty() && p[0].size() > 1) {
        const std::string id = p[0].substr(1);
        if (p[0][0] == '+') {
            if (p.size() >= 3 && !_stricmp(p[1].c_str(), "chathistory") && m_historyBatches.size() < 16)
                m_historyBatches[id].room = p[2];
        } else if (p[0][0] == '-') {
            const auto it = m_historyBatches.find(id);
            if (it != m_historyBatches.end()) {
                HistoryBatch batch = std::move(it->second);
                m_historyBatches.erase(it);
                // Onyx rooms show text only once the server confirms the
                // room is not end-to-end encrypted; wait for that read.
                if (m_roomPolicies->active() && !m_roomPolicies->allows(batch.room) && m_heldHistory.size() < 16)
                    m_heldHistory.emplace_back(GetTickCount64() + 8000, std::move(batch));
                else
                    ReplayHistory(batch);
            }
        }
        return true;
    }
    if (const std::string* batch = Tag(message, "batch")) {
        const auto it = m_historyBatches.find(*batch);
        if (it != m_historyBatches.end()) {
            // Only what people said and how they reacted: joins, parts and
            // typing are not history.
            const std::string* react = Tag(message, "+draft/react");
            const bool said = (is("PRIVMSG") || is("NOTICE")) && p.size() == 2 && IsRoom(p[0]) &&
                              (p[1].empty() || p[1][0] != '\x01' || !_strnicmp(p[1].c_str(), "\x01" "ACTION ", 8));
            const bool reacted = is("TAGMSG") && react && !p.empty() && IsRoom(p[0]);
            if ((said || reacted) && it->second.lines.size() < 500) {
                const std::string* time = Tag(message, "time");
                std::string tags;
                for (const char* name : { "msgid", "+draft/reply", "+draft/react" })
                    if (const std::string* value = Tag(message, name))
                        tags += (tags.empty() ? "@" : ";") + std::string(name) + "=" + EscapeTag(*value);
                std::string line = (tags.empty() ? "" : tags + " ") + ":" + message.prefix + " " + message.command + " " + p[0];
                if (said) line += " :" + p[1];
                it->second.lines.push_back({ time ? ParseServerTime(*time) : 0, line });
            }
            return true;
        }
    }

    if (is("FAIL") && !p.empty() && !_stricmp(p[0].c_str(), "CHATHISTORY")) {
        const auto wanted = m_historyWanted;
        m_historyWanted.clear();
        for (const auto& room : wanted) ShowJoinSummary(room.c_str());
        return true;
    }

    // Reactions: a quiet line naming the message reacted to.
    if (is("TAGMSG") && p.size() >= 1 && IsRoom(p[0]) && !message.prefix.empty()) {
        if (const std::string* react = Tag(message, "+draft/react")) {
            CTextView* view = RoomTextView(p[0].c_str());
            const std::string* to = Tag(message, "+draft/reply");
            if (view && !react->empty() && react->size() <= 64) {
                std::string detail = *react;
                const auto said = to ? SaidById().find(*to) : SaidById().end();
                if (said != SaidById().end())
                    detail += " to " + said->second.nick + ": " + Snippet(said->second.text);
                view->m_transcript.Event(CTranscript::EventKind::React, NickOf(message.prefix).c_str(), 0,
                                         detail.c_str(), nullptr, 0, g_lineTime);
            }
            return true;
        }
    }
    if ((is("PRIVMSG") || is("NOTICE")) && p.size() == 2 && IsRoom(p[0]) && !message.prefix.empty()) {
        if (const std::string* msgid = Tag(message, "msgid"))
            RememberSaid(*msgid, NickOf(message.prefix), p[1]);
        g_replyNick.clear();
        g_replyText.clear();
        if (const std::string* to = Tag(message, "+draft/reply")) {
            const auto said = SaidById().find(*to);
            if (said != SaidById().end()) {
                g_replyNick = said->second.nick;
                g_replyText = Snippet(said->second.text);
            }
        }
    }
    // Typing: a line at the bottom of the room's text view.
    if (is("TAGMSG")) {
        if (p.size() >= 1 && IsRoom(p[0]) && !message.prefix.empty()) {
            const std::string* typing = Tag(message, "+typing");
            if (!typing) typing = Tag(message, "+draft/typing");
            const std::string nick = NickOf(message.prefix);
            if (typing && _stricmp(nick.c_str(), GetMyNickName())) {
                const ULONGLONG now = GetTickCount64();
                if (*typing == "active")
                    SetTyping(p[0], nick, now + 6000);
                else
                    SetTyping(p[0], nick, 0);
            }
        }
        return true;
    }
    // Whoever leaves has stopped typing.
    if ((is("PART") || is("QUIT")) && !message.prefix.empty()) {
        const std::string nick = NickOf(message.prefix);
        std::vector<std::string> rooms;
        for (const auto& [key, typers] : g_typing)
            if (typers.count(nick) && (is("QUIT") || (!p.empty() && Lower(p[0]) == key))) rooms.push_back(key);
        for (const auto& key : rooms) SetTyping(g_roomNames[key], nick, 0);
    }
    // Whoever speaks has stopped typing.
    if ((is("PRIVMSG") || is("NOTICE")) && p.size() == 2 && IsRoom(p[0]) && !message.prefix.empty()) {
        const auto room = g_typing.find(Lower(p[0]));
        if (room != g_typing.end() && room->second.count(NickOf(message.prefix)))
            SetTyping(p[0], NickOf(message.prefix), 0);
    }
    return false;
}

// Shows a room's history, oldest first, with the original times and without
// acting on any of it.
void CIrcSocket::ReplayHistory(HistoryBatch& batch)
{
    std::stable_sort(batch.lines.begin(), batch.lines.end(),
                     [](const HistoryLine& a, const HistoryLine& b) { return a.time < b.time; });
    const bool wasReplaying = m_replayingHistory;
    m_replayingHistory = true;
    for (auto& line : batch.lines) {
        g_lineTime = line.time;
        g_lineHistory = true;
        std::vector<char> copy(line.line.begin(), line.line.end());
        copy.push_back('\0');
        ProcessMessage(copy.data());
    }
    m_replayingHistory = wasReplaying;
    g_lineTime = 0;
    g_lineHistory = false;

    const std::string key = Lower(batch.room);
    if (m_historyWanted.erase(key)) ShowJoinSummary(batch.room.c_str());
}

void CIrcSocket::ReleaseHistory()
{
    if (m_replayingHistory) return;
    const ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < m_heldHistory.size();) {
        auto& [deadline, batch] = m_heldHistory[i];
        if (m_roomPolicies->allows(batch.room) || now >= deadline) {
            HistoryBatch ready = std::move(batch);
            m_heldHistory.erase(m_heldHistory.begin() + i);
            ReplayHistory(ready);
        } else {
            ++i;
        }
    }
}

void CIrcSocket::NoteTyping(const char* channel, bool typing)
{
    if (!channel || !IsRoom(channel) || !m_bRegistered || !HasCap("message-tags") ||
        (m_roomPolicies->active() && !m_roomPolicies->allows(channel))) return;
    const ULONGLONG now = GetTickCount64();
    const bool sameRoom = !_stricmp(g_myTypingRoom.c_str(), channel);
    if (typing) {
        // Others keep showing it for six seconds: repeat it every three.
        if (sameRoom && now - g_myTypingSent < 3000) return;
        if (!g_myTypingRoom.empty() && !sameRoom)
            CClassicIrcTransport::QueueLine(("@+typing=done TAGMSG " + g_myTypingRoom + "\r\n").c_str());
        CClassicIrcTransport::QueueLine((std::string("@+typing=active TAGMSG ") + channel + "\r\n").c_str());
        g_myTypingRoom = channel;
        g_myTypingSent = now;
    } else if (sameRoom) {
        CClassicIrcTransport::QueueLine((std::string("@+typing=done TAGMSG ") + channel + "\r\n").c_str());
        g_myTypingRoom.clear();
    }
}

void CIrcSocket::RoomJoined(const char* channel)
{
    if (!channel || !*channel) return;
    if (HasCap("draft/chathistory") && HasCap("batch") && m_historyWanted.size() < 64) {
        m_historyWanted.insert(Lower(channel));
        // Servers cap the count at their CHATHISTORY limit.
        CClassicIrcTransport::QueueLine((std::string("CHATHISTORY LATEST ") + channel + " * 100\r\n").c_str());
        return;
    }
    ShowJoinSummary(channel);
}

void CIrcSocket::ShowJoinSummary(const char* channel)
{
    CChatDoc* doc = LookupDoc(channel);
    CTextView* view = RoomTextView(channel);
    if (!doc || !view) return;
    const int count = static_cast<int>(doc->m_mapNickToPtr.GetCount());
    char summary[160];
    if (count <= 1)
        sprintf_s(summary, "You joined %s" " \xC2\xB7 " "nobody else is here yet", channel);
    else
        sprintf_s(summary, "You joined %s" " \xC2\xB7 " "%d people here", channel, count);
    view->m_transcript.Event(CTranscript::EventKind::Joined, nullptr, 0, summary);
    if (!doc->m_proto->m_strTopic.IsEmpty()) {
        CDWordArray* format = doc->m_proto->m_prgdwTopicFormatting;
        view->m_transcript.Event(CTranscript::EventKind::Topic, nullptr, 0, doc->m_proto->m_strTopic,
                                 format ? format->GetData() : nullptr, format ? static_cast<int>(format->GetSize()) : 0);
    }
}
