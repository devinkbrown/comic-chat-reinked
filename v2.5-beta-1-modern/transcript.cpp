#include "stdafx.h"
#include "transcript.h"
#include "format.h"

#include <algorithm>
#include <vector>

BOOL GetTextViewTimestamps();

namespace {

constexpr LONGLONG kGroupWindow = 5 * 60 * 1000;    // messages this close share a sender line
constexpr LONGLONG kMergeWindow = 60 * 1000;        // joins this close share an event line
constexpr char kFixedFace[] = "Consolas";

// UTF-8 for the marks the transcript draws.
constexpr char kDash[] = "\xE2\x80\x94";
constexpr char kRightQuote[] = "\xC2\xBB";
constexpr char kLeftQuote[] = "\xC2\xAB";
constexpr char kBullet[] = "\xE2\x80\xA2";
constexpr char kMiddot[] = "\xC2\xB7";
constexpr char kEllipsis[] = "\xE2\x80\xA6";
constexpr char kPencil[] = "\xE2\x9C\x8E";
constexpr char kQuoteBar[] = "\xE2\x96\x8E";
constexpr char kStar[] = "\xE2\x98\x85";
constexpr char kReplyArrow[] = "\xE2\x86\xAA";

std::string Narrow(const wchar_t* text, int length)
{
    if (!text || length <= 0) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
    std::string out(size, '\0');
    if (size) WideCharToMultiByte(CP_UTF8, 0, text, length, &out[0], size, nullptr, nullptr);
    return out;
}

std::string Narrow(const wchar_t* text) { return text ? Narrow(text, static_cast<int>(wcslen(text))) : std::string(); }

// Text from the wire is UTF-8; text typed here is in the Windows code page.
// Valid UTF-8 is kept as it is, anything else is converted from the code page.
std::string Utf8(const char* text, int length)
{
    if (!text || length <= 0) return std::string();
    bool ascii = true;
    for (int i = 0; i < length && ascii; ++i) ascii = static_cast<unsigned char>(text[i]) < 0x80;
    if (ascii || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, length, nullptr, 0) > 0)
        return std::string(text, length);
    const int size = MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0);
    std::wstring wide(size, L'\0');
    if (size) MultiByteToWideChar(CP_ACP, 0, text, length, &wide[0], size);
    return Narrow(wide.c_str(), size);
}

std::string Utf8(const char* text) { return text ? Utf8(text, static_cast<int>(strlen(text))) : std::string(); }

// A name as it fits the sender column: at most 16 characters.
std::string ColumnName(const char* nick)
{
    std::string name = Utf8(nick);
    size_t chars = 0, cut = std::string::npos;
    for (size_t i = 0; i < name.size(); ++i) {
        if ((static_cast<unsigned char>(name[i]) & 0xC0) == 0x80) continue;
        if (++chars == 16) cut = i;
        if (chars > 16) return name.substr(0, cut) + kEllipsis;
    }
    return name;
}

int Luma(COLORREF c) { return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000; }

bool NickChar(unsigned char c) { return c >= 0x80 || isalnum(c) || strchr("_-[]\\`^{}|", c) != nullptr; }
bool WordChar(unsigned char c) { return c >= 0x80 || isalnum(c); }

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
void FindLinks(const std::string& text, std::vector<char>& link)
{
    static const char* const kStarts[] = { "https://", "http://", "ftp://", "ircs://", "irc://", "mailto:", "www." };
    const size_t n = text.size();
    for (size_t i = 0; i < n; ++i) {
        if (i && WordChar(static_cast<unsigned char>(text[i - 1]))) continue;
        for (const char* start : kStarts) {
            const size_t len = strlen(start);
            if (_strnicmp(text.c_str() + i, start, len) != 0) continue;
            size_t j = i + len;
            while (j < n && !isspace(static_cast<unsigned char>(text[j])) && !strchr("<>\"\v", text[j])) ++j;
            while (j > i + len && strchr(".,;:!?'", text[j - 1])) --j;
            if (j > i + len && text[j - 1] == ')') {
                const auto opens = std::count(text.begin() + i, text.begin() + j, '(');
                const auto closes = std::count(text.begin() + i, text.begin() + j, ')');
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

LONGLONG NowMs()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const ULONGLONG ticks = (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return static_cast<LONGLONG>((ticks - 116444736000000000ULL) / 10000);
}

SYSTEMTIME LocalTime(LONGLONG ms)
{
    const ULONGLONG ticks = static_cast<ULONGLONG>(ms) * 10000 + 116444736000000000ULL;
    FILETIME utc = { static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32) };
    SYSTEMTIME system = {}, local = {};
    FileTimeToSystemTime(&utc, &system);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &system, &local)) local = system;
    return local;
}

int DayNumber(const SYSTEMTIME& t) { return t.wYear * 10000 + t.wMonth * 100 + t.wDay; }

} // namespace

