#include "stdafx.h"
#include "transcript.h"
#include "format.h"

#include <algorithm>
#include <vector>

#ifndef ST_UNICODE
#define ST_UNICODE 8
#endif

BOOL GetTextViewTimestamps();

namespace {

constexpr ULONGLONG kGroupWindow = 5 * 60 * 1000;   // messages this close share a sender line
constexpr ULONGLONG kMergeWindow = 60 * 1000;       // joins this close share an event line
constexpr wchar_t kFixedFace[] = L"Consolas";

std::wstring Widen(const char* text, int length)
{
    if (!text || length <= 0) return std::wstring();
    const int size = MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0);
    std::wstring wide(size, L'\0');
    if (size) MultiByteToWideChar(CP_ACP, 0, text, length, &wide[0], size);
    return wide;
}

std::wstring Widen(const char* text) { return text ? Widen(text, static_cast<int>(strlen(text))) : std::wstring(); }

// A name as it fits the sender column.
std::wstring ColumnName(const char* nick)
{
    std::wstring name = Widen(nick);
    if (name.size() > 16) name = name.substr(0, 15) + L"\u2026";
    return name;
}

int Luma(COLORREF c) { return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000; }

bool NickChar(unsigned char c) { return isalnum(c) || strchr("_-[]\\`^{}|", c) != nullptr; }

// True when name appears in text as a word of its own, ignoring case.
bool Mentions(const char* text, const char* name)
{
    const size_t n = name ? strlen(name) : 0;
    if (!text || !n) return false;
    for (const char* at = text; *at; ++at) {
        if (_strnicmp(at, name, n) != 0) continue;
        const bool startOk = at == text || !NickChar(static_cast<unsigned char>(at[-1]));
        const bool endOk = !NickChar(static_cast<unsigned char>(at[n]));
        if (startOk && endOk) return true;
    }
    return false;
}

// Marks web, IRC and mail addresses in text.
void FindLinks(const std::wstring& text, std::vector<char>& link)
{
    static const wchar_t* const kStarts[] = { L"https://", L"http://", L"ftp://", L"ircs://", L"irc://", L"mailto:", L"www." };
    const size_t n = text.size();
    for (size_t i = 0; i < n; ++i) {
        if (i && iswalnum(text[i - 1])) continue;
        for (const wchar_t* start : kStarts) {
            const size_t len = wcslen(start);
            if (_wcsnicmp(text.c_str() + i, start, len) != 0) continue;
            size_t j = i + len;
            while (j < n && !iswspace(text[j]) && !wcschr(L"<>\"\v", text[j])) ++j;
            while (j > i + len && wcschr(L".,;:!?'", text[j - 1])) --j;
            if (j > i + len && text[j - 1] == L')') {
                const auto opens = std::count(text.begin() + i, text.begin() + j, L'(');
                const auto closes = std::count(text.begin() + i, text.begin() + j, L')');
                if (closes > opens) --j;
            }
            if (j > i + len) {
                std::fill(link.begin() + i, link.begin() + j, 1);
                i = j;
            }
            break;
        }
    }
}

} // namespace

// Saves where the reader is, makes the change without repainting, then puts
// the selection and scroll position back, or follows the new text when the
// reader was already at the bottom.
class CTranscript::Edit {
public:
    Edit(CTranscript& owner, long incoming) : m_owner(owner), m_hwnd(owner.m_hwnd)
    {
        SendMessage(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&m_selection));
        SendMessage(m_hwnd, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&m_scroll));
        m_follow = AtBottom();
        m_events = SendMessage(m_hwnd, EM_SETEVENTMASK, 0, 0);
        SendMessage(m_hwnd, WM_SETREDRAW, FALSE, 0);
        const long before = owner.Length();
        owner.Trim(incoming);
        m_cut = before - owner.Length();
    }

    ~Edit()
    {
        const long length = m_owner.Length();
        CHARRANGE selection = { length, length };
        if (m_selection.cpMin != m_selection.cpMax && m_selection.cpMax > m_cut) {
            selection.cpMin = max(0L, m_selection.cpMin - m_cut);
            selection.cpMax = m_selection.cpMax - m_cut;
        }
        SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        SendMessage(m_hwnd, WM_SETREDRAW, TRUE, 0);
        if (m_follow)
            SendMessage(m_hwnd, WM_VSCROLL, SB_BOTTOM, 0);
        else
            SendMessage(m_hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&m_scroll));
        InvalidateRect(m_hwnd, nullptr, TRUE);
        SendMessage(m_hwnd, EM_SETEVENTMASK, 0, m_events);
    }

