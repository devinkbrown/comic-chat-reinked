// msgwnd.cpp: the program's own message window (see msgwnd.h).
//
// The Windows message box keeps the old look: a grey band, classic icons and
// buttons sized for 1995. This window is laid out the Windows 11 way instead,
// a content area with a round status mark and the message, and the buttons on
// a footer band, and the theme hooks give it the interface's colours, buttons
// and title bar like every other dialog.
#include "stdafx.h"
#include "msgwnd.h"
#include "uitheme.h"

#include <commctrl.h>
#include <gdiplus.h>
#include <string>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace {

const int kMarkId = 100;
const int kTextId = 101;
const UINT_PTR kKeysId = 0x6d77;    // "mw"

enum class Mark { None, Info, Warning, Error, Question };

struct Choice { int id; const char* label; };

struct Request {
    std::string text;
    std::string caption;
    UINT type = 0;
    Mark mark = Mark::None;
    std::vector<Choice> choices;
    int defaultId = IDOK;
    int cancelId = 0;       // what Esc and the close button answer; 0: they don't
    HFONT font = nullptr;   // the interface's typeface, made for this window
};

Mark MarkOf(UINT type)
{
    switch (type & MB_ICONMASK) {
    case MB_ICONERROR: return Mark::Error;
    case MB_ICONWARNING: return Mark::Warning;
    case MB_ICONQUESTION: return Mark::Question;
    case MB_ICONINFORMATION: return Mark::Info;
    default: return Mark::None;
    }
}

std::vector<Choice> ChoicesOf(UINT type)
{
    switch (type & MB_TYPEMASK) {
    case MB_OKCANCEL: return { { IDOK, "OK" }, { IDCANCEL, "Cancel" } };
    case MB_ABORTRETRYIGNORE: return { { IDABORT, "&Abort" }, { IDRETRY, "&Retry" }, { IDIGNORE, "&Ignore" } };
    case MB_YESNOCANCEL: return { { IDYES, "&Yes" }, { IDNO, "&No" }, { IDCANCEL, "Cancel" } };
    case MB_YESNO: return { { IDYES, "&Yes" }, { IDNO, "&No" } };
    case MB_RETRYCANCEL: return { { IDRETRY, "&Retry" }, { IDCANCEL, "Cancel" } };
    case MB_CANCELTRYCONTINUE: return { { IDCANCEL, "Cancel" }, { IDTRYAGAIN, "&Try Again" }, { IDCONTINUE, "&Continue" } };
    default: return { { IDOK, "OK" } };
    }
}

void StartGdiplus()
{
    static ULONG_PTR token = 0;
    if (!token) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    }
}

Gdiplus::Color Argb(COLORREF color)
{
    return Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color));
}