// Saves where the reader is, makes the change without repainting, then puts
// the selection and scroll position back, or follows the new text when the
// reader was already at the bottom. The typing row steps aside meanwhile so
// it always stays last.
class CTranscript::Edit {
public:
    Edit(CTranscript& owner, long incoming) : m_owner(owner), m_hwnd(owner.m_hwnd)
    {
        m_outer = owner.m_editDepth++ == 0;
        if (!m_outer) return;
        SendMessage(m_hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&m_selection));
        SendMessage(m_hwnd, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&m_scroll));
        m_follow = AtBottom();
        m_events = SendMessage(m_hwnd, EM_SETEVENTMASK, 0, 0);
        SendMessage(m_hwnd, WM_SETREDRAW, FALSE, 0);
        owner.HideTyping();
        const long before = owner.Length();
        owner.Trim(incoming);
        m_cut = before - owner.Length();
    }

    ~Edit()
    {
        --m_owner.m_editDepth;
        if (!m_outer) return;
        m_owner.ShowTyping();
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
    bool m_outer = false;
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
    // The text is Unicode, so the font should not be tied to one code page.
    m_charset = DEFAULT_CHARSET;
    m_size = format && (format->dwMask & CFM_SIZE) && format->yHeight > 0 ? format->yHeight : 200;
    m_haveColumns = false;
}

void CTranscript::Clear()
{
    if (m_hwnd) SetWindowTextA(m_hwnd, "");
    m_lastNick.clear();
    m_lastEnd = m_eventEnd = m_eventNamesEnd = m_markerStart = m_markerEnd = m_typingStart = -1;
    m_typing.clear();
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
    if (length) Put("\r", Style());

    const Columns columns = Layout();
    PARAFORMAT2 format = {};
    format.cbSize = sizeof(format);
    format.dwMask = PFM_STARTINDENT | PFM_RIGHTINDENT | PFM_OFFSET | PFM_TABSTOPS | PFM_ALIGNMENT |
                    PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_LINESPACING;
    format.wAlignment = PFA_LEFT;
    format.bLineSpacingRule = 0;
    format.dySpaceBefore = gapBefore && length ? 100 : 0;
    format.dySpaceAfter = 20;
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

// The rich edit control does not fall back to other fonts, so symbols and
// emoji go in the Windows fonts that have them.
void CTranscript::Put(const std::string& utf8, const Style& style)
{
    if (utf8.empty()) return;
    enum { Text, Symbol, Emoji };
    auto classify = [](unsigned long c, int previous) {
        if (c >= 0x1F000 || ((c == 0xFE0F || c == 0x200D || (c >= 0x1F3FB && c <= 0x1F3FF)) && previous == Emoji))
            return static_cast<int>(Emoji);
        if (c >= 0x2190 && c <= 0x2BFF) return static_cast<int>(Symbol);
        if (c == 0xFE0F || c == 0x200D) return previous;
        return static_cast<int>(Text);
    };
    size_t runStart = 0;
    int runKind = Text;
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char lead = static_cast<unsigned char>(utf8[i]);
        const size_t n = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        unsigned long c = n == 1 ? lead : lead & (0xFF >> (n + 1));
        for (size_t k = 1; k < n && i + k < utf8.size(); ++k)
            c = (c << 6) | (static_cast<unsigned char>(utf8[i + k]) & 0x3F);
        const int kind = classify(c, runKind);
        if (kind != runKind && i > runStart) {
            PutRun(utf8.substr(runStart, i - runStart), style,
                   runKind == Emoji ? "Segoe UI Emoji" : runKind == Symbol ? "Segoe UI Symbol" : nullptr);
            runStart = i;
        }
        runKind = kind;
        i += n;
    }
    PutRun(utf8.substr(runStart), style,
           runKind == Emoji ? "Segoe UI Emoji" : runKind == Symbol ? "Segoe UI Symbol" : nullptr);
}