private:
    bool AtBottom() const
    {
        if (!IsWindowVisible(m_hwnd)) return true;
        SCROLLINFO si = { sizeof(si), SIF_ALL };
        if (!GetScrollInfo(m_hwnd, SB_VERT, &si) || si.nMax <= static_cast<int>(si.nPage)) return true;
        return si.nPos + static_cast<int>(si.nPage) >= si.nMax - 2;
    }

    CTranscript& m_owner;
    HWND m_hwnd;
    CHARRANGE m_selection = {};
    POINT m_scroll = {};
    bool m_follow = true;
    LRESULT m_events = 0;
    long m_cut = 0;
};

void CTranscript::Attach(HWND edit, long maxChars)
{
    m_hwnd = edit;
    m_max = maxChars;
    if (!m_hwnd) return;
    SendMessage(m_hwnd, EM_SETBKGNDCOLOR, TRUE, 0);    // follow the system window colour
    HDC dc = GetDC(m_hwnd);
    const int margin = MulDiv(10, dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96, 96);
    if (dc) ReleaseDC(m_hwnd, dc);
    SendMessage(m_hwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(margin, margin));
    SendMessage(m_hwnd, EM_SETTYPOGRAPHYOPTIONS, TO_ADVANCEDTYPOGRAPHY, TO_ADVANCEDTYPOGRAPHY);
    if (m_face.empty()) SetBaseFont(nullptr);
}

void CTranscript::SetBaseFont(const CHARFORMAT* format)
{
    static const char* const kLegacy[] = { "MS Sans Serif", "MS Shell Dlg", "MS Shell Dlg 2", "System", "Tahoma" };
    bool useFace = format && (format->dwMask & CFM_FACE) && format->szFaceName[0];
    for (const char* legacy : kLegacy)
        if (useFace && !_stricmp(format->szFaceName, legacy)) useFace = false;
    if (useFace) {
        m_face = format->szFaceName;
        m_charset = format->bCharSet;
        m_pitch = format->bPitchAndFamily;
    } else {
        NONCLIENTMETRICS metrics = { sizeof(metrics) };
        SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
        m_face = metrics.lfMessageFont.lfFaceName[0] ? metrics.lfMessageFont.lfFaceName : "Segoe UI";
        m_charset = metrics.lfMessageFont.lfCharSet;
        m_pitch = metrics.lfMessageFont.lfPitchAndFamily;
    }
    m_size = format && (format->dwMask & CFM_SIZE) && format->yHeight > 0 ? format->yHeight : 200;
    m_haveColumns = false;
}

void CTranscript::Clear()
{
    if (m_hwnd) SetWindowTextA(m_hwnd, "");
    m_lastNick.clear();
    m_lastEnd = m_eventEnd = m_eventNamesEnd = m_markerStart = m_markerEnd = -1;
    m_day = 0;
    m_sawForeground = true;
}

long CTranscript::Length() const
{
    GETTEXTLENGTHEX length = { GTL_NUMCHARS | GTL_PRECISE, 1200 };
    return static_cast<long>(SendMessage(m_hwnd, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&length), 0));
}

// Keeps the buffer under its limit by cutting whole paragraphs from the top.
void CTranscript::Trim(long incoming)
{
    const long length = Length();
    if (length + incoming < m_max * 9 / 10) return;
    long cut = max(length / 4, incoming);
    CHARRANGE probe = { cut, cut + 4096 };
    SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&probe));
    std::vector<wchar_t> buffer(4098);
    GETTEXTEX get = { static_cast<DWORD>(buffer.size() * sizeof(wchar_t)), GT_SELECTION, 1200, nullptr, nullptr };
    SendMessage(m_hwnd, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&get), reinterpret_cast<LPARAM>(buffer.data()));
    const wchar_t* end = wcschr(buffer.data(), L'\r');
    if (!end) {
        Clear();
        return;
    }
    cut += static_cast<long>(end - buffer.data()) + 1;
    CHARRANGE top = { 0, cut };
    SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&top));
    SendMessage(m_hwnd, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(""));
    Shift(0, cut);
}