// A filled circle (a rounded triangle for a warning) with a white or black
// symbol, as Windows 11 draws its status marks.
void DrawMark(const DRAWITEMSTRUCT& item, Mark mark)
{
    const RECT& rc = item.rcItem;
    HBRUSH ground = reinterpret_cast<HBRUSH>(SendMessage(GetParent(item.hwndItem), WM_CTLCOLORSTATIC,
                                                         reinterpret_cast<WPARAM>(item.hDC),
                                                         reinterpret_cast<LPARAM>(item.hwndItem)));
    FillRect(item.hDC, &rc, ground ? ground : GetSysColorBrush(COLOR_BTNFACE));
    if (mark == Mark::None) return;

    COLORREF fill = ui::Highlight();
    if (mark == Mark::Error) fill = ui::ToneColor(ui::Tone::Error);
    else if (mark == Mark::Warning) fill = ui::ToneColor(ui::Tone::Warning);
    const COLORREF ink = ui::IsDark(fill) ? RGB(255, 255, 255) : RGB(0, 0, 0);

    StartGdiplus();
    Gdiplus::Graphics g(item.hDC);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    const float s = static_cast<float>(min(rc.right - rc.left, rc.bottom - rc.top));
    const float x = static_cast<float>(rc.left), y = static_cast<float>(rc.top);
    const float cx = x + s / 2;
    Gdiplus::SolidBrush brush(Argb(fill));
    Gdiplus::SolidBrush inkBrush(Argb(ink));
    Gdiplus::Pen stroke(Argb(ink), s * 0.1f);
    stroke.SetStartCap(Gdiplus::LineCapRound);
    stroke.SetEndCap(Gdiplus::LineCapRound);

    if (mark == Mark::Warning) {
        const Gdiplus::PointF corners[] = { { cx, y + s * 0.1f }, { x + s * 0.94f, y + s * 0.88f },
                                            { x + s * 0.06f, y + s * 0.88f } };
        Gdiplus::Pen edge(Argb(fill), s * 0.12f);
        edge.SetLineJoin(Gdiplus::LineJoinRound);
        g.FillPolygon(&brush, corners, 3);
        g.DrawPolygon(&edge, corners, 3);
        g.DrawLine(&stroke, cx, y + s * 0.4f, cx, y + s * 0.62f);
        const float r = s * 0.055f;
        g.FillEllipse(&inkBrush, cx - r, y + s * 0.76f - r, 2 * r, 2 * r);
        return;
    }

    g.FillEllipse(&brush, x + 0.5f, y + 0.5f, s - 1, s - 1);
    const float cy = y + s / 2;
    switch (mark) {
    case Mark::Error: {
        const float k = s * 0.16f;
        g.DrawLine(&stroke, cx - k, cy - k, cx + k, cy + k);
        g.DrawLine(&stroke, cx + k, cy - k, cx - k, cy + k);
        break;
    }
    case Mark::Info: {
        const float r = s * 0.06f;
        g.FillEllipse(&inkBrush, cx - r, y + s * 0.29f - r, 2 * r, 2 * r);
        g.DrawLine(&stroke, cx, y + s * 0.45f, cx, y + s * 0.72f);
        break;
    }
    case Mark::Question: {
        Gdiplus::FontFamily family(L"Segoe UI");
        Gdiplus::Font font(&family, s * 0.6f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat format;
        format.SetAlignment(Gdiplus::StringAlignmentCenter);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        const Gdiplus::RectF box(x, y + s * 0.02f, s, s);
        g.DrawString(L"?", 1, &font, box, &format, &inkBrush);
        break;
    }
    default:
        break;
    }
}

void Copy(HWND dialog, const Request& request)
{
    std::string all = request.caption + "\r\n\r\n";
    for (char c : request.text) {
        if (c == '\n' && (all.empty() || all.back() != '\r')) all += '\r';
        all += c;
    }
    all += "\r\n";
    if (!OpenClipboard(dialog)) return;
    EmptyClipboard();
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, all.size() + 1)) {
        memcpy(GlobalLock(memory), all.c_str(), all.size() + 1);
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_TEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

// Ctrl+C on a button copies the message, as it does in a message box.
LRESULT CALLBACK KeysProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data)
{
    if (message == WM_KEYDOWN && (wParam == 'C' || wParam == VK_INSERT) && GetKeyState(VK_CONTROL) < 0) {
        Copy(GetParent(hwnd), *reinterpret_cast<const Request*>(data));
        return 0;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, KeysProc, id);
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

int LabelWidth(HDC dc, const char* label)
{
    std::string shown;
    for (const char* p = label; *p; ++p)
        if (*p != '&') shown += *p;
    SIZE size = {};
    GetTextExtentPoint32A(dc, shown.c_str(), static_cast<int>(shown.size()), &size);
    return size.cx;
}

BOOL Init(HWND dialog, Request& request)
{
    SetWindowTextA(dialog, request.caption.c_str());
    const UINT dpi = GetDpiForWindow(dialog);
    auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    // Measure and draw in the typeface the theme gives dialogs, so the text
    // fits exactly once the window is themed.
    HFONT font = reinterpret_cast<HFONT>(SendMessage(dialog, WM_GETFONT, 0, 0));
    LOGFONTA face = {};
    if (GetObjectA(font, sizeof(face), &face)) {
        strncpy_s(face.lfFaceName, ui::UiFaceName(), _TRUNCATE);
        face.lfQuality = CLEARTYPE_QUALITY;
        if (HFONT made = CreateFontIndirectA(&face)) {
            request.font = made;
            font = made;
            SendMessage(dialog, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        }
    }

    HWND owner = GetWindow(dialog, GW_OWNER);
    MONITORINFO monitor = { sizeof(monitor) };
    GetMonitorInfo(MonitorFromWindow(owner ? owner : dialog, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;

    const int margin = px(24);
    const int markSize = request.mark != Mark::None ? px(32) : 0;
    const int markGap = markSize ? px(16) : 0;
    const int buttonHeight = px(32), buttonGap = px(8), pad = px(20);

    // Measure the message and the buttons in the dialog's font.
    HDC dc = GetDC(dialog);
    HGDIOBJ oldFont = SelectObject(dc, font);
    const int widest = min(px(460), static_cast<int>((work.right - work.left) * 6 / 10));
    RECT measure = { 0, 0, widest, 0 };
    DrawTextA(dc, request.text.c_str(), -1, &measure,
              DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX | DT_EDITCONTROL);
    int buttonWidth = px(96);
    for (const Choice& choice : request.choices)
        buttonWidth = max(buttonWidth, LabelWidth(dc, choice.label) + px(32));
    SelectObject(dc, oldFont);
    ReleaseDC(dialog, dc);

    // A long message scrolls rather than growing past half the screen.
    int textWidth = max(static_cast<int>(measure.right), px(240));
    int textHeight = static_cast<int>(measure.bottom) + px(2);
    const int tallest = (work.bottom - work.top) / 2;
    const bool scroll = textHeight > tallest;
    if (scroll) {
        textHeight = tallest;
        textWidth += GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + px(8);
    }
    const int count = static_cast<int>(request.choices.size());
    const int buttonsWidth = count * buttonWidth + (count - 1) * buttonGap;
    const int clientWidth = max(2 * margin + markSize + markGap + textWidth, 2 * pad + buttonsWidth);
    textWidth = clientWidth - 2 * margin - markSize - markGap;
    const int textTop = margin + (markSize > textHeight ? (markSize - textHeight) / 2 : 0);
    const int band = margin + max(markSize, textHeight) + margin;
    const int clientHeight = band + pad + buttonHeight + pad;

    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtr(dialog, GWLP_HINSTANCE));
    if (markSize)
        CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, margin, margin, markSize, markSize,
                        dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kMarkId)), instance, nullptr);
    HWND text;
    if (scroll) {
        std::string lines;
        for (char c : request.text) {
            if (c == '\n' && (lines.empty() || lines.back() != '\r')) lines += '\r';
            lines += c;
        }
        text = CreateWindowExA(0, "EDIT", lines.c_str(),
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                               margin + markSize + markGap, textTop, textWidth, textHeight, dialog,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTextId)), instance, nullptr);
    } else {
        text = CreateWindowExA(0, "STATIC", request.text.c_str(),
                               WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX | SS_EDITCONTROL,
                               margin + markSize + markGap, textTop, textWidth, textHeight, dialog,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTextId)), instance, nullptr);
    }
    SendMessage(text, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);

    HWND focus = nullptr;
    int left = clientWidth - pad - buttonsWidth;
    for (int i = 0; i < count; ++i) {
        const Choice& choice = request.choices[static_cast<size_t>(i)];
        const bool isDefault = choice.id == request.defaultId;
        HWND button = CreateWindowExA(0, "BUTTON", choice.label,
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | (i == 0 ? WS_GROUP : 0) |
                                          (isDefault ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                                      left, band + pad, buttonWidth, buttonHeight, dialog,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(choice.id)), instance, nullptr);
        SendMessage(button, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        SetWindowSubclass(button, KeysProc, kKeysId, reinterpret_cast<DWORD_PTR>(&request));
        if (isDefault) focus = button;
        left += buttonWidth + buttonGap;
    }
    SendMessage(dialog, DM_SETDEFID, request.defaultId, 0);

    // Size the frame around the content and centre it on the owner.
    const DWORD style = static_cast<DWORD>(GetWindowLong(dialog, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLong(dialog, GWL_EXSTYLE));
    RECT frame = { 0, 0, clientWidth, clientHeight };
    AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, dpi);
    const int width = frame.right - frame.left, height = frame.bottom - frame.top;
    RECT around = work;
    if (owner && IsWindowVisible(owner) && !IsIconic(owner)) GetWindowRect(owner, &around);
    int x = (around.left + around.right - width) / 2, y = (around.top + around.bottom - height) / 2;
    x = max(static_cast<int>(work.left), min(x, static_cast<int>(work.right) - width));
    y = max(static_cast<int>(work.top), min(y, static_cast<int>(work.bottom) - height));
    SetWindowPos(dialog, (request.type & MB_TOPMOST) ? HWND_TOPMOST : nullptr, x, y, width, height,
                 SWP_NOACTIVATE | ((request.type & MB_TOPMOST) ? 0 : SWP_NOZORDER));

    if (!request.cancelId)
        EnableMenuItem(GetSystemMenu(dialog, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
    if (request.type & MB_SETFOREGROUND) SetForegroundWindow(dialog);
    switch (request.mark) {
    case Mark::Error: MessageBeep(MB_ICONERROR); break;
    case Mark::Warning: MessageBeep(MB_ICONWARNING); break;
    case Mark::Info: MessageBeep(MB_ICONINFORMATION); break;
    default: break;
    }
    if (focus) SetFocus(focus);
    return FALSE;   // focus is set
}

INT_PTR CALLBACK Proc(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam)
{
    Request* request = reinterpret_cast<Request*>(GetWindowLongPtr(dialog, DWLP_USER));
    switch (message) {
    case WM_INITDIALOG:
        SetWindowLongPtr(dialog, DWLP_USER, lParam);
        return Init(dialog, *reinterpret_cast<Request*>(lParam));
    case WM_COMMAND:
        if (!request || HIWORD(wParam) != BN_CLICKED) break;
        for (const Choice& choice : request->choices) {
            if (choice.id == LOWORD(wParam)) {
                EndDialog(dialog, choice.id);
                return TRUE;
            }
        }
        // Esc and the close button
        if (LOWORD(wParam) == IDCANCEL && request->cancelId) EndDialog(dialog, request->cancelId);
        return TRUE;
    case WM_DRAWITEM:
        if (request && wParam == kMarkId) {
            DrawMark(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), request->mark);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

} // namespace

int ChatMessageWindow(HWND owner, LPCSTR text, LPCSTR caption, UINT type)
{
    Request request;
    request.text = text ? text : "";
    request.caption = caption && *caption ? caption : "Comic Chat";
    request.type = type;
    request.mark = MarkOf(type);
    request.choices = ChoicesOf(type);
    const size_t defaultIndex = (type & MB_DEFMASK) >> 8;
    request.defaultId = request.choices[min(defaultIndex, request.choices.size() - 1)].id;
    for (const Choice& choice : request.choices)
        if (choice.id == IDCANCEL) request.cancelId = IDCANCEL;
    if (!request.cancelId && request.choices.size() == 1) request.cancelId = IDOK;

    if (owner) owner = GetAncestor(owner, GA_ROOT);
    if (!owner) owner = GetActiveWindow();

    // The content is laid out in Init; the template only names the font.
    std::vector<WORD> data(sizeof(DLGTEMPLATE) / sizeof(WORD));
    DLGTEMPLATE frame = {};
    frame.style = DS_SETFONT | DS_MODALFRAME | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    frame.cx = 200;
    frame.cy = 100;
    memcpy(data.data(), &frame, sizeof(frame));
    data.push_back(0);      // no menu
    data.push_back(0);      // the dialog class
    data.push_back(0);      // the title is set in Init
    data.push_back(9);      // point size
    for (const wchar_t* face = L"Segoe UI"; ; ++face) {
        data.push_back(static_cast<WORD>(*face));
        if (!*face) break;
    }

    const INT_PTR result = DialogBoxIndirectParamA(GetModuleHandle(nullptr),
                                                   reinterpret_cast<LPCDLGTEMPLATEA>(data.data()), owner, Proc,
                                                   reinterpret_cast<LPARAM>(&request));
    if (request.font) DeleteObject(request.font);
    if (result <= 0)
        return MessageBoxA(owner, request.text.c_str(), request.caption.c_str(), type);
    return static_cast<int>(result);
}