void CTranscript::PutRun(const std::string& utf8, const Style& style, const char* face)
{
    if (utf8.empty()) return;
    CHARFORMAT2 format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_CHARSET | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE |
                    CFM_STRIKEOUT | CFM_LINK | CFM_BACKCOLOR | CFM_OFFSET | CFM_PROTECTED;
    if (style.fixed) {
        lstrcpynA(format.szFaceName, kFixedFace, LF_FACESIZE);
        format.bCharSet = DEFAULT_CHARSET;
        format.bPitchAndFamily = FIXED_PITCH | FF_MODERN;
    } else {
        lstrcpynA(format.szFaceName, m_face.c_str(), LF_FACESIZE);
        format.bCharSet = m_charset;
        format.bPitchAndFamily = m_pitch;
    }
    if (face) {
        lstrcpynA(format.szFaceName, face, LF_FACESIZE);
        format.bCharSet = DEFAULT_CHARSET;
        format.bPitchAndFamily = VARIABLE_PITCH | FF_SWISS;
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
    SETTEXTEX set = { ST_SELECTION, CP_UTF8 };
    SendMessage(m_hwnd, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&set), reinterpret_cast<LPARAM>(utf8.c_str()));
}

// Writes text with its IRC formatting (bold, colours and so on) on top of
// base. Rich text also gets links, `code` spans, "> " quotes and the names of
// people in the room in their colours.
void CTranscript::PutText(const char* text, int length, const DWORD* format, int formats,
                          const Style& base, bool rich)
{
    if (!text || length <= 0) return;
    std::string out;
    std::vector<WORD> flags;
    auto add = [&](int from, int to, WORD flag) {
        to = min(to, length);
        if (to <= from) return;
        const std::string part = Utf8(text + from, to - from);
        out += part;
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

    auto erase = [&](size_t i, size_t n) {
        out.erase(i, n);
        flags.erase(flags.begin() + i, flags.begin() + i + n);
    };
    // One paragraph per message: line breaks stay inside it, tabs would
    // break the columns.
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\n') out[i] = '\v';
        else if (out[i] == '\t') out[i] = ' ';
        else if (out[i] == '\r') { erase(i, 1); --i; }
    }

    Style paper = base;
    if (rich && out.size() > 2 && out[0] == '>' && out[1] == ' ') {
        erase(0, 2);
        Style bar;
        bar.color = ui::ToneColor(ui::Tone::Accent);
        bar.back = base.back;
        Put(std::string(kQuoteBar) + " ", bar);
        paper.color = ui::Mix(base.color == CLR_INVALID ? ui::WindowText() : base.color,
                              ui::ToneColor(ui::Tone::Muted), 55);
        paper.italic = true;
    }

    // `code`: the backticks go, the text between them is fixed-pitch.
    std::vector<char> code(out.size(), 0);
    if (rich) {
        for (size_t i = 0; i < out.size(); ++i) {
            if (out[i] != '`') continue;
            const size_t close = out.find('`', i + 1);
            if (close == std::string::npos) break;
            if (close == i + 1 || out.find('\v', i) < close) { i = close - 1; continue; }
            erase(close, 1);
            code.erase(code.begin() + close);
            erase(i, 1);
            code.erase(code.begin() + i);
            std::fill(code.begin() + i, code.begin() + close - 1, 1);
            i = close - 2;
        }
    }

    std::vector<char> link(out.size(), 0);
    for (size_t i = 0; i < out.size(); ++i)
        if (flags[i] & wLink) link[i] = 1;
    if (rich) FindLinks(out, link);

    // Names of people in the room, in their own colours.
    std::vector<COLORREF> name(out.size(), CLR_INVALID);
    if (rich && m_isMember) {
        for (size_t i = 0; i < out.size();) {
            if (!NickChar(static_cast<unsigned char>(out[i]))) { ++i; continue; }
            size_t j = i;
            while (j < out.size() && NickChar(static_cast<unsigned char>(out[j]))) ++j;
            const bool plain = std::none_of(link.begin() + i, link.begin() + j, [](char c) { return c != 0; }) &&
                               std::none_of(code.begin() + i, code.begin() + j, [](char c) { return c != 0; });
            if (j - i >= 2 && j - i <= 64 && plain) {
                const std::string word = out.substr(i, j - i);
                if (m_isMember(m_memberContext, word.c_str()))
                    std::fill(name.begin() + i, name.begin() + j,
                              !_stricmp(word.c_str(), m_me.c_str()) ? ui::ToneColor(ui::Tone::Accent)
                                                                   : ui::NickColor(word.c_str()));
            }
            i = j;
        }
    }

    const COLORREF window = paper.back == CLR_INVALID ? ui::Window() : paper.back;
    const COLORREF codeBack = ui::Mix(window, ui::WindowText(), ui::IsDark(ui::Window()) ? 16 : 8);
    for (size_t i = 0; i < out.size();) {
        size_t j = i;
        while (j < out.size() && flags[j] == flags[i] && link[j] == link[i] && code[j] == code[i] &&
               name[j] == name[i]) ++j;
        const WORD flag = flags[i];
        Style style = paper;
        style.bold |= (flag & wBold) != 0;
        style.italic |= (flag & wItalic) != 0;
        style.underline |= (flag & wUnderline) != 0;
        style.fixed |= (flag & wFixedPitch) != 0;
        COLORREF back = window;
        if (code[i]) {
            style.fixed = true;
            style.back = back = codeBack;
        }
        if (name[i] != CLR_INVALID) {
            style.color = name[i];
            style.bold = true;
        }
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
        Put(out.substr(i, j - i), style);
        i = j;
    }
}