// Text from `from` to `from + count` went away: move what was after it.
void CTranscript::Shift(long from, long count)
{
    auto move = [from, count](long& at) {
        if (at < from) return;
        at = at >= from + count ? at - count : -1;
    };
    move(m_lastEnd);
    move(m_eventEnd);
    move(m_eventNamesEnd);
    const long marker = m_markerStart;
    move(m_markerStart);
    move(m_markerEnd);
    if (m_markerStart < 0 || m_markerEnd < 0 || marker < 0) m_markerStart = m_markerEnd = -1;
}

CTranscript::Columns CTranscript::Layout()
{
    const bool stamps = GetTextViewTimestamps() != FALSE;
    if (m_haveColumns && m_columnsFor == stamps) return m_columns;

    HDC dc = GetDC(m_hwnd);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    LOGFONTA font = {};
    font.lfHeight = -MulDiv(m_size, dpi, 1440);
    font.lfCharSet = m_charset;
    lstrcpynA(font.lfFaceName, m_face.c_str(), LF_FACESIZE);
    HFONT hfont = CreateFontIndirectA(&font);
    HGDIOBJ old = dc ? SelectObject(dc, hfont) : nullptr;

    TEXTMETRIC metrics = {};
    if (dc) GetTextMetrics(dc, &metrics);
    const int average = metrics.tmAveCharWidth > 0 ? metrics.tmAveCharWidth : 7;
    int timeWidth = 0;
    for (WORD hour : { 12, 23 }) {
        SYSTEMTIME sample = {};
        sample.wYear = 2026; sample.wMonth = 1; sample.wDay = 1;
        sample.wHour = hour; sample.wMinute = 58;
        wchar_t text[32] = {};
        GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &sample, nullptr, text, 32);
        SIZE size = {};
        if (dc) GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
        timeWidth = max(timeWidth, static_cast<int>(size.cx));
    }
    if (dc) {
        SelectObject(dc, old);
        ReleaseDC(m_hwnd, dc);
    }
    DeleteObject(hfont);

    auto twips = [dpi](int px) { return static_cast<long>(MulDiv(px, 1440, dpi)); };
    const long gap = twips(average);
    m_columns.time = stamps ? twips(timeWidth) + gap : 0;
    m_columns.nick = m_columns.time + twips(average * 13);
    m_columns.text = m_columns.nick + gap;
    m_columnsFor = stamps;
    m_haveColumns = true;
    return m_columns;
}

void CTranscript::BeginParagraph(Para para, bool gapBefore)
{
    const long length = Length();
    CHARRANGE end = { length, length };
    SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&end));
    if (length) Put(L"\r", Style());

    const Columns columns = Layout();
    PARAFORMAT2 format = {};
    format.cbSize = sizeof(format);
    format.dwMask = PFM_STARTINDENT | PFM_RIGHTINDENT | PFM_OFFSET | PFM_TABSTOPS | PFM_ALIGNMENT |
                    PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_LINESPACING;
    format.wAlignment = PFA_LEFT;
    format.bLineSpacingRule = 0;
    format.dySpaceBefore = gapBefore && length ? 100 : 0;
    switch (para) {
    case Para::Message:
    case Para::Event:
        format.cTabCount = 2;
        format.rgxTabs[0] = columns.nick | (2 << 24);   // right-aligned sender column
        format.rgxTabs[1] = columns.text;
        format.dxOffset = columns.text;
        break;
    case Para::Status:
        if (columns.time) {
            format.cTabCount = 1;
            format.rgxTabs[0] = columns.time;
            format.dxOffset = columns.time;
        }
        break;
    case Para::Divider:
        format.wAlignment = PFA_CENTER;
        format.dySpaceBefore = length ? 160 : 40;
        format.dySpaceAfter = 60;
        break;
    }
    SendMessage(m_hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&format));
}

