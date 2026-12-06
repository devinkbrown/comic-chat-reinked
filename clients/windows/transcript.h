// transcript.h: draws the text-mode conversation into a rich edit control.
//
// All text is UTF-8. Bytes that are not valid UTF-8 (text typed in the
// Windows code page) are converted from the code page, so both kinds show
// properly.
//
// Each message is one paragraph laid out in columns: the time, the sender
// (right-aligned, with their member-status symbol) and the text, which wraps
// under itself. Consecutive messages from one sender are grouped, names get a
// steady colour of their own (also where they appear inside messages), lines
// that mention you are tinted, `code` spans use a fixed font, "> " lines are
// quotes, joins and parts are quiet one-line events (a burst of joins shares
// one line), each new day gets a divider, room history keeps its original
// times, a "typing" line sits at the bottom while someone types, and when the
// window is in the background a marker shows where the unread messages
// start. All colours come from ui::ToneColor.
#pragma once

#include <windows.h>
#include <richedit.h>
#include <string>
#include "uitheme.h"

class CTranscript {
public:
    enum class Kind { Say, Think, Whisper, Room, Plain };
    struct Line {
        Kind kind = Kind::Say;
        bool action = false;            // text starts with the sender's name
        const char* nick = nullptr;     // null: no sender
        char rank = 0;                  // member-status symbol such as '@', or 0
        bool self = false;
        const char* me = nullptr;       // our own name, to spot mentions
        const char* to = nullptr;       // whisper addressees or the other room
        const char* text = "";
        const DWORD* format = nullptr;  // runs from SzControlLess: offset << 16 | flags
        int formats = 0;
        bool highlight = false;         // one of the user's highlight rules matched
        LONGLONG time = 0;              // when it was said, ms since 1970 UTC; 0 now
        bool history = false;           // replayed from the server's room history
        const char* replyNick = nullptr;  // the sender of the message this answers
        const char* replyText = nullptr;  // and its start
    };
    enum class EventKind { Join, Part, Nick, Info, Joined, Topic, React };

    // Asks whether a word in a message is the name of someone in the room.
    using MemberTest = bool (*)(void* context, const char* name);

    void Attach(HWND edit, long maxChars);
    // The face and size to use; null for the Windows message font at 10 point.
    void SetBaseFont(const CHARFORMAT* format);
    void SetMemberTest(MemberTest test, void* context) { m_isMember = test; m_memberContext = context; }
    void Clear();

    void Message(const Line& line);
    // nick: who; detail: the new name for EventKind::Nick, the text for Info,
    // Joined and Topic.
    void Event(EventKind kind, const char* nick, char rank, const char* detail,
               const DWORD* format = nullptr, int formats = 0, LONGLONG time = 0);
    // A server line in the status window. gapBefore starts a new block.
    void Status(const char* text, int length, const DWORD* format, int formats,
                ui::Tone tone, bool gapBefore);
    // A centred label such as "Earlier messages".
    void Divider(const char* label, ui::Tone tone);
    // Who is typing right now, shown at the bottom; empty to clear.
    void Typing(const std::string& who);

    struct Style {
        COLORREF color = CLR_INVALID;   // CLR_INVALID: the text colour
        COLORREF back = CLR_INVALID;    // CLR_INVALID: no background
        bool bold = false, italic = false, underline = false, link = false;
        bool fixed = false, compact = false;
    };

private:
    enum class Para { Message, Event, Status, Divider };
    struct Columns { long time = 0, nick = 0, text = 0; };

    // One edit: keeps the reader's place and selection, trims old text and
    // repaints once at the end.
    class Edit;
    friend class Edit;

    long Length() const;
    void Trim(long incoming);
    void BeginParagraph(Para para, bool gapBefore);
    void Put(const std::string& utf8, const Style& style);
    void PutRun(const std::string& utf8, const Style& style, const char* face);
    void PutText(const char* text, int length, const DWORD* format, int formats,
                 const Style& base, bool rich);
    void PutTime(LONGLONG time);
    void DayDivider(LONGLONG time);
    void UnreadMarker();
    void Shift(long from, long by);
    void HideTyping();
    void ShowTyping();
    Columns Layout();
    bool InBackground() const;

    HWND m_hwnd = nullptr;
    long m_max = 256000;
    std::string m_face;
    LONG m_size = 200;                  // twips
    BYTE m_charset = DEFAULT_CHARSET;
    BYTE m_pitch = DEFAULT_PITCH;
    Columns m_columns;
    bool m_columnsFor = false;          // timestamps setting m_columns was made for
    bool m_haveColumns = false;
    MemberTest m_isMember = nullptr;
    std::string m_me;                   // our own name, coloured as ours
    void* m_memberContext = nullptr;

    // Grouping and merging look at what the last paragraph was.
    std::string m_lastNick;
    Kind m_lastKind = Kind::Plain;
    LONGLONG m_lastTime = 0;
    long m_lastEnd = -1;                // length after the last message, -1 none
    EventKind m_eventKind = EventKind::Info;
    long m_eventEnd = -1;               // length after the last event row
    long m_eventNamesEnd = -1;          // where the next merged name goes
    int m_eventNames = 0;
    LONGLONG m_eventTime = 0;
    int m_day = 0;                      // yyyymmdd of the last paragraph
    long m_markerStart = -1, m_markerEnd = -1;
    bool m_sawForeground = true;
    std::string m_typing;               // who is typing, as shown
    long m_typingStart = -1;            // where the typing row starts, -1 none
    PARAFORMAT2 m_underTyping = {};     // the layout of the row above it
    int m_editDepth = 0;
};