void CTranscript::PutTime(LONGLONG time)
{
    if (GetTextViewTimestamps()) {
        const SYSTEMTIME when = LocalTime(time ? time : NowMs());
        wchar_t text[32] = {};
        GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &when, nullptr, text, 32);
        Style muted;
        muted.color = ui::ToneColor(ui::Tone::Muted);
        muted.compact = true;
        Put(Narrow(text), muted);
    }
    Put("\t", Style());
}

// A divider whenever the day changes: Today, Yesterday or the date.
void CTranscript::DayDivider(LONGLONG time)
{
    const SYSTEMTIME when = LocalTime(time ? time : NowMs());
    const int day = DayNumber(when);
    if (day == m_day) return;
    m_day = day;

    const SYSTEMTIME today = LocalTime(NowMs());
    const SYSTEMTIME yesterday = LocalTime(NowMs() - 24LL * 60 * 60 * 1000);
    std::string label;
    if (day == DayNumber(today))
        label = "Today";
    else if (day == DayNumber(yesterday))
        label = "Yesterday";
    else {
        wchar_t date[80] = {};
        GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &when, nullptr, date, 80);
        label = Narrow(date);
    }
    BeginParagraph(Para::Divider, true);
    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);
    muted.compact = true;
    Style strong = muted;
    strong.bold = true;
    Put(std::string(kDash) + kDash + kDash + "   ", muted);
    Put(label, strong);
    Put(std::string("   ") + kDash + kDash + kDash, muted);
    m_lastEnd = m_eventEnd = -1;
}

void CTranscript::Divider(const char* label, ui::Tone tone)
{
    if (!m_hwnd || !label) return;
    Edit edit(*this, 64);
    BeginParagraph(Para::Divider, true);
    Style style;
    style.color = ui::ToneColor(tone);
    style.compact = true;
    Put(std::string(kDash) + kDash + kDash + "   " + Utf8(label) + "   " + kDash + kDash + kDash, style);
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
    Put(std::string(kDash) + kDash + kDash + "   New   " + kDash + kDash + kDash, accent);
    m_markerEnd = Length();
    m_lastEnd = m_eventEnd = -1;
}

void CTranscript::HideTyping()
{
    if (m_typingStart < 0) return;
    const long length = Length();
    if (m_typingStart < length) {
        CHARRANGE range = { m_typingStart, length };
        SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        SendMessage(m_hwnd, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(""));
        // The row above now ends the text: give it its own layout back.
        if (m_underTyping.cbSize) {
            const long end = Length();
            CHARRANGE last = { end, end };
            SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&last));
            SendMessage(m_hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&m_underTyping));
        }
    }
    m_typingStart = -1;
}