void CTranscript::Put(const std::wstring& text, const Style& style)
{
    if (text.empty()) return;
    CHARFORMAT2 format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_CHARSET | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE |
                    CFM_STRIKEOUT | CFM_LINK | CFM_BACKCOLOR | CFM_OFFSET | CFM_PROTECTED;
    if (style.fixed) {
        WideCharToMultiByte(CP_ACP, 0, kFixedFace, -1, format.szFaceName, LF_FACESIZE, nullptr, nullptr);
        format.bCharSet = DEFAULT_CHARSET;
        format.bPitchAndFamily = FIXED_PITCH | FF_MODERN;
    } else {
        lstrcpynA(format.szFaceName, m_face.c_str(), LF_FACESIZE);
        format.bCharSet = m_charset;
        format.bPitchAndFamily = m_pitch;
    }
    format.yHeight = style.compact ? max(120L, m_size - 20) : m_size;
    format.crTextColor = style.color == CLR_INVALID ? ui::WindowText() : style.color;
    if (style.bold) format.dwEffects |= CFE_BOLD;
    if (style.italic) format.dwEffects |= CFE_ITALIC;
    if (style.underline) format.dwEffects |= CFE_UNDERLINE;
    if (style.link) format.dwEffects |= CFE_LINK;
    if (style.back == CLR_INVALID)
        format.dwEffects |= CFE_AUTOBACKCOLOR;
    else
        format.crBackColor = style.back;
    SendMessage(m_hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    SETTEXTEX set = { ST_SELECTION | ST_UNICODE, 1200 };
    SendMessage(m_hwnd, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&set), reinterpret_cast<LPARAM>(text.c_str()));
}

// Writes text with its IRC formatting (bold, colours and so on) on top of base.
void CTranscript::PutText(const char* text, int length, const DWORD* format, int formats,
                          const Style& base, bool detectLinks)
{
    if (!text || length <= 0) return;
    std::wstring wide;
    std::vector<WORD> flags;
    auto add = [&](int from, int to, WORD flag) {
        to = min(to, length);
        if (to <= from) return;
        const std::wstring part = Widen(text + from, to - from);
        wide += part;
        flags.insert(flags.end(), part.size(), flag);
    };
    int at = 0;
    WORD current = 0;
    for (int i = 0; format && i < formats; ++i) {
        const int next = HIWORD(format[i]);
        add(at, next, current);
        at = max(at, min(next, length));
        current = LOWORD(format[i]);
    }
    add(at, length, current);

    // One paragraph per message: line breaks stay inside it, tabs would
    // break the columns.
    for (size_t i = 0; i < wide.size(); ++i) {
        if (wide[i] == L'\n') wide[i] = L'\v';
        else if (wide[i] == L'\t') wide[i] = L' ';
        else if (wide[i] == L'\r') { wide.erase(i, 1); flags.erase(flags.begin() + i); --i; }
    }

    std::vector<char> link(wide.size(), 0);
    for (size_t i = 0; i < wide.size(); ++i)
        if (flags[i] & wLink) link[i] = 1;
    if (detectLinks) FindLinks(wide, link);

    const COLORREF paper = base.back == CLR_INVALID ? ui::Window() : base.back;
    for (size_t i = 0; i < wide.size();) {
        size_t j = i;
        while (j < wide.size() && flags[j] == flags[i] && link[j] == link[i]) ++j;
        const WORD flag = flags[i];
        Style style = base;
        style.bold |= (flag & wBold) != 0;
        style.italic |= (flag & wItalic) != 0;
        style.underline |= (flag & wUnderline) != 0;
        style.fixed |= (flag & wFixedPitch) != 0;
        COLORREF back = paper;
        if (flag & wBackground) style.back = back = GetRBGColor(flag & 0x0F);
        if (flag & wForeground) {
            const COLORREF fore = GetRBGColor((flag >> 4) & 0x0F);
            const bool hidden = (flag & wBackground) && ((flag >> 4) & 0x0F) == (flag & 0x0F);
            // Keep the sender's colour unless it would vanish into the background.
            if (hidden || abs(Luma(fore) - Luma(back)) >= 60) style.color = fore;
        }
        if (link[i]) {
            style.link = style.underline = true;
            style.color = ui::ToneColor(ui::Tone::Link);
        }
        Put(wide.substr(i, j - i), style);
        i = j;
    }
}

void CTranscript::PutTime()
{
    if (GetTextViewTimestamps()) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        wchar_t text[32] = {};
        GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &now, nullptr, text, 32);
        Style muted;
        muted.color = ui::ToneColor(ui::Tone::Muted);
        muted.compact = true;
        Put(text, muted);
    }
    Put(L"\t", Style());
}