void CTranscript::ShowTyping()
{
    if (m_typing.empty() || m_typingStart >= 0) return;
    const long length = Length();
    CHARRANGE end = { length, length };
    SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&end));
    m_underTyping = {};
    m_underTyping.cbSize = sizeof(m_underTyping);
    SendMessage(m_hwnd, EM_GETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&m_underTyping));
    m_underTyping.dwMask = PFM_STARTINDENT | PFM_RIGHTINDENT | PFM_OFFSET | PFM_TABSTOPS | PFM_ALIGNMENT |
                           PFM_SPACEBEFORE | PFM_SPACEAFTER | PFM_LINESPACING;
    if (!length) m_underTyping.cbSize = 0;
    m_typingStart = length;
    BeginParagraph(Para::Event, false);
    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);
    muted.compact = true;
    Put("\t", Style());
    Put(kPencil, muted);
    Put("\t", Style());
    muted.italic = true;
    Put(m_typing, muted);
}

void CTranscript::Typing(const std::string& who)
{
    if (!m_hwnd || who == m_typing) return;
    Edit edit(*this, 64);
    m_typing = who;
}

void CTranscript::Message(const Line& line)
{
    if (!m_hwnd) return;
    const int length = line.text ? static_cast<int>(strlen(line.text)) : 0;
    Edit edit(*this, length + 64);

    // Something you sent means you are here: no unread marker above it.
    if (line.self)
        m_sawForeground = true;
    else if (!line.history)
        UnreadMarker();
    const LONGLONG now = line.time ? line.time : NowMs();
    DayDivider(now);
    m_me = line.me ? line.me : "";

    const bool groupable = !line.action && line.nick && (line.kind == Kind::Say || line.kind == Kind::Think);
    const bool grouped = groupable && line.kind == m_lastKind && m_lastEnd == Length() &&
                         now >= m_lastTime && now - m_lastTime < kGroupWindow &&
                         !_stricmp(m_lastNick.c_str(), line.nick);
    BeginParagraph(Para::Message, !grouped);
    PutTime(now);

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
        Put(kBullet, muted);
        Put("\t", Style());
        body.italic = true;
        const size_t n = line.nick ? strlen(line.nick) : 0;
        if (n && !strncmp(line.text, line.nick, n)) {
            Style who = nick;
            who.italic = true;
            who.back = body.back;
            Put(Utf8(line.nick), who);
            skip = static_cast<int>(n);
        }
    } else {
        if (!grouped && line.nick) {
            if (line.rank) {
                Style rank = muted;
                rank.compact = true;
                Put(std::string(1, line.rank), rank);
            }
            Style who = nick;
            if (mention || line.highlight) who.back = body.back;
            Put(ColumnName(line.nick), who);
        }
        Put("\t", Style());
    }

    // A reply first quotes the start of what it answers, on a line of its own.
    if (line.replyNick && *line.replyNick) {
        Style quote = muted;
        quote.compact = true;
        Put(std::string(kReplyArrow) + " ", quote);
        Style to = quote;
        to.bold = true;
        to.color = ui::NickColor(line.replyNick);
        Put(Utf8(line.replyNick), to);
        quote.italic = true;
        Put(": " + Utf8(line.replyText ? line.replyText : ""), quote);
        Put("\v", Style());
    }

    if (line.to && *line.to && (line.kind == Kind::Whisper || line.kind == Kind::Room)) {
        Style where = muted;
        where.italic = true;
        where.color = ui::ToneColor(line.kind == Kind::Whisper ? ui::Tone::Notice : ui::Tone::Muted);
        const std::string label = line.kind == Kind::Whisper ? "whisper to " : "in ";
        Put("(" + label + Utf8(line.to) + ")  ", where);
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
    m_lastTime = now;
    m_lastEnd = Length();
    m_eventEnd = -1;
}