void CTranscript::DayDivider()
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    const int day = now.wYear * 10000 + now.wMonth * 100 + now.wDay;
    if (day == m_day) return;
    m_day = day;
    wchar_t date[80] = {};
    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &now, nullptr, date, 80);
    BeginParagraph(Para::Divider, true);
    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);
    muted.compact = true;
    Put(std::wstring(L"\u2014\u2014\u2014   ") + date + L"   \u2014\u2014\u2014", muted);
    m_lastEnd = m_eventEnd = -1;
}

bool CTranscript::InBackground() const
{
    return GetForegroundWindow() != GetAncestor(m_hwnd, GA_ROOT) || !IsWindowVisible(m_hwnd);
}

// While the window is in the background, the first new message gets a marker
// above it; the previous marker goes away.
void CTranscript::UnreadMarker()
{
    if (!InBackground()) {
        m_sawForeground = true;
        return;
    }
    if (!m_sawForeground || !Length()) return;
    m_sawForeground = false;
    if (m_markerStart >= 0 && m_markerEnd >= m_markerStart) {
        // Take the marker with its own paragraph mark, which holds its
        // centring; the paragraph above keeps its mark and its layout.
        const bool last = m_markerEnd >= Length();
        const long from = last && m_markerStart > 0 ? m_markerStart - 1 : m_markerStart;
        const long to = last ? m_markerEnd : m_markerEnd + 1;
        CHARRANGE range = { from, to };
        SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        SendMessage(m_hwnd, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(""));
        Shift(from, to - from);
    }
    BeginParagraph(Para::Divider, true);
    m_markerStart = Length();
    Style accent;
    accent.color = ui::ToneColor(ui::Tone::Accent);
    accent.bold = accent.compact = true;
    Put(L"\u2014\u2014\u2014   New   \u2014\u2014\u2014", accent);
    m_markerEnd = Length();
    m_lastEnd = m_eventEnd = -1;
}

void CTranscript::Message(const Line& line)
{
    if (!m_hwnd) return;
    const int length = line.text ? static_cast<int>(strlen(line.text)) : 0;
    Edit edit(*this, length + 64);

    // Something you sent means you are here: no unread marker above it.
    if (line.self)
        m_sawForeground = true;
    else
        UnreadMarker();
    DayDivider();

    const ULONGLONG now = GetTickCount64();
    const bool groupable = !line.action && line.nick && (line.kind == Kind::Say || line.kind == Kind::Think);
    const bool grouped = groupable && line.kind == m_lastKind && m_lastEnd == Length() &&
                         now - m_lastTick < kGroupWindow && !_stricmp(m_lastNick.c_str(), line.nick);
    BeginParagraph(Para::Message, !grouped);
    PutTime();

    Style nick;
    nick.bold = true;
    nick.color = line.self ? ui::ToneColor(ui::Tone::Accent) : ui::NickColor(line.nick);
    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);

    Style body;
    const bool mention = !line.self && line.me && Mentions(line.text, line.me);
    if (mention || line.highlight)
        body.back = ui::Mix(ui::Window(), ui::Highlight(), ui::IsDark(ui::Window()) ? 30 : 16);
    if (line.kind == Kind::Think) {
        body.italic = true;
        body.color = ui::Mix(ui::WindowText(), ui::ToneColor(ui::Tone::Muted), 35);
    }

    int skip = 0;
    if (line.action) {
        Put(L"\u2022", muted);
        Put(L"\t", Style());
        body.italic = true;
        const size_t n = line.nick ? strlen(line.nick) : 0;
        if (n && !strncmp(line.text, line.nick, n)) {
            Style who = nick;
            who.italic = true;
            who.back = body.back;
            Put(Widen(line.nick), who);
            skip = static_cast<int>(n);
        }
    } else {
        if (!grouped && line.nick) {
            if (line.rank) {
                Style rank = muted;
                rank.compact = true;
                Put(std::wstring(1, static_cast<wchar_t>(static_cast<unsigned char>(line.rank))), rank);
            }
            Style who = nick;
            if (mention || line.highlight) who.back = body.back;
            Put(ColumnName(line.nick), who);
        }
        Put(L"\t", Style());
    }

    if (line.to && *line.to && (line.kind == Kind::Whisper || line.kind == Kind::Room)) {
        Style where = muted;
        where.italic = true;
        where.color = ui::ToneColor(line.kind == Kind::Whisper ? ui::Tone::Notice : ui::Tone::Muted);
        const std::wstring label = line.kind == Kind::Whisper ? L"whisper to " : L"in ";
        Put(L"(" + label + Widen(line.to) + L")  ", where);
        if (line.kind == Kind::Whisper && body.back == CLR_INVALID)
            body.back = ui::Mix(ui::Window(), ui::ToneColor(ui::Tone::Notice), ui::IsDark(ui::Window()) ? 14 : 7);
    }

    // The formatting offsets count from the start of the whole text.
    std::vector<DWORD> shifted;
    const DWORD* format = line.format;
    int formats = line.formats;
    if (skip && format) {
        for (int i = 0; i < formats; ++i) {
            const int offset = max(0, static_cast<int>(HIWORD(format[i])) - skip);
            shifted.push_back(MAKELONG(LOWORD(format[i]), offset));
        }
        format = shifted.data();
    }
    PutText(line.text + skip, length - skip, format, formats, body, true);

    m_lastNick = line.action || !line.nick ? std::string() : std::string(line.nick);
    m_lastKind = line.kind;
    m_lastTick = now;
    m_lastEnd = Length();
    m_eventEnd = -1;
}