void CTranscript::Event(EventKind kind, const char* nick, char rank, const char* detail,
                        const DWORD* format, int formats, LONGLONG time)
{
    if (!m_hwnd) return;
    const int detailLength = detail ? static_cast<int>(strlen(detail)) : 0;
    Edit edit(*this, detailLength + 96);
    const LONGLONG now = time ? time : NowMs();
    DayDivider(now);

    Style muted;
    muted.color = ui::ToneColor(ui::Tone::Muted);
    Style who;
    who.color = nick ? ui::NickColor(nick) : ui::WindowText();

    const bool burst = kind == EventKind::Join || kind == EventKind::Part;
    if (burst && nick && kind == m_eventKind && m_eventEnd == Length() && m_eventNamesEnd >= 0 &&
        now >= m_eventTime && now - m_eventTime < kMergeWindow && m_eventNames < 12) {
        CHARRANGE at = { m_eventNamesEnd, m_eventNamesEnd };
        SendMessage(m_hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&at));
        const long before = Length();
        Put(", ", muted);
        Put(Utf8(nick), who);
        const long added = Length() - before;
        m_eventNamesEnd += added;
        m_eventEnd += added;
        m_eventTime = now;
        ++m_eventNames;
        return;
    }

    BeginParagraph(Para::Event, m_eventEnd != Length());
    PutTime(now);
    Style glyph = muted;
    const char* mark = kMiddot;
    switch (kind) {
    case EventKind::Join: mark = kRightQuote; glyph.color = ui::ToneColor(ui::Tone::Success); break;
    case EventKind::Part: mark = kLeftQuote; break;
    case EventKind::Nick: mark = kBullet; break;
    case EventKind::Info: mark = "i"; glyph.color = ui::ToneColor(ui::Tone::Info); glyph.bold = true; break;
    case EventKind::Joined: mark = kRightQuote; glyph.color = ui::ToneColor(ui::Tone::Accent); glyph.bold = true; break;
    case EventKind::Topic: mark = kStar; glyph.color = ui::ToneColor(ui::Tone::Warning); break;
    case EventKind::React: mark = "+"; glyph.color = ui::ToneColor(ui::Tone::Accent); glyph.bold = true; break;
    }
    Put(mark, glyph);
    Put("\t", Style());

    m_eventNamesEnd = -1;
    m_eventNames = 0;
    switch (kind) {
    case EventKind::Join:
    case EventKind::Part:
        if (rank) Put(std::string(1, rank), muted);
        Put(Utf8(nick), who);
        m_eventNamesEnd = Length();
        m_eventNames = 1;
        Put(kind == EventKind::Join ? " joined" : " left", muted);
        break;
    case EventKind::Nick: {
        Put(Utf8(nick), muted);
        Put(" is now known as ", muted);
        Style renamed;
        renamed.bold = true;
        renamed.color = ui::NickColor(detail);
        Put(Utf8(detail), renamed);
        break;
    }
    case EventKind::Info: {
        Style info;
        info.color = ui::ToneColor(ui::Tone::Info);
        PutText(detail, detailLength, format, formats, info, true);
        break;
    }
    case EventKind::Joined: {
        Style strong;
        strong.bold = true;
        strong.color = ui::ToneColor(ui::Tone::Accent);
        PutText(detail, detailLength, format, formats, strong, false);
        break;
    }
    case EventKind::React: {
        Put(Utf8(nick), who);
        Put(" reacted ", muted);
        PutText(detail, detailLength, format, formats, muted, false);
        break;
    }
    case EventKind::Topic: {
        if (nick && *nick) {
            Put(Utf8(nick), who);
            Put(" set the topic: ", muted);
        } else {
            Put("Topic: ", muted);
        }
        PutText(detail, detailLength, format, formats, Style(), true);
        break;
    }
    }
    m_eventKind = kind;
    m_eventEnd = Length();
    m_eventTime = now;
    m_lastEnd = -1;
}

void CTranscript::Status(const char* text, int length, const DWORD* format, int formats,
                         ui::Tone tone, bool gapBefore)
{
    if (!m_hwnd || !text) return;
    Edit edit(*this, length + 32);
    DayDivider(0);
    BeginParagraph(Para::Status, gapBefore);
    if (GetTextViewTimestamps()) PutTime(0);
    Style base;
    if (tone != ui::Tone::Text) base.color = ui::ToneColor(tone);
    PutText(text, length, format, formats, base, true);
    m_lastEnd = m_eventEnd = -1;
}