void CTranscript::Event(EventKind kind, const char* nick, char rank, const char* detail,
                        const DWORD* format, int formats)
{
    if (!m_hwnd) return;
    const int detailLength = detail ? static_cast<int>(strlen(detail)) : 0;
    Edit edit(*this, detailLength + 96);
    DayDivider();

    const ULONGLONG now = GetTickCount64();
    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);
    Style who;
    who.color = nick ? ui::NickColor(nick) : ui::WindowText();

    const bool burst = kind == EventKind::Join || kind == EventKind::Part;
    if (burst && nick && kind == m_eventKind && m_eventEnd == Length() && m_eventNamesEnd >= 0 &&
        now - m_eventTick < kMergeWindow && m_eventNames < 12) {
        CHARRANGE at = { m_eventNamesEnd, m_eventNamesEnd };
        SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&at));
        const long before = Length();
        Put(L", ", muted);
        Put(Widen(nick), who);
        const long added = Length() - before;
        m_eventNamesEnd += added;
        m_eventEnd += added;
        m_eventTick = now;
        ++m_eventNames;
        return;
    }

    BeginParagraph(Para::Event, m_eventEnd != Length());
    PutTime();
    Style glyph = muted;
    const wchar_t* mark = L"\u00B7";
    switch (kind) {
    case EventKind::Join: mark = L"\u00BB"; glyph.color = ui::ToneColor(ui::Tone::Success); break;
    case EventKind::Part: mark = L"\u00AB"; break;
    case EventKind::Nick: mark = L"\u2022"; break;
    case EventKind::Info: mark = L"i"; glyph.color = ui::ToneColor(ui::Tone::Info); glyph.bold = true; break;
    }
    Put(mark, glyph);
    Put(L"\t", Style());

    m_eventNamesEnd = -1;
    m_eventNames = 0;
    switch (kind) {
    case EventKind::Join:
    case EventKind::Part:
        if (rank) Put(std::wstring(1, static_cast<wchar_t>(static_cast<unsigned char>(rank))), muted);
        Put(Widen(nick), who);
        m_eventNamesEnd = Length();
        m_eventNames = 1;
        Put(kind == EventKind::Join ? L" joined" : L" left", muted);
        break;
    case EventKind::Nick: {
        Put(Widen(nick), muted);
        Put(L" is now known as ", muted);
        Style renamed;
        renamed.bold = true;
        renamed.color = ui::NickColor(detail);
        Put(Widen(detail), renamed);
        break;
    }
    case EventKind::Info: {
        Style info;
        info.color = ui::ToneColor(ui::Tone::Info);
        PutText(detail, detailLength, format, formats, info, true);
        break;
    }
    }
    m_eventKind = kind;
    m_eventEnd = Length();
    m_eventTick = now;
    m_lastEnd = -1;
}

void CTranscript::Status(const char* text, int length, const DWORD* format, int formats,
                         ui::Tone tone, bool gapBefore)
{
    if (!m_hwnd || !text) return;
    Edit edit(*this, length + 32);
    DayDivider();
    BeginParagraph(Para::Status, gapBefore);
    if (GetTextViewTimestamps()) PutTime();
    Style base;
    if (tone != ui::Tone::Text) base.color = ui::ToneColor(tone);
    PutText(text, length, format, formats, base, true);
    m_lastEnd = m_eventEnd = -1;
}
