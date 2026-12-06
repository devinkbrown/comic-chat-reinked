// uiwindows.cpp: gives every window and dialog the client's look.
//
// A hook styles each dialog as it opens and each control as it is created:
// colours come from the palette in uitheme.cpp, push buttons are flat and
// rounded (the default one in the accent colour), check boxes and radio
// buttons are drawn to match, group boxes become section headings, tabs are
// flat with an accent underline, text boxes and lists are Windows 11 fields,
// combo boxes are drawn like buttons with a chevron, dialogs put their buttons
// on a footer band below a lighter content area, and pop-up menus are drawn
// the Windows 11 way. In dark mode scroll bars, lists, edits, tooltips and
// title bars are dark too. In high contrast Windows draws everything itself.
#include "stdafx.h"
#include "uitheme.h"

#include <commctrl.h>
#include <windowsx.h>
#include <uxtheme.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <gdiplus.h>
#include <memory>
#include <set>
#include <cmath>
#include <map>
#include <string.h>
#include <string>
#include <vector>

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")

namespace ui {
namespace {

const UINT_PTR kSubclassId = 0x7569;        // "ui"
const char kHotProp[] = "ui.hot";
const char kMessageBoxProp[] = "ui.msgbox";
const char kFieldProp[] = "ui.field";       // 1: a text box, 2: a list
const char kComboProp[] = "ui.combo";       // what the combo box last showed
const char kFooterProp[] = "ui.footer";     // 1 + where the band of buttons starts

// --- Dark mode for the parts Windows draws ---------------------------------
// uxtheme exports these by ordinal only, from Windows 10 1903 on.

struct DarkApi {
    int (WINAPI* setAppMode)(int) = nullptr;            // 135: SetPreferredAppMode
    BOOL (WINAPI* allowWindow)(HWND, BOOL) = nullptr;   // 133: AllowDarkModeForWindow
    void (WINAPI* flushMenus)() = nullptr;              // 136: FlushMenuThemes
    void (WINAPI* refresh)() = nullptr;                 // 104: RefreshImmersiveColorPolicyState
};

DWORD WindowsBuild()
{
    typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);
    OSVERSIONINFOW version = { sizeof(version) };
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
        if (auto get = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")))
            if (get(&version) == 0)
                return version.dwBuildNumber;
    return 0;
}

const DarkApi& Api()
{
    static DarkApi api;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        if (WindowsBuild() >= 18362)
            if (HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
                api.refresh = reinterpret_cast<void (WINAPI*)()>(GetProcAddress(ux, MAKEINTRESOURCEA(104)));
                api.allowWindow = reinterpret_cast<BOOL (WINAPI*)(HWND, BOOL)>(GetProcAddress(ux, MAKEINTRESOURCEA(133)));
                api.setAppMode = reinterpret_cast<int (WINAPI*)(int)>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
                api.flushMenus = reinterpret_cast<void (WINAPI*)()>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
            }
    }
    return api;
}

void ApplyAppMode()
{
    const DarkApi& api = Api();
    if (api.setAppMode) api.setAppMode(DarkMode() ? 2 /*ForceDark*/ : 3 /*ForceLight*/);
    if (api.refresh) api.refresh();
    if (api.flushMenus) api.flushMenus();
}

// --- Drawing helpers -------------------------------------------------------

int Scale(HWND hwnd, int value)
{
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    return MulDiv(value, dpi ? dpi : 96, 96);
}

std::string ClassOf(HWND hwnd)
{
    char name[64] = "";
    GetClassNameA(hwnd, name, sizeof(name));
    return name;
}

HFONT FontOf(HWND hwnd)
{
    HFONT font = reinterpret_cast<HFONT>(SendMessage(hwnd, WM_GETFONT, 0, 0));
    return font ? font : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
}

// The font in the interface typeface (UiFaceName), kept for the life of the program.
HFONT InUiFace(HFONT base);

// The font at another weight and size, kept for the life of the program.
HFONT Derived(HFONT base, int weight, int percent)
{
    static std::map<std::pair<HFONT, int>, HFONT> cache;
    const auto key = std::make_pair(base, weight * 1000 + percent);
    auto found = cache.find(key);
    if (found != cache.end()) return found->second;
    LOGFONTA font = {};
    GetObjectA(base, sizeof(font), &font);
    font.lfWeight = weight;
    font.lfHeight = MulDiv(font.lfHeight, percent, 100);
    HFONT made = CreateFontIndirectA(&font);
    cache[key] = made;
    return made;
}

// A brush Windows chose: a system colour, or the tab-page texture.
bool SystemBrush(HBRUSH brush)
{
    for (int i = 0; i <= COLOR_MENUBAR; ++i)
        if (brush == GetSysColorBrush(i)) return true;
    LOGBRUSH info = {};
    return GetObject(brush, sizeof(info), &info) && (info.lbStyle == BS_PATTERN || info.lbStyle == BS_DIBPATTERN ||
                                                     info.lbStyle == BS_DIBPATTERNPT);
}

// The brush the parent paints behind a control.
HBRUSH ParentBrush(HWND hwnd, HDC dc, UINT message = WM_CTLCOLORBTN)
{
    HWND parent = GetParent(hwnd);
    HBRUSH brush = parent ? reinterpret_cast<HBRUSH>(SendMessage(parent, message,
                                reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(hwnd))) : nullptr;
    return !brush || SystemBrush(brush) ? SysBrush(COLOR_BTNFACE) : brush;
}

bool FocusCues(HWND hwnd) { return !(SendMessage(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS); }
UINT PrefixFlag(HWND hwnd) { return (SendMessage(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEACCEL) ? DT_HIDEPREFIX : 0; }
bool Hot(HWND hwnd) { return GetPropA(hwnd, kHotProp) != nullptr; }

void TrackHover(HWND hwnd)
{
    if (Hot(hwnd)) return;
    SetPropA(hwnd, kHotProp, reinterpret_cast<HANDLE>(1));
    TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
    TrackMouseEvent(&track);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// --- Smooth shapes ---------------------------------------------------------
// Windows 11 draws its controls with anti-aliased curves; GDI's RoundRect and
// Ellipse have none, which is what made corners look stepped. GDI+ draws these.

bool Smooth()
{
    static const bool started = [] {
        static ULONG_PTR token = 0;
        Gdiplus::GdiplusStartupInput input;
        return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
    }();
    return started;
}

Gdiplus::Color Argb(COLORREF color, BYTE alpha = 255)
{
    return Gdiplus::Color(alpha, GetRValue(color), GetGValue(color), GetBValue(color));
}

// A rectangle with corners of this radius (a pill when it is half the height).
void RoundedPath(Gdiplus::GraphicsPath& path, Gdiplus::RectF r, float radius)
{
    radius = min(radius, min(r.Width, r.Height) / 2);
    if (radius <= 0.25f) { path.AddRectangle(r); return; }
    const float d = radius * 2;
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

// Fills and outlines (either may be CLR_INVALID) a rounded rectangle or an
// ellipse, with smooth edges. The outline lies inside the rectangle.
void Shape(HDC dc, const RECT& r, float radius, COLORREF fill, COLORREF border, float width = 1, bool ellipse = false)
{
    if (r.right <= r.left || r.bottom <= r.top) return;
    if (!Smooth()) {
        HGDIOBJ oldBrush = SelectObject(dc, fill == CLR_INVALID ? GetStockObject(NULL_BRUSH) : GetStockObject(DC_BRUSH));
        HGDIOBJ oldPen = SelectObject(dc, border == CLR_INVALID ? GetStockObject(NULL_PEN) : GetStockObject(DC_PEN));
        if (fill != CLR_INVALID) SetDCBrushColor(dc, fill);
        if (border != CLR_INVALID) SetDCPenColor(dc, border);
        if (ellipse) Ellipse(dc, r.left, r.top, r.right, r.bottom);
        else RoundRect(dc, r.left, r.top, r.right, r.bottom, int(radius * 2), int(radius * 2));
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        return;
    }
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    const Gdiplus::RectF outer(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top));
    if (fill != CLR_INVALID) {
        Gdiplus::SolidBrush brush(Argb(fill));
        if (ellipse) g.FillEllipse(&brush, outer);
        else {
            Gdiplus::GraphicsPath path;
            RoundedPath(path, outer, radius);
            g.FillPath(&brush, &path);
        }
    }
    if (border != CLR_INVALID && width > 0) {
        const float half = width / 2;
        const Gdiplus::RectF inner(outer.X + half, outer.Y + half, outer.Width - width, outer.Height - width);
        Gdiplus::Pen pen(Argb(border), width);
        if (ellipse) g.DrawEllipse(&pen, inner);
        else {
            Gdiplus::GraphicsPath path;
            RoundedPath(path, inner, max(0.0f, radius - half));
            g.DrawPath(&pen, &path);
        }
    }
}

void Box(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border)
{
    Shape(dc, r, float(radius), fill, border);
}

void Outline(HDC dc, const RECT& r, int radius, COLORREF color, float width = 1)
{
    Shape(dc, r, float(radius), CLR_INVALID, color, width);
}

void Disc(HDC dc, const RECT& r, COLORREF fill, COLORREF border)
{
    Shape(dc, r, 0, fill, border, 1, true);
}

// A line through these points, with round ends and joins.
void Stroke(HDC dc, const POINT* points, int count, COLORREF color, float width)
{
    if (!Smooth()) {
        LOGBRUSH brush = { BS_SOLID, color, 0 };
        HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, DWORD(width), &brush, 0, nullptr);
        HGDIOBJ old = SelectObject(dc, pen);
        Polyline(dc, points, count);
        SelectObject(dc, old);
        DeleteObject(pen);
        return;
    }
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::Pen pen(Argb(color), width);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    std::vector<Gdiplus::PointF> at;
    for (int i = 0; i < count; ++i) at.emplace_back(float(points[i].x), float(points[i].y));
    g.DrawLines(&pen, at.data(), count);
}

// A line along the bottom of a rounded rectangle, following its corners.
void Underline(HDC dc, const RECT& r, float radius, COLORREF color, int width)
{
    const RECT line = { r.left, r.bottom - width, r.right, r.bottom };
    if (!Smooth()) {
        HBRUSH brush = CreateSolidBrush(color);
        FillRect(dc, &line, brush);
        DeleteObject(brush);
        return;
    }
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::GraphicsPath path;
    RoundedPath(path, Gdiplus::RectF(float(r.left), float(r.top), float(r.right - r.left), float(r.bottom - r.top)), radius);
    g.SetClip(&path);
    Gdiplus::SolidBrush brush(Argb(color));
    g.FillRectangle(&brush, float(line.left), float(line.top), float(line.right - line.left), float(width));
}

// Solid brushes kept for the life of the program, one per use.
HBRUSH CachedBrush(int slot, COLORREF color)
{
    static HBRUSH brushes[4] = {};
    static COLORREF colors[4] = { CLR_INVALID, CLR_INVALID, CLR_INVALID, CLR_INVALID };
    if (!brushes[slot] || colors[slot] != color) {
        if (brushes[slot]) DeleteObject(brushes[slot]);
        brushes[slot] = CreateSolidBrush(color);
        colors[slot] = color;
    }
    return brushes[slot];
}

COLORREF BrushColor(HBRUSH brush, COLORREF fallback)
{
    LOGBRUSH info = {};
    return brush && GetObject(brush, sizeof(info), &info) && info.lbStyle == BS_SOLID ? info.lbColor : fallback;
}

void Line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color, int width = 1)
{
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

std::string TextOf(HWND hwnd)
{
    const int length = GetWindowTextLengthA(hwnd);
    std::string text(length + 1, '\0');
    GetWindowTextA(hwnd, &text[0], length + 1);
    text.resize(length);
    return text;
}

// Paints through a bitmap so a control never shows half-drawn.
template <class Paint>
void Buffered(HWND hwnd, HDC target, Paint paint)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bitmap);
    paint(dc, rc);
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

// --- Buttons ---------------------------------------------------------------

enum class ButtonKind { None, Push, Check, Radio, Group };

ButtonKind KindOf(HWND hwnd)
{
    const LONG style = GetWindowLong(hwnd, GWL_STYLE);
    switch (style & BS_TYPEMASK) {
    case BS_PUSHBUTTON:
    case BS_DEFPUSHBUTTON:  return ButtonKind::Push;
    case BS_CHECKBOX:
    case BS_AUTOCHECKBOX:
    case BS_3STATE:
    case BS_AUTO3STATE:     return (style & BS_PUSHLIKE) ? ButtonKind::Push : ButtonKind::Check;
    case BS_RADIOBUTTON:
    case BS_AUTORADIOBUTTON: return (style & BS_PUSHLIKE) ? ButtonKind::Push : ButtonKind::Radio;
    case BS_GROUPBOX:       return ButtonKind::Group;
    default:                return ButtonKind::None;
    }
}

void PaintPush(HWND hwnd, HDC dc, const RECT& rc)
{
    FillRect(dc, &rc, ParentBrush(hwnd, dc));
    const LONG style = GetWindowLong(hwnd, GWL_STYLE);
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool primary = (style & BS_TYPEMASK) == BS_DEFPUSHBUTTON;
    const LRESULT state = SendMessage(hwnd, BM_GETSTATE, 0, 0);
    const bool pressed = (state & BST_PUSHED) || (state & BST_CHECKED);
    const bool hot = Hot(hwnd);
    const bool focus = GetFocus() == hwnd && FocusCues(hwnd);
    const COLORREF face = Face(), white = RGB(255, 255, 255), black = RGB(0, 0, 0);

    COLORREF fill, border, text;
    if (!enabled) {
        fill = Mix(face, FaceText(), DarkMode() ? 5 : 3);
        border = Shadow();
        text = SysColor(COLOR_GRAYTEXT);
    } else if (primary) {
        fill = pressed ? Mix(Highlight(), black, 18) : hot ? Mix(Highlight(), white, 12) : Highlight();
        border = fill;
        text = HighlightText();
    } else {
        const COLORREF rest = DarkMode() ? Mix(face, white, 9) : white;
        fill = pressed ? Mix(rest, FaceText(), 14) : hot ? Mix(rest, FaceText(), 6) : rest;
        border = DarkMode() ? Mix(face, white, 20) : Shadow();
        text = FaceText();
    }
    const int radius = Scale(hwnd, 4);
    Box(dc, rc, radius, fill, focus && !primary ? Highlight() : border);
    if (focus) {
        RECT ring = rc;
        InflateRect(&ring, -Scale(hwnd, 2), -Scale(hwnd, 2));
        Outline(dc, ring, radius - 1, primary ? Mix(fill, white, 60) : Highlight());
    }

    // A picture instead of words.
    if (style & (BS_ICON | BS_BITMAP)) {
        const bool icon = (style & BS_ICON) != 0;
        HANDLE image = reinterpret_cast<HANDLE>(SendMessage(hwnd, BM_GETIMAGE, icon ? IMAGE_ICON : IMAGE_BITMAP, 0));
        if (image) {
            int w = 16, h = 16;
            if (icon) {
                ICONINFO info = {};
                if (GetIconInfo(static_cast<HICON>(image), &info)) {
                    BITMAP bm = {};
                    GetObject(info.hbmColor ? info.hbmColor : info.hbmMask, sizeof(bm), &bm);
                    w = bm.bmWidth;
                    h = info.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
                    if (info.hbmColor) DeleteObject(info.hbmColor);
                    if (info.hbmMask) DeleteObject(info.hbmMask);
                }
            } else {
                BITMAP bm = {};
                GetObject(image, sizeof(bm), &bm);
                w = bm.bmWidth;
                h = bm.bmHeight;
            }
            const int x = (rc.left + rc.right - w) / 2, y = (rc.top + rc.bottom - h) / 2;
            if (icon && !enabled)
                DrawDisabledIcon(dc, static_cast<HICON>(image), x, y, w, h);
            else
                DrawState(dc, nullptr, nullptr, reinterpret_cast<LPARAM>(image), 0, x, y, w, h,
                          (icon ? DST_ICON : DST_BITMAP) | (enabled ? 0 : DSS_DISABLED));
            return;
        }
    }

    HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    RECT area = rc;
    InflateRect(&area, -Scale(hwnd, 4), 0);
    std::string label = TextOf(hwnd);
    UINT flags = DT_CENTER | PrefixFlag(hwnd);
    if (style & BS_MULTILINE) {
        RECT measure = area;
        DrawTextA(dc, label.c_str(), -1, &measure, flags | DT_WORDBREAK | DT_CALCRECT);
        OffsetRect(&area, 0, ((area.bottom - area.top) - (measure.bottom - measure.top)) / 2);
        DrawTextA(dc, label.c_str(), -1, &area, flags | DT_WORDBREAK);
    } else {
        DrawTextA(dc, label.c_str(), -1, &area, flags | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    SelectObject(dc, oldFont);
}

void PaintCheck(HWND hwnd, HDC dc, const RECT& rc, bool radio)
{
    FillRect(dc, &rc, ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC));
    const LONG style = GetWindowLong(hwnd, GWL_STYLE);
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const LRESULT check = SendMessage(hwnd, BM_GETCHECK, 0, 0);
    const bool pressed = (SendMessage(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
    const bool hot = Hot(hwnd);
    const bool on = check == BST_CHECKED || check == BST_INDETERMINATE;
    const COLORREF white = RGB(255, 255, 255), black = RGB(0, 0, 0);

    HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
    TEXTMETRIC metrics = {};
    GetTextMetrics(dc, &metrics);
    const int size = min(static_cast<int>(rc.bottom - rc.top), max(Scale(hwnd, 13), static_cast<int>(metrics.tmHeight) - Scale(hwnd, 2)));
    const bool boxRight = (style & BS_LEFTTEXT) != 0;
    int top;
    if ((style & BS_VCENTER) == BS_TOP)
        top = rc.top + max(0, (static_cast<int>(metrics.tmHeight) - size) / 2);
    else if ((style & BS_VCENTER) == BS_BOTTOM)
        top = rc.bottom - size;
    else
        top = (rc.top + rc.bottom - size) / 2;
    RECT box = { boxRight ? rc.right - size : rc.left, top, 0, top + size };
    box.right = box.left + size;

    COLORREF fill, border;
    if (on) {
        fill = !enabled ? Mix(Face(), SysColor(COLOR_GRAYTEXT), 45)
             : pressed ? Mix(Highlight(), black, 15) : hot ? Mix(Highlight(), white, 12) : Highlight();
        border = fill;
    } else {
        fill = !enabled ? Face() : pressed ? Mix(Window(), FaceText(), 12) : hot ? Mix(Window(), FaceText(), 5) : Window();
        border = !enabled ? Shadow() : hot ? Highlight() : Mix(FaceText(), Face(), 45);
    }
    if (radio) {
        Disc(dc, box, fill, border);
        if (check == BST_CHECKED) {
            // Windows 11's dot grows a little under the mouse.
            const int inset = size * (hot && !pressed ? 26 : 30) / 100;
            const RECT dot = { box.left + inset, box.top + inset, box.right - inset, box.bottom - inset };
            Disc(dc, dot, white, CLR_INVALID);
        }
    } else {
        Box(dc, box, Scale(hwnd, 3), fill, border);
        if (check == BST_CHECKED) {
            POINT mark[] = { { box.left + size * 24 / 100, box.top + size * 52 / 100 },
                             { box.left + size * 43 / 100, box.top + size * 70 / 100 },
                             { box.left + size * 77 / 100, box.top + size * 32 / 100 } };
            Stroke(dc, mark, 3, white, float(max(2, Scale(hwnd, 2)) * 0.8f));
        } else if (check == BST_INDETERMINATE) {
            Line(dc, box.left + size / 4, (box.top + box.bottom) / 2, box.right - size / 4, (box.top + box.bottom) / 2,
                 white, max(2, Scale(hwnd, 2)));
        }
    }

    RECT text = rc;
    const int gap = Scale(hwnd, 6);
    if (boxRight) text.right = box.left - gap;
    else text.left = box.right + gap;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, enabled ? FaceText() : SysColor(COLOR_GRAYTEXT));
    std::string label = TextOf(hwnd);
    UINT flags = PrefixFlag(hwnd) | (boxRight ? DT_RIGHT : DT_LEFT);
    RECT drawn = text;
    if (style & BS_MULTILINE) {
        RECT measure = text;
        DrawTextA(dc, label.c_str(), -1, &measure, flags | DT_WORDBREAK | DT_CALCRECT);
        if ((style & BS_VCENTER) != BS_TOP)
            OffsetRect(&text, 0, ((text.bottom - text.top) - (measure.bottom - measure.top)) / 2);
        DrawTextA(dc, label.c_str(), -1, &text, flags | DT_WORDBREAK);
        drawn = measure;
        OffsetRect(&drawn, 0, text.top - measure.top);
    } else {
        DrawTextA(dc, label.c_str(), -1, &text, flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        RECT measure = text;
        DrawTextA(dc, label.c_str(), -1, &measure, flags | DT_SINGLELINE | DT_CALCRECT);
        drawn = text;
        drawn.right = min(text.right, drawn.left + (measure.right - measure.left));
        drawn.top = (text.top + text.bottom - (measure.bottom - measure.top)) / 2;
        drawn.bottom = drawn.top + (measure.bottom - measure.top);
    }
    if (GetFocus() == hwnd && FocusCues(hwnd) && !label.empty()) {
        InflateRect(&drawn, Scale(hwnd, 2), 0);
        Outline(dc, drawn, Scale(hwnd, 2), Highlight());
    }
    SelectObject(dc, oldFont);
}

// A group box is a section heading: its label in semibold and a hairline.
void PaintGroup(HWND hwnd, HDC dc)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    HFONT font = Derived(FontOf(hwnd), FW_SEMIBOLD, 100);
    HGDIOBJ oldFont = SelectObject(dc, font);
    TEXTMETRIC metrics = {};
    GetTextMetrics(dc, &metrics);
    RECT strip = { 0, 0, rc.right, metrics.tmHeight + 1 };
    HBRUSH background = ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC);
    FillRect(dc, &strip, background);
    // A dialog with its own colours (About, on its illustration) keeps them.
    const bool ownColours = background != SysBrush(COLOR_BTNFACE) && background != SysBrush(COLOR_WINDOW);
    const COLORREF ownText = GetTextColor(dc);
    std::string label = TextOf(hwnd);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, !IsWindowEnabled(hwnd) ? SysColor(COLOR_GRAYTEXT) : ownColours ? ownText : FaceText());
    RECT text = strip;
    DrawTextA(dc, label.c_str(), -1, &text, DT_SINGLELINE | DT_LEFT | DT_VCENTER | PrefixFlag(hwnd));
    RECT measure = strip;
    DrawTextA(dc, label.c_str(), -1, &measure, DT_SINGLELINE | DT_CALCRECT | PrefixFlag(hwnd));
    const int from = label.empty() ? 0 : measure.right + Scale(hwnd, 8);
    const int y = strip.bottom / 2;
    if (from < rc.right)
        Line(dc, from, y, rc.right, y, Shadow());
    SelectObject(dc, oldFont);
}

void PaintButton(HWND hwnd, HDC target)
{
    switch (KindOf(hwnd)) {
    case ButtonKind::Group:
        PaintGroup(hwnd, target);
        break;
    case ButtonKind::Push:
        Buffered(hwnd, target, [hwnd](HDC dc, const RECT& rc) { PaintPush(hwnd, dc, rc); });
        break;
    case ButtonKind::Check:
    case ButtonKind::Radio: {
        const bool radio = KindOf(hwnd) == ButtonKind::Radio;
        Buffered(hwnd, target, [hwnd, radio](HDC dc, const RECT& rc) { PaintCheck(hwnd, dc, rc, radio); });
        break;
    }
    default:
        break;
    }
}

// The button draws straight to the screen when its state changes; these are
// the messages after which we draw over it again.
bool ButtonRedrawsOn(UINT message)
{
    switch (message) {
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case WM_SETTEXT:
    case BM_SETCHECK: case BM_SETSTATE: case BM_SETSTYLE: case BM_CLICK:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case WM_MOUSEMOVE:
    case WM_KEYDOWN: case WM_KEYUP: case WM_CAPTURECHANGED: case WM_UPDATEUISTATE:
    case WM_SYSCOLORCHANGE:
        return true;
    default:
        return false;
    }
}

LRESULT CALLBACK ButtonProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (HighContrast() || KindOf(hwnd) == ButtonKind::None)
        return DefSubclassProc(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kHotProp);
        RemoveWindowSubclass(hwnd, ButtonProc, id);
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        PaintButton(hwnd, dc);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_PRINTCLIENT:
        PaintButton(hwnd, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_MOUSEMOVE:
        TrackHover(hwnd);
        break;
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, kHotProp);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    if (!ButtonRedrawsOn(message))
        return DefSubclassProc(hwnd, message, wParam, lParam);
    const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (IsWindow(hwnd) && IsWindowVisible(hwnd)) {
        HDC dc = GetDC(hwnd);
        PaintButton(hwnd, dc);
        ReleaseDC(hwnd, dc);
    }
    return result;
}

// --- Etched lines ----------------------------------------------------------

LRESULT CALLBACK EtchedProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, EtchedProc, id);
        break;
    case WM_PAINT:
        if (!HighContrast()) {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hwnd, &paint);
            RECT rc;
            GetClientRect(hwnd, &rc);
            const LONG type = GetWindowLong(hwnd, GWL_STYLE) & SS_TYPEMASK;
            FillRect(dc, &rc, ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC));
            if (type == SS_ETCHEDVERT)
                Line(dc, rc.left, rc.top, rc.left, rc.bottom, Shadow());
            else if (type == SS_ETCHEDHORZ)
                Line(dc, rc.left, rc.top, rc.right, rc.top, Shadow());
            else
                Box(dc, rc, 0, Face(), Shadow());
            EndPaint(hwnd, &paint);
            return 0;
        }
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Disabled labels -------------------------------------------------------
// Windows embosses disabled text, which smears on a dark face; ours is flat.

LRESULT CALLBACK LabelProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, LabelProc, id);
        break;
    case WM_ENABLE:
        InvalidateRect(hwnd, nullptr, TRUE);
        break;
    case WM_PAINT:
        if (!IsWindowEnabled(hwnd) && !HighContrast()) {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hwnd, &paint);
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect(dc, &rc, ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC));
            const LONG style = GetWindowLong(hwnd, GWL_STYLE);
            const LONG type = style & SS_TYPEMASK;
            UINT flags = DT_EXPANDTABS | PrefixFlag(hwnd);
            if (type == SS_CENTER) flags |= DT_CENTER | DT_WORDBREAK;
            else if (type == SS_RIGHT) flags |= DT_RIGHT | DT_WORDBREAK;
            else if (type == SS_LEFT) flags |= DT_WORDBREAK;
            else flags |= DT_SINGLELINE;
            if (style & SS_NOPREFIX) flags |= DT_NOPREFIX;
            if (style & SS_CENTERIMAGE) flags = (flags & ~DT_WORDBREAK) | DT_SINGLELINE | DT_VCENTER;
            HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, SysColor(COLOR_GRAYTEXT));
            DrawTextA(dc, TextOf(hwnd).c_str(), -1, &rc, flags);
            SelectObject(dc, oldFont);
            EndPaint(hwnd, &paint);
            return 0;
        }
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- List headers ----------------------------------------------------------

void PaintHeader(HWND hwnd, HDC dc, const RECT& rc)
{
    FillRect(dc, &rc, SysBrush(COLOR_BTNFACE));
    Line(dc, rc.left, rc.bottom - 1, rc.right, rc.bottom - 1, Shadow());
    HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
    SetBkMode(dc, TRANSPARENT);
    const int hot = static_cast<int>(reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp))) - 1;
    const int pad = Scale(hwnd, 6);
    const int count = Header_GetItemCount(hwnd);
    for (int i = 0; i < count; ++i) {
        RECT item;
        if (!Header_GetItemRect(hwnd, i, &item)) continue;
        char text[256] = "";
        HDITEMA info = {};
        info.mask = HDI_TEXT | HDI_FORMAT;
        info.pszText = text;
        info.cchTextMax = sizeof(text);
        SendMessageA(hwnd, HDM_GETITEMA, i, reinterpret_cast<LPARAM>(&info));
        if (i == hot) {
            RECT hover = { item.left, item.top, item.right, item.bottom - 1 };
            FillRect(dc, &hover, SysBrush(COLOR_3DLIGHT));
        }
        RECT label = { item.left + pad, item.top, item.right - pad, item.bottom - 1 };
        UINT align = DT_LEFT;
        if ((info.fmt & HDF_JUSTIFYMASK) == HDF_RIGHT) align = DT_RIGHT;
        else if ((info.fmt & HDF_JUSTIFYMASK) == HDF_CENTER) align = DT_CENTER;
        if (info.fmt & (HDF_SORTUP | HDF_SORTDOWN)) {
            // A small arrow at the right shows the sort order.
            const int size = Scale(hwnd, 4), x = label.right - size, y = (item.top + item.bottom) / 2;
            const int dir = (info.fmt & HDF_SORTUP) ? -1 : 1;
            POINT arrow[3] = { { x - size, y - dir * size / 2 }, { x + size, y - dir * size / 2 }, { x, y + dir * size / 2 } };
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
            HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
            SetDCBrushColor(dc, SysColor(COLOR_GRAYTEXT));
            SetDCPenColor(dc, SysColor(COLOR_GRAYTEXT));
            Polygon(dc, arrow, 3);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            label.right -= size * 3;
        }
        SetTextColor(dc, IsWindowEnabled(hwnd) ? FaceText() : SysColor(COLOR_GRAYTEXT));
        DrawTextA(dc, text, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | align);
        if (item.right - 1 > rc.left)
            Line(dc, item.right - 1, item.top + Scale(hwnd, 4), item.right - 1, item.bottom - Scale(hwnd, 4), Shadow());
    }
    SelectObject(dc, oldFont);
}

LRESULT CALLBACK HeaderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (HighContrast())
        return DefSubclassProc(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kHotProp);
        RemoveWindowSubclass(hwnd, HeaderProc, id);
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        Buffered(hwnd, dc, [hwnd](HDC buffer, const RECT& rc) { PaintHeader(hwnd, buffer, rc); });
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        PaintHeader(hwnd, reinterpret_cast<HDC>(wParam), rc);
        return 0;
    }
    case WM_MOUSEMOVE: {
        HDHITTESTINFO hit = {};
        hit.pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        const int index = static_cast<int>(SendMessage(hwnd, HDM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit))) + 1;
        if (reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp)) != index) {
            SetPropA(hwnd, kHotProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(index)));
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, kHotProp);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Spin buttons ----------------------------------------------------------

void Chevron(HDC dc, const RECT& r, bool up, COLORREF color, int size)
{
    const int x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2, d = up ? -1 : 1;
    POINT points[3] = { { x - size, y - d * size / 2 }, { x + size, y - d * size / 2 }, { x, y + d * (size + 1) / 2 } };
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, color);
    SetDCPenColor(dc, color);
    Polygon(dc, points, 3);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
}

void PaintSpin(HWND hwnd, HDC dc, const RECT& rc)
{
    const bool horizontal = (GetWindowLong(hwnd, GWL_STYLE) & UDS_HORZ) != 0;
    const int hot = static_cast<int>(reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp))) - 1;
    const bool pressed = (GetKeyState(VK_LBUTTON) & 0x8000) != 0 && GetCapture() == hwnd;
    RECT halves[2] = { rc, rc };
    if (horizontal) halves[0].right = halves[1].left = (rc.left + rc.right) / 2;
    else halves[0].bottom = halves[1].top = (rc.top + rc.bottom) / 2;
    const COLORREF arrow = IsWindowEnabled(hwnd) ? FaceText() : SysColor(COLOR_GRAYTEXT);
    for (int i = 0; i < 2; ++i) {
        COLORREF fill = Face();
        if (i == hot) fill = pressed ? Mix(Face(), FaceText(), 22) : Mix(Face(), FaceText(), 10);
        Box(dc, halves[i], 0, fill, Shadow());
        const int size = max(2, static_cast<int>(min(halves[i].right - halves[i].left, halves[i].bottom - halves[i].top) / 4));
        if (horizontal) {
            // Left and right: draw the chevron turned on its side.
            const int x = (halves[i].left + halves[i].right) / 2, y = (halves[i].top + halves[i].bottom) / 2, d = i == 0 ? -1 : 1;
            POINT points[3] = { { x - d * size / 2, y - size }, { x - d * size / 2, y + size }, { x + d * (size + 1) / 2, y } };
            HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
            HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
            SetDCBrushColor(dc, arrow);
            SetDCPenColor(dc, arrow);
            Polygon(dc, points, 3);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
        } else {
            Chevron(dc, halves[i], i == 0, arrow, size);
        }
    }
}

LRESULT CALLBACK SpinProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (HighContrast())
        return DefSubclassProc(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kHotProp);
        RemoveWindowSubclass(hwnd, SpinProc, id);
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        Buffered(hwnd, dc, [hwnd](HDC buffer, const RECT& rc) { PaintSpin(hwnd, buffer, rc); });
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_MOUSEMOVE: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        const bool horizontal = (GetWindowLong(hwnd, GWL_STYLE) & UDS_HORZ) != 0;
        const int index = (horizontal ? GET_X_LPARAM(lParam) >= (rc.left + rc.right) / 2
                                      : GET_Y_LPARAM(lParam) >= (rc.top + rc.bottom) / 2) ? 2 : 1;
        if (reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp)) != index) {
            SetPropA(hwnd, kHotProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(index)));
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, kHotProp);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_ENABLE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Owner-drawn lists of the Windows font dialog --------------------------
// The font, style, size and colour lists are drawn by Windows in its own
// colours; in dark mode the dialog draws them instead.

bool FontDialogList(HWND dialog, UINT id)
{
    return id >= 1136 && id <= 1140 && GetDlgItem(dialog, 1136) && GetDlgItem(dialog, 1137) && GetDlgItem(dialog, 1138);
}

void DrawFontDialogItem(const DRAWITEMSTRUCT& item)
{
    HDC dc = item.hDC;
    RECT rc = item.rcItem;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    FillRect(dc, &rc, SysBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    if (item.itemID == static_cast<UINT>(-1)) return;
    const bool list = item.CtlType == ODT_LISTBOX;
    const UINT getLength = list ? LB_GETTEXTLEN : CB_GETLBTEXTLEN, getText = list ? LB_GETTEXT : CB_GETLBTEXT;
    const LRESULT length = SendMessageA(item.hwndItem, getLength, item.itemID, 0);
    std::string text(length > 0 ? length + 1 : 1, '\0');
    if (length > 0) SendMessageA(item.hwndItem, getText, item.itemID, reinterpret_cast<LPARAM>(&text[0]));
    text.resize(strlen(text.c_str()));
    RECT label = rc;
    label.left += Scale(item.hwndItem, 3);
    if (item.CtlID == 1139) {
        // The colour list: a swatch before the name.
        const int h = rc.bottom - rc.top - Scale(item.hwndItem, 4);
        RECT swatch = { label.left, rc.top + Scale(item.hwndItem, 2), label.left + h * 2, rc.top + Scale(item.hwndItem, 2) + h };
        Box(dc, swatch, 0, static_cast<COLORREF>(item.itemData) & 0xFFFFFF, Shadow());
        label.left = swatch.right + Scale(item.hwndItem, 5);
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, selected ? HighlightText() : WindowText());
    DrawTextA(dc, text.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT))
        DrawFocusRect(dc, &rc);
}

// --- Tabs ------------------------------------------------------------------

void PaintTabs(HWND hwnd, HDC dc, const RECT& rc)
{
    HBRUSH back = ParentBrush(hwnd, dc, WM_CTLCOLORDLG);
    FillRect(dc, &rc, back);
    const int count = TabCtrl_GetItemCount(hwnd);
    const int selected = TabCtrl_GetCurSel(hwnd);
    const int hot = static_cast<int>(reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp))) - 1;
    HIMAGELIST images = TabCtrl_GetImageList(hwnd);
    HFONT font = FontOf(hwnd);
    const int pad = Scale(hwnd, 8);

    int stripBottom = 0;
    for (int i = 0; i < count; ++i) {
        RECT item;
        if (TabCtrl_GetItemRect(hwnd, i, &item)) stripBottom = max(stripBottom, static_cast<int>(item.bottom));
    }
    if (count)
        Line(dc, rc.left, stripBottom - 1, rc.right, stripBottom - 1, Shadow());

    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < count; ++i) {
        RECT item;
        if (!TabCtrl_GetItemRect(hwnd, i, &item)) continue;
        char text[256] = "";
        TCITEMA tab = {};
        tab.mask = TCIF_TEXT | TCIF_IMAGE;
        tab.pszText = text;
        tab.cchTextMax = sizeof(text);
        SendMessageA(hwnd, TCM_GETITEMA, i, reinterpret_cast<LPARAM>(&tab));
        const bool isSelected = i == selected;
        if (i == hot && !isSelected) {
            RECT hover = item;
            InflateRect(&hover, -1, -Scale(hwnd, 2));
            Box(dc, hover, Scale(hwnd, 4), Mix(Face(), FaceText(), 7), Mix(Face(), FaceText(), 7));
        }
        HGDIOBJ oldFont = SelectObject(dc, font);
        RECT measure = { 0, 0, 0, 0 };
        DrawTextA(dc, text, -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        int iconW = 0, iconH = 0;
        const bool icon = images && tab.iImage >= 0;
        if (icon) ImageList_GetIconSize(images, &iconW, &iconH);
        const int gap = icon && text[0] ? Scale(hwnd, 4) : 0;
        const int width = iconW + gap + (measure.right - measure.left);
        RECT content = item;
        content.left = max(static_cast<int>(item.left) + pad / 2, (item.left + item.right - width) / 2);
        if (icon) {
            ImageList_Draw(images, tab.iImage, dc, content.left, (item.top + item.bottom - iconH) / 2, ILD_TRANSPARENT);
            content.left += iconW + gap;
        }
        const bool filled = Settings().tabs == TabStyle::Filled;
        if (filled && isSelected) {
            // Filled tabs: the selected one is an accent-coloured pill.
            RECT pill = item;
            InflateRect(&pill, -1, -Scale(hwnd, 2));
            pill.bottom = min(pill.bottom, static_cast<LONG>(stripBottom - Scale(hwnd, 3)));
            Box(dc, pill, Scale(hwnd, 5), Highlight(), Highlight());
            if (icon)
                ImageList_Draw(images, tab.iImage, dc, content.left - iconW - gap, (item.top + item.bottom - iconH) / 2, ILD_TRANSPARENT);
        }
        SetTextColor(dc, filled && isSelected ? HighlightText() : isSelected ? FaceText() : Mix(FaceText(), Face(), 30));
        DrawTextA(dc, text, -1, &content, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, oldFont);
        if (isSelected && !filled) {
            RECT bar = { item.left + pad / 2, stripBottom - Scale(hwnd, 3), item.right - pad / 2, stripBottom - 1 };
            Box(dc, bar, Scale(hwnd, 1), Highlight(), Highlight());
            if (GetFocus() == hwnd && FocusCues(hwnd)) {
                RECT ring = item;
                InflateRect(&ring, -1, -Scale(hwnd, 2));
                Outline(dc, ring, Scale(hwnd, 3), Highlight());
            }
        }
    }
}

LRESULT CALLBACK TabProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (HighContrast())
        return DefSubclassProc(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kHotProp);
        RemoveWindowSubclass(hwnd, TabProc, id);
        break;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        Buffered(hwnd, dc, [hwnd](HDC buffer, const RECT& rc) { PaintTabs(hwnd, buffer, rc); });
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_PRINTCLIENT: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        PaintTabs(hwnd, reinterpret_cast<HDC>(wParam), rc);
        return 0;
    }
    case WM_MOUSEMOVE: {
        TCHITTESTINFO hit = { { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) }, 0 };
        const int index = TabCtrl_HitTest(hwnd, &hit) + 1;
        if (reinterpret_cast<INT_PTR>(GetPropA(hwnd, kHotProp)) != index) {
            SetPropA(hwnd, kHotProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(index)));
            TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&track);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, kHotProp);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Status bar ------------------------------------------------------------

void PaintStatus(HWND hwnd, HDC dc, const RECT& rc)
{
    FillRect(dc, &rc, SysBrush(COLOR_BTNFACE));
    Line(dc, rc.left, rc.top, rc.right, rc.top, Shadow());
    HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, FaceText());
    const bool simple = SendMessage(hwnd, SB_ISSIMPLE, 0, 0) != 0;
    const int parts = simple ? 1 : static_cast<int>(SendMessage(hwnd, SB_GETPARTS, 0, 0));
    const int pad = Scale(hwnd, 6);
    for (int i = 0; i < parts; ++i) {
        const int index = simple ? SB_SIMPLEID : i;
        RECT part = rc;
        if (!simple) SendMessage(hwnd, SB_GETRECT, i, reinterpret_cast<LPARAM>(&part));
        const LRESULT info = SendMessageA(hwnd, SB_GETTEXTLENGTHA, index, 0);
        if (HIWORD(info) & SBT_OWNERDRAW) continue;
        std::string text(LOWORD(info) + 1, '\0');
        SendMessageA(hwnd, SB_GETTEXTA, index, reinterpret_cast<LPARAM>(&text[0]));
        text.resize(LOWORD(info));
        InflateRect(&part, -pad, 0);
        // Tabs split a pane into left, centred and right-aligned text.
        const UINT align[] = { DT_LEFT, DT_CENTER, DT_RIGHT };
        size_t start = 0;
        for (int piece = 0; piece < 3 && start <= text.size(); ++piece) {
            const size_t tab = text.find('\t', start);
            const std::string chunk = text.substr(start, tab == std::string::npos ? std::string::npos : tab - start);
            DrawTextA(dc, chunk.c_str(), -1, &part, align[piece] | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
    }
    SelectObject(dc, oldFont);
}

LRESULT CALLBACK StatusProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, StatusProc, id);
    if (HighContrast())
        return DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_ERASEBKGND)
        return TRUE;
    if (message == WM_NCPAINT) {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        RECT window, client;
        GetWindowRect(hwnd, &window);
        GetClientRect(hwnd, &client);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
        OffsetRect(&client, -window.left, -window.top);
        OffsetRect(&window, -window.left, -window.top);
        HDC dc = GetWindowDC(hwnd);
        ExcludeClipRect(dc, client.left, client.top, client.right, client.bottom);
        FillRect(dc, &window, SysBrush(COLOR_BTNFACE));
        Line(dc, window.left, window.top, window.right, window.top, Shadow());
        ReleaseDC(hwnd, dc);
        return result;
    }
    if (message == WM_PAINT) {
        // Let the bar (and MFC) bring the panes up to date, then draw over it.
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        HDC dc = GetDC(hwnd);
        Buffered(hwnd, dc, [hwnd](HDC buffer, const RECT& rc) { PaintStatus(hwnd, buffer, rc); });
        ReleaseDC(hwnd, dc);
        return result;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// --- Borders ---------------------------------------------------------------

int BorderWidth(HWND hwnd)
{
    const LONG style = GetWindowLong(hwnd, GWL_STYLE), ex = GetWindowLong(hwnd, GWL_EXSTYLE);
    int width = 0;
    if (ex & WS_EX_CLIENTEDGE) width += GetSystemMetrics(SM_CXEDGE);
    if (ex & WS_EX_STATICEDGE) width += GetSystemMetrics(SM_CXBORDER);
    if (ex & WS_EX_WINDOWEDGE) width += GetSystemMetrics(SM_CXEDGE);
    if (style & WS_BORDER) width += GetSystemMetrics(SM_CXBORDER);
    return width;
}

// Draws over the border (and any other non-client edge) after Windows.
void PaintFrame(HWND hwnd, int border, COLORREF line, COLORREF fill)
{
    if (border <= 0) return;
    HDC dc = GetWindowDC(hwnd);
    RECT rc;
    GetWindowRect(hwnd, &rc);
    OffsetRect(&rc, -rc.left, -rc.top);
    for (int i = 0; i < border; ++i) {
        HBRUSH brush = CreateSolidBrush(i == 0 ? line : fill);
        FrameRect(dc, &rc, brush);
        DeleteObject(brush);
        InflateRect(&rc, -1, -1);
    }
    ReleaseDC(hwnd, dc);
}

LRESULT CALLBACK BorderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    if (message == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, BorderProc, id);
    const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (message == WM_NCPAINT && !HighContrast())
        PaintFrame(hwnd, BorderWidth(hwnd), Shadow(), Window());
    return result;
}

bool InDialog(HWND hwnd);

// --- Fields ----------------------------------------------------------------
// Text boxes and lists in dialogs get Windows 11's field: a rounded frame on
// the control's own border, with a darker bottom edge on text boxes that
// becomes an accent-coloured underline while you type in one.

// The colour a field fills itself with.
COLORREF FieldFill(HWND hwnd)
{
    UINT message = WM_CTLCOLOREDIT;
    const std::string cls = ClassOf(hwnd);
    if (!_stricmp(cls.c_str(), "Edit")) {
        if (!IsWindowEnabled(hwnd) || (GetWindowLong(hwnd, GWL_STYLE) & ES_READONLY)) message = WM_CTLCOLORSTATIC;
    } else if (!_stricmp(cls.c_str(), "ListBox")) {
        message = WM_CTLCOLORLISTBOX;
    } else {
        return Window();    // list views, trees and rich text are given the window colour
    }
    HWND parent = GetParent(hwnd);
    HDC dc = GetDC(hwnd);
    HBRUSH brush = parent ? reinterpret_cast<HBRUSH>(SendMessage(parent, message, reinterpret_cast<WPARAM>(dc),
                                                                 reinterpret_cast<LPARAM>(hwnd))) : nullptr;
    ReleaseDC(hwnd, dc);
    if (!brush || SystemBrush(brush)) return message == WM_CTLCOLORSTATIC ? Face() : Window();
    return BrushColor(brush, Window());
}

void PaintField(HWND hwnd)
{
    const int border = BorderWidth(hwnd);
    if (border <= 0 || HighContrast()) return;
    RECT window;
    GetWindowRect(hwnd, &window);
    const int w = window.right - window.left, h = window.bottom - window.top;
    if (w <= 2 * border || h <= 2 * border) return;
    HDC target = GetWindowDC(hwnd);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, w, h);
    HGDIOBJ old = SelectObject(dc, bitmap);
    const RECT rc = { 0, 0, w, h };
    FillRect(dc, &rc, ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC));
    const COLORREF fill = FieldFill(hwnd), ink = WindowText();
    const bool text = GetPropA(hwnd, kFieldProp) == reinterpret_cast<HANDLE>(1);
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool focus = text && enabled && GetFocus() == hwnd;
    const int radius = min(Scale(hwnd, 4), border * 2 + 1);
    Box(dc, rc, radius, fill, Mix(fill, ink, enabled ? (DarkMode() ? 16 : 12) : 8));
    if (text && enabled)
        Underline(dc, rc, float(radius), focus ? Highlight() : Mix(fill, ink, DarkMode() ? 48 : 52), focus ? min(2, border) : 1);
    // Only the frame: the control draws its inside and its scroll bars.
    ExcludeClipRect(target, border, border, w - border, h - border);
    BitBlt(target, 0, 0, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(hwnd, target);
}

// A little room between a text box's frame and its text.
void PadText(HWND hwnd)
{
    if (GetPropA(hwnd, kFieldProp) != reinterpret_cast<HANDLE>(1)) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    if (rc.right < Scale(hwnd, 60)) return;     // a short number box needs all its width
    const int pad = Scale(hwnd, 3);
    SendMessage(hwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
}

LRESULT CALLBACK FieldProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kFieldProp);
        RemoveWindowSubclass(hwnd, FieldProc, id);
        break;
    case WM_NCPAINT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        PaintField(hwnd);
        return result;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE:
    case WM_STYLECHANGED:
    case EM_SETREADONLY: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (IsWindowVisible(hwnd)) PaintField(hwnd);
        return result;
    }
    case WM_SETFONT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        PadText(hwnd);
        return result;
    }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void MakeField(HWND hwnd, int kind)
{
    if (!InDialog(hwnd) || BorderWidth(hwnd) <= 0) return;
    if (HWND parent = GetParent(hwnd))
        if (!_stricmp(ClassOf(parent).c_str(), "ComboBox")) return;
    SetPropA(hwnd, kFieldProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(kind)));
    SetWindowSubclass(hwnd, FieldProc, kSubclassId + 3, 0);
    PadText(hwnd);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// --- Combo boxes -----------------------------------------------------------
// A pick-from-the-list combo box looks like a button with a chevron, as in
// Windows 11; one you can type in looks like a text box with a chevron.

bool PaintsCombo(HWND hwnd)
{
    const LONG style = GetWindowLong(hwnd, GWL_STYLE);
    const LONG type = style & 3;
    return !HighContrast() && (type == CBS_DROPDOWN || type == CBS_DROPDOWNLIST) &&
           !(style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE));
}

bool FocusWithin(HWND hwnd)
{
    HWND focus = GetFocus();
    return focus && (focus == hwnd || IsChild(hwnd, focus));
}

void PaintCombo(HWND hwnd, HDC dc, const RECT& rc)
{
    FillRect(dc, &rc, ParentBrush(hwnd, dc, WM_CTLCOLORSTATIC));
    const bool editable = (GetWindowLong(hwnd, GWL_STYLE) & 3) == CBS_DROPDOWN;
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool focused = FocusWithin(hwnd);
    const bool dropped = SendMessage(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
    const COLORREF face = Face(), white = RGB(255, 255, 255);
    COLORREF fill, border, text;
    if (!enabled) {
        fill = Mix(face, FaceText(), DarkMode() ? 5 : 3);
        border = Shadow();
        text = SysColor(COLOR_GRAYTEXT);
    } else if (editable) {
        fill = Window();
        border = Mix(fill, WindowText(), DarkMode() ? 16 : 12);
        text = WindowText();
    } else {
        const COLORREF rest = DarkMode() ? Mix(face, white, 9) : white;
        fill = dropped ? Mix(rest, FaceText(), 10) : Hot(hwnd) ? Mix(rest, FaceText(), 6) : rest;
        border = DarkMode() ? Mix(face, white, 20) : Shadow();
        text = FaceText();
    }
    const int radius = Scale(hwnd, 4);
    const bool ring = !editable && focused && FocusCues(hwnd);
    Box(dc, rc, radius, fill, ring ? Highlight() : border);
    if (ring) {
        RECT inner = rc;
        InflateRect(&inner, -Scale(hwnd, 2), -Scale(hwnd, 2));
        Outline(dc, inner, radius - 1, Highlight());
    }
    if (editable && enabled)
        Underline(dc, rc, float(radius), focused ? Highlight() : Mix(fill, WindowText(), DarkMode() ? 48 : 52), focused ? 2 : 1);

    COMBOBOXINFO info = { sizeof(info) };
    const bool known = GetComboBoxInfo(hwnd, &info) && info.rcButton.right > info.rcButton.left;
    const int arrowLeft = known ? info.rcButton.left : rc.right - Scale(hwnd, 28);
    const int cx = known ? (info.rcButton.left + info.rcButton.right) / 2 : rc.right - Scale(hwnd, 14);
    const int cy = (rc.top + rc.bottom) / 2 + (dropped ? Scale(hwnd, 1) : 0);
    const int size = Scale(hwnd, 4);
    const POINT chevron[] = { { cx - size, cy - size / 2 }, { cx, cy + size / 2 }, { cx + size, cy - size / 2 } };
    Stroke(dc, chevron, 3, enabled ? Mix(text, fill, 15) : text, float(Scale(hwnd, 10)) / 8);

    if (!editable) {
        RECT area = rc;
        area.left += Scale(hwnd, 10);
        area.right = arrowLeft - Scale(hwnd, 2);
        HGDIOBJ oldFont = SelectObject(dc, FontOf(hwnd));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, text);
        DrawTextA(dc, TextOf(hwnd).c_str(), -1, &area, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, oldFont);
    }
}

// The things a combo box shows; when they change it is drawn again, because
// the combo box itself draws straight to the screen at times.
UINT_PTR ComboState(HWND hwnd)
{
    UINT_PTR state = static_cast<UINT_PTR>(SendMessage(hwnd, CB_GETCURSEL, 0, 0) + 2) << 4;
    if (SendMessage(hwnd, CB_GETDROPPEDSTATE, 0, 0)) state |= 1;
    if (FocusWithin(hwnd)) state |= 2;
    if (IsWindowEnabled(hwnd)) state |= 4;
    if (Hot(hwnd)) state |= 8;
    return state;
}

void PaintComboTo(HWND hwnd, HDC dc)
{
    // A text box inside draws itself.
    COMBOBOXINFO info = { sizeof(info) };
    if (GetComboBoxInfo(hwnd, &info) && info.hwndItem && info.hwndItem != hwnd) {
        RECT edit;
        GetWindowRect(info.hwndItem, &edit);
        MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&edit), 2);
        ExcludeClipRect(dc, edit.left, edit.top, edit.right, edit.bottom);
    }
    Buffered(hwnd, dc, [hwnd](HDC buffer, const RECT& rc) { PaintCombo(hwnd, buffer, rc); });
}

LRESULT CALLBACK ComboProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    static bool asking = false;
    if (message == WM_NCDESTROY) {
        RemovePropA(hwnd, kHotProp);
        RemovePropA(hwnd, kComboProp);
        RemoveWindowSubclass(hwnd, ComboProc, id);
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }
    if (asking || !PaintsCombo(hwnd))
        return DefSubclassProc(hwnd, message, wParam, lParam);
    switch (message) {
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        PaintComboTo(hwnd, dc);
        EndPaint(hwnd, &paint);
        asking = true;
        SetPropA(hwnd, kComboProp, reinterpret_cast<HANDLE>(ComboState(hwnd)));
        asking = false;
        return 0;
    }
    case WM_PRINTCLIENT:
        PaintComboTo(hwnd, reinterpret_cast<HDC>(wParam));
        return 0;
    case WM_MOUSEMOVE:
        TrackHover(hwnd);
        break;
    case WM_MOUSELEAVE:
        RemovePropA(hwnd, kHotProp);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
    if (!IsWindow(hwnd)) return result;
    if (message == WM_SETTEXT || message == WM_SETFONT || message == CB_RESETCONTENT || message == WM_UPDATEUISTATE) {
        InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    asking = true;
    const UINT_PTR state = ComboState(hwnd);
    asking = false;
    if (reinterpret_cast<UINT_PTR>(GetPropA(hwnd, kComboProp)) != state) {
        SetPropA(hwnd, kComboProp, reinterpret_cast<HANDLE>(state));
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    return result;
}

// --- Dialog footers --------------------------------------------------------
// Windows 11 dialogs put their buttons on a band along the bottom, below a
// lighter content area.

COLORREF Layer()
{
    return DarkMode() ? Mix(Face(), RGB(255, 255, 255), 5) : Mix(Face(), Window(), 70);
}

HBRUSH LayerBrush() { return CachedBrush(0, Layer()); }

bool FooterButton(HWND child)
{
    if (_stricmp(ClassOf(child).c_str(), "Button") || KindOf(child) != ButtonKind::Push) return false;
    switch (GetDlgCtrlID(child)) {
    case IDOK: case IDCANCEL: case IDABORT: case IDRETRY: case IDIGNORE: case IDYES: case IDNO:
    case IDCLOSE: case IDHELP: case IDTRYAGAIN: case IDCONTINUE:
    case 0x3021:    // a property sheet's Apply
        return true;
    default:
        return false;
    }
}

// Where the band of buttons along the bottom of a dialog starts, or -1 when
// the buttons are elsewhere or something else sits beside them.
int FindFooter(HWND dialog)
{
    if (HighContrast() || (GetWindowLong(dialog, GWL_STYLE) & WS_CHILD)) return -1;
    RECT client;
    GetClientRect(dialog, &client);
    std::vector<RECT> buttons, others;
    std::vector<bool> pushes;
    for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        // The dialog itself is not shown yet when this first runs.
        if (!(GetWindowLong(child, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT r;
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&r), 2);
        if (FooterButton(child)) {
            buttons.push_back(r);
        } else {
            const std::string cls = ClassOf(child);
            if (!_stricmp(cls.c_str(), "ScrollBar") && (GetWindowLong(child, GWL_STYLE) & SBS_SIZEGRIP)) continue;
            others.push_back(r);
            pushes.push_back(!_stricmp(cls.c_str(), "Button") && KindOf(child) == ButtonKind::Push);
        }
    }
    if (buttons.empty()) return -1;
    LONG bottom = 0, height = 0;
    for (const RECT& b : buttons)
        if (b.bottom > bottom) { bottom = b.bottom; height = b.bottom - b.top; }
    LONG top = bottom;
    for (const RECT& b : buttons)
        if (b.bottom > bottom - height / 2) top = min(top, b.top);
    const LONG margin = client.bottom - bottom;
    if (margin < 0 || margin > Scale(dialog, 40)) return -1;
    // The band reaches up as far as it can without cutting into the content
    // (a property sheet's pages come down close to its buttons).
    LONG content = 0;
    for (size_t i = 0; i < others.size(); ++i) {
        const RECT& r = others[i];
        if (r.right <= 0 || r.left >= client.right || r.top >= client.bottom) continue;
        if (r.top >= top - Scale(dialog, 4)) {
            if (pushes[i]) continue;    // another button in the row
            return -1;                  // something else beside the buttons
        }
        content = max(content, r.bottom);
    }
    if (content > top - Scale(dialog, 6)) return -1;
    const LONG band = max(top - max(margin, static_cast<LONG>(Scale(dialog, 10))), content + Scale(dialog, 1));
    if (band < client.bottom / 3) return -1;
    return band;
}

// Windows 11 leaves room around a footer's buttons; where a dialog was laid
// out with less, it grows and its buttons move down.
void MakeRoomForFooter(HWND dialog)
{
    const int band = FindFooter(dialog);
    if (band < 0) return;
    std::vector<HWND> row;
    LONG top = LONG_MAX, bottom = 0;
    for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!(GetWindowLong(child, GWL_STYLE) & WS_VISIBLE) || _stricmp(ClassOf(child).c_str(), "Button") ||
            KindOf(child) != ButtonKind::Push)
            continue;
        RECT r;
        GetWindowRect(child, &r);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&r), 2);
        if (r.top < band) continue;
        row.push_back(child);
        top = min(top, r.top);
        bottom = max(bottom, r.bottom);
    }
    if (row.empty()) return;
    RECT client;
    GetClientRect(dialog, &client);
    const LONG pad = Scale(dialog, 12);
    const LONG shift = max(0L, pad - (top - band));
    const LONG grow = shift + max(0L, pad - (client.bottom - bottom));
    if (grow <= 0) return;
    for (HWND button : row) {
        RECT r;
        GetWindowRect(button, &r);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&r), 2);
        SetWindowPos(button, nullptr, r.left, r.top + shift, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT window;
    GetWindowRect(dialog, &window);
    SetWindowPos(dialog, nullptr, 0, 0, window.right - window.left, window.bottom - window.top + grow,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void UpdateFooter(HWND dialog)
{
    const int band = FindFooter(dialog);
    if (reinterpret_cast<INT_PTR>(GetPropA(dialog, kFooterProp)) == band + 1) return;
    if (band >= 0) SetPropA(dialog, kFooterProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(band + 1)));
    else RemovePropA(dialog, kFooterProp);
    RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

// The brush (and colour) behind a control in a dialog: the content area's,
// or the footer's.
HBRUSH GroundBrush(HWND dialog, HWND control, COLORREF* color)
{
    HWND top = dialog;
    while ((GetWindowLong(top, GWL_STYLE) & WS_CHILD) && GetParent(top)) top = GetParent(top);
    const INT_PTR footer = reinterpret_cast<INT_PTR>(GetPropA(top, kFooterProp)) - 1;
    bool content = footer >= 0;
    if (content && control && control != top) {
        RECT r;
        GetWindowRect(control, &r);
        POINT corner = { r.left, r.top };
        ScreenToClient(top, &corner);
        content = corner.y < footer;
    }
    if (color) *color = content ? Layer() : Face();
    return content ? LayerBrush() : SysBrush(COLOR_BTNFACE);
}

void PaintGround(HWND dialog, HDC dc)
{
    RECT rc;
    GetClientRect(dialog, &rc);
    HBRUSH brush = reinterpret_cast<HBRUSH>(SendMessage(dialog, WM_CTLCOLORDLG, reinterpret_cast<WPARAM>(dc),
                                                        reinterpret_cast<LPARAM>(dialog)));
    FillRect(dc, &rc, brush ? brush : SysBrush(COLOR_BTNFACE));
    const INT_PTR footer = reinterpret_cast<INT_PTR>(GetPropA(dialog, kFooterProp)) - 1;
    if (footer >= 0 && brush == LayerBrush()) {
        RECT band = { rc.left, static_cast<LONG>(footer), rc.right, rc.bottom };
        FillRect(dc, &band, SysBrush(COLOR_BTNFACE));
        Line(dc, rc.left, static_cast<int>(footer), rc.right, static_cast<int>(footer), Mix(Face(), FaceText(), DarkMode() ? 12 : 8));
    }
}

// --- Controls --------------------------------------------------------------

void SetTheme(HWND hwnd, const wchar_t* dark, const wchar_t* light)
{
    if (HighContrast()) {
        SetWindowTheme(hwnd, nullptr, nullptr);
        return;
    }
    SetWindowTheme(hwnd, DarkMode() ? dark : light, nullptr);
}

bool InDialog(HWND hwnd)
{
    HWND root = GetAncestor(hwnd, GA_ROOT);
    return root && ClassOf(root) == "#32770";
}

void ThemeControl(HWND hwnd)
{
    const DarkApi& api = Api();
    if (BorderWidth(hwnd) > 0 && (GetWindowLong(hwnd, GWL_STYLE) & WS_CHILD) && !InDialog(hwnd)) {
        SetWindowSubclass(hwnd, BorderProc, kSubclassId + 1, 0);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    if (api.allowWindow) api.allowWindow(hwnd, DarkMode());
    const std::string cls = ClassOf(hwnd);
    const LONG style = GetWindowLong(hwnd, GWL_STYLE);

    if (!_stricmp(cls.c_str(), "Button")) {
        if (KindOf(hwnd) == ButtonKind::None) return;
        // Windows' own button drawing animates on hover; ours replaces it.
        SetWindowTheme(hwnd, HighContrast() ? nullptr : L"", HighContrast() ? nullptr : L"");
        SetWindowSubclass(hwnd, ButtonProc, kSubclassId, 0);
    } else if (!_stricmp(cls.c_str(), "Static")) {
        const LONG type = style & SS_TYPEMASK;
        if (type == SS_ETCHEDHORZ || type == SS_ETCHEDVERT || type == SS_ETCHEDFRAME)
            SetWindowSubclass(hwnd, EtchedProc, kSubclassId, 0);
        else if (type == SS_LEFT || type == SS_CENTER || type == SS_RIGHT || type == SS_SIMPLE ||
                 type == SS_LEFTNOWORDWRAP)
            SetWindowSubclass(hwnd, LabelProc, kSubclassId, 0);
    } else if (!_stricmp(cls.c_str(), UPDOWN_CLASSA)) {
        SetWindowSubclass(hwnd, SpinProc, kSubclassId, 0);
    } else if (!_stricmp(cls.c_str(), WC_HEADERA)) {
        if (api.allowWindow) api.allowWindow(hwnd, DarkMode());
        SetWindowSubclass(hwnd, HeaderProc, kSubclassId, 0);
    } else if (!_stricmp(cls.c_str(), WC_TABCONTROLA)) {
        SetWindowSubclass(hwnd, TabProc, kSubclassId, 0);
    } else if (!_stricmp(cls.c_str(), STATUSCLASSNAMEA)) {
        SetWindowSubclass(hwnd, StatusProc, kSubclassId, 0);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else if (!_stricmp(cls.c_str(), "ComboBox")) {
        SetTheme(hwnd, L"DarkMode_CFD", nullptr);
        COMBOBOXINFO info = { sizeof(info) };
        if (GetComboBoxInfo(hwnd, &info) && info.hwndList) {
            if (api.allowWindow) api.allowWindow(info.hwndList, DarkMode());
            SetTheme(info.hwndList, L"DarkMode_Explorer", nullptr);
        }
        SetWindowSubclass(hwnd, ComboProc, kSubclassId, 0);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (!_stricmp(cls.c_str(), "Edit")) {
        SetTheme(hwnd, L"DarkMode_CFD", nullptr);
        MakeField(hwnd, 1);
    } else if (!_stricmp(cls.c_str(), "ListBox") || !_stricmp(cls.c_str(), "ComboLBox") ||
               !_stricmp(cls.c_str(), WC_TREEVIEWA) ||
               !_stricmp(cls.c_str(), "ScrollBar")) {
        SetTheme(hwnd, L"DarkMode_Explorer", L"Explorer");
        if (!_stricmp(cls.c_str(), WC_TREEVIEWA)) {
            TreeView_SetBkColor(hwnd, Window());
            TreeView_SetTextColor(hwnd, WindowText());
        }
        if (!_stricmp(cls.c_str(), "ListBox") || !_stricmp(cls.c_str(), WC_TREEVIEWA))
            MakeField(hwnd, 2);
    } else if (!_stricmp(cls.c_str(), WC_LISTVIEWA)) {
        MakeField(hwnd, 2);
        SetTheme(hwnd, L"DarkMode_Explorer", L"Explorer");
        ListView_SetBkColor(hwnd, Window());
        ListView_SetTextBkColor(hwnd, Window());
        ListView_SetTextColor(hwnd, WindowText());
        if (HWND header = ListView_GetHeader(hwnd)) {
            if (api.allowWindow) api.allowWindow(header, DarkMode());
            SetTheme(header, L"DarkMode_ItemsView", nullptr);
        }
    } else if (!_strnicmp(cls.c_str(), "RichEdit", 8)) {
        SendMessage(hwnd, EM_SETBKGNDCOLOR, 0, Window());
        SetTheme(hwnd, L"DarkMode_Explorer", nullptr);
        MakeField(hwnd, 1);
    } else if (!_stricmp(cls.c_str(), TOOLTIPS_CLASSA)) {
        SetTheme(hwnd, L"DarkMode_Explorer", nullptr);
    } else if (style & (WS_VSCROLL | WS_HSCROLL)) {
        // Views with scroll bars of their own.
        SetTheme(hwnd, L"DarkMode_Explorer", nullptr);
    }
}

// --- Dialogs ---------------------------------------------------------------

bool HostsShellView(HWND dialog)
{
    bool found = false;
    EnumChildWindows(dialog, [](HWND child, LPARAM param) -> BOOL {
        const std::string cls = ClassOf(child);
        if (cls == "DirectUIHWND" || cls == "DUIViewWndClassName" || cls == "SHELLDLL_DefView") {
            *reinterpret_cast<bool*>(param) = true;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    return found;
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemovePropA(hwnd, kMessageBoxProp);
        RemovePropA(hwnd, kFooterProp);
        RemoveWindowSubclass(hwnd, DialogProc, id);
        break;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORSCROLLBAR: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        HBRUSH brush = reinterpret_cast<HBRUSH>(result);
        if (HighContrast() || (brush && !SystemBrush(brush)))
            return result;     // the dialog chose its own colours
        HDC dc = reinterpret_cast<HDC>(wParam);
        if (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX) {
            SetTextColor(dc, WindowText());
            SetBkColor(dc, Window());
            return reinterpret_cast<LRESULT>(SysBrush(COLOR_WINDOW));
        }
        COLORREF ground = Face();
        HBRUSH groundBrush = GroundBrush(hwnd, reinterpret_cast<HWND>(lParam), &ground);
        SetTextColor(dc, FaceText());
        SetBkColor(dc, ground);
        return reinterpret_cast<LRESULT>(groundBrush);
    }
    case WM_ERASEBKGND:
        if (!HighContrast()) {
            PaintGround(hwnd, reinterpret_cast<HDC>(wParam));
            return TRUE;
        }
        break;
    case WM_SIZE: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        UpdateFooter(hwnd);
        return result;
    }
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (DarkMode() && item && (item->CtlType == ODT_COMBOBOX || item->CtlType == ODT_LISTBOX) &&
            FontDialogList(hwnd, item->CtlID)) {
            DrawFontDialogItem(*item);
            return TRUE;
        }
        break;
    }
    case WM_PAINT:
        // A message box paints its own band behind its buttons; ours matches
        // the other dialogs'.
        if (GetPropA(hwnd, kMessageBoxProp) && !HighContrast()) {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hwnd, &paint);
            PaintGround(hwnd, dc);
            EndPaint(hwnd, &paint);
            return 0;
        }
        break;
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// A Windows message box: its text is an unnamed label, and it holds nothing
// but labels and buttons (the colour and font dialogs have unnamed labels too).
bool IsMessageBox(HWND dialog)
{
    if (CWnd::FromHandlePermanent(dialog) || !GetDlgItem(dialog, 0xFFFF))
        return false;
    bool onlyLabelsAndButtons = true;
    EnumChildWindows(dialog, [](HWND child, LPARAM param) -> BOOL {
        const std::string cls = ClassOf(child);
        if (_stricmp(cls.c_str(), "Static") && _stricmp(cls.c_str(), "Button")) {
            *reinterpret_cast<bool*>(param) = false;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&onlyLabelsAndButtons));
    return onlyLabelsAndButtons;
}

void ThemeDialog(HWND dialog)
{
    if (HostsShellView(dialog))
        return;     // the Explorer file dialogs look after themselves
    // Windows 11 dialogs have no ? button; this one opened WinHelp, which
    // current Windows cannot show.
    if (GetWindowLong(dialog, GWL_EXSTYLE) & WS_EX_CONTEXTHELP) {
        SetWindowLong(dialog, GWL_EXSTYLE, GetWindowLong(dialog, GWL_EXSTYLE) & ~WS_EX_CONTEXTHELP);
        SetWindowPos(dialog, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    SetWindowSubclass(dialog, DialogProc, kSubclassId, 0);
    // Property pages would otherwise paint the light tab-page texture.
    EnableThemeDialogTexture(dialog, ETDT_DISABLE);
    if (IsMessageBox(dialog))
        SetPropA(dialog, kMessageBoxProp, reinterpret_cast<HANDLE>(1));
    if (GetWindowLong(dialog, GWL_STYLE) & WS_CAPTION)
        ThemeFrame(dialog);
    // Windows 11's Segoe UI Variable for dialogs laid out in Segoe UI: the
    // same metrics, drawn for the size it is shown at.
    const HFONT dialogFont = FontOf(dialog);
    const HFONT uiFont = InUiFace(dialogFont);
    if (uiFont != dialogFont) {
        SendMessage(dialog, WM_SETFONT, reinterpret_cast<WPARAM>(uiFont), FALSE);
        EnumChildWindows(dialog, [](HWND child, LPARAM) -> BOOL {
            const HFONT font = FontOf(child);
            const HFONT to = InUiFace(font);
            if (to != font) SendMessage(child, WM_SETFONT, reinterpret_cast<WPARAM>(to), FALSE);
            return TRUE;
        }, 0);
    }
    ThemeWindowTree(dialog);
    MakeRoomForFooter(dialog);
    UpdateFooter(dialog);
    if (HWND heading = GetDlgItem(dialog, kHeadingId))
        SendMessage(heading, WM_SETFONT, reinterpret_cast<WPARAM>(Derived(FontOf(dialog), FW_SEMIBOLD, 150)), TRUE);
}

// --- Menus -----------------------------------------------------------------
// Pop-up menus are drawn the Windows 11 way: theme colours in light and dark,
// roomy rows, a rounded highlight, smooth check marks and arrows, muted
// shortcut keys and rounded corners. While a menu is open its items are ours
// to draw; when it closes they are given back to Windows as they were, so the
// program's own menu code never sees the difference.

bool FontInstalled(const char* face);

struct MenuRow {
    HMENU menu = nullptr;
    UINT id = 0;
    UINT type = 0;              // the item's own type and data, to give back
    ULONG_PTR data = 0;
    HBITMAP bitmap = nullptr;
    HMENU sub = nullptr;
    std::string full;           // the item's text
    std::string label, keys;    // before and after its tab: the name and the shortcut
};

struct OpenMenu {
    HBRUSH back = nullptr;
    std::vector<std::unique_ptr<MenuRow>> rows;
};

std::map<HMENU, OpenMenu>& OpenMenus() { static std::map<HMENU, OpenMenu> menus; return menus; }
std::set<const MenuRow*>& MenuRows() { static std::set<const MenuRow*> rows; return rows; }

const MenuRow* RowOf(ULONG_PTR data)
{
    const MenuRow* row = reinterpret_cast<const MenuRow*>(data);
    return MenuRows().count(row) ? row : nullptr;
}

COLORREF MenuBack() { return DarkMode() ? Mix(Face(), RGB(255, 255, 255), 7) : Mix(Face(), Window(), 75); }
COLORREF MenuEdge() { return Mix(MenuBack(), FaceText(), DarkMode() ? 18 : 14); }
HBRUSH MenuBrush() { return CachedBrush(1, MenuBack()); }

UINT DpiOf(HWND hwnd)
{
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
    return dpi ? dpi : 96;
}

HFONT MenuFont(HWND owner, bool bold)
{
    static std::map<UINT, HFONT> fonts;
    const UINT dpi = DpiOf(owner);
    HFONT& font = fonts[dpi];
    if (!font) {
        NONCLIENTMETRICSW metrics = { sizeof(metrics) };
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi))
            font = CreateFontIndirectW(&metrics.lfMenuFont);
        if (!font) return static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }
    const HFONT face = InUiFace(font);
    return bold ? Derived(face, FW_SEMIBOLD, 100) : face;
}

// Windows 11's icon font, for the window menu's pictures.
HFONT GlyphFont(HWND owner)
{
    static std::map<UINT, HFONT> fonts;
    static const char* const face = FontInstalled("Segoe Fluent Icons") ? "Segoe Fluent Icons"
                                  : FontInstalled("Segoe MDL2 Assets") ? "Segoe MDL2 Assets" : nullptr;
    if (!face) return nullptr;
    const UINT dpi = DpiOf(owner);
    HFONT& font = fonts[dpi];
    if (!font) {
        LOGFONTA info = {};
        info.lfHeight = -MulDiv(10, dpi, 96);
        info.lfCharSet = DEFAULT_CHARSET;
        info.lfQuality = CLEARTYPE_QUALITY;
        strcpy_s(info.lfFaceName, face);
        font = CreateFontIndirectA(&info);
    }
    return font;
}

wchar_t GlyphFor(UINT id)
{
    switch (id & 0xFFF0) {
    case SC_RESTORE:  return 0xE923;
    case SC_MINIMIZE: return 0xE921;
    case SC_MAXIMIZE: return 0xE922;
    case SC_CLOSE:    return 0xE8BB;
    default:          return 0;
    }
}

// Gives a menu's items back to Windows as they were.
void ReleaseMenu(HMENU menu)
{
    auto found = OpenMenus().find(menu);
    if (found == OpenMenus().end()) return;
    if (IsMenu(menu)) {
        const int count = GetMenuItemCount(menu);
        for (int i = 0; i < count; ++i) {
            MENUITEMINFOA info = { sizeof(info) };
            info.fMask = MIIM_DATA;
            if (!GetMenuItemInfoA(menu, i, TRUE, &info)) continue;
            const MenuRow* row = RowOf(info.dwItemData);
            if (!row || row->menu != menu) continue;
            MENUITEMINFOA back = { sizeof(back) };
            back.fMask = MIIM_FTYPE | MIIM_DATA;
            back.fType = row->type;
            back.dwItemData = row->data;
            std::string text = row->full;
            if (!(row->type & MFT_SEPARATOR)) {
                back.fMask |= MIIM_STRING;
                back.dwTypeData = &text[0];
            }
            SetMenuItemInfoA(menu, i, TRUE, &back);
        }
        MENUINFO look = { sizeof(look) };
        look.fMask = MIM_BACKGROUND;
        look.hbrBack = found->second.back;
        SetMenuInfo(menu, &look);
    }
    for (const auto& row : found->second.rows) MenuRows().erase(row.get());
    OpenMenus().erase(found);
}

LRESULT CALLBACK MenuOwnerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR);

// Makes an opening menu's items ours to draw.
void OwnMenu(HWND owner, HMENU menu)
{
    ReleaseMenu(menu);      // a menu left from before, or a handle used again
    if (!menu || !IsMenu(menu) || HighContrast()) return;
    OpenMenu& open = OpenMenus()[menu];
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOA info = { sizeof(info) };
        info.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_SUBMENU | MIIM_BITMAP | MIIM_ID;
        if (!GetMenuItemInfoA(menu, i, TRUE, &info)) continue;
        if (info.fType & (MFT_OWNERDRAW | MFT_BITMAP)) continue;    // the program draws these itself
        auto row = std::make_unique<MenuRow>();
        row->menu = menu;
        row->id = info.wID;
        row->type = info.fType;
        row->data = info.dwItemData;
        row->bitmap = info.hbmpItem;
        row->sub = info.hSubMenu;
        if (!(info.fType & MFT_SEPARATOR)) {
            char text[512] = "";
            MENUITEMINFOA words = { sizeof(words) };
            words.fMask = MIIM_STRING;
            words.dwTypeData = text;
            words.cch = sizeof(text);
            if (GetMenuItemInfoA(menu, i, TRUE, &words)) row->full = text;
            const size_t tab = row->full.find('\t');
            row->label = row->full.substr(0, tab);
            if (tab != std::string::npos) row->keys = row->full.substr(tab + 1);
        }
        MENUITEMINFOA ours = { sizeof(ours) };
        ours.fMask = MIIM_FTYPE | MIIM_DATA;
        ours.fType = info.fType | MFT_OWNERDRAW;
        ours.dwItemData = reinterpret_cast<ULONG_PTR>(row.get());
        MenuRows().insert(row.get());
        if (SetMenuItemInfoA(menu, i, TRUE, &ours)) open.rows.push_back(std::move(row));
        else MenuRows().erase(row.get());
    }
    MENUINFO look = { sizeof(look) };
    look.fMask = MIM_BACKGROUND;
    if (GetMenuInfo(menu, &look)) open.back = look.hbrBack;
    look.hbrBack = MenuBrush();
    SetMenuInfo(menu, &look);
    SetWindowSubclass(owner, MenuOwnerProc, kSubclassId + 2, 0);
}

// Room before a row's name (for its check mark or picture) and after it (for
// a submenu's arrow).
int MenuLead(HWND owner) { return Scale(owner, 40); }
int MenuTail(HWND owner) { return Scale(owner, 34); }

void MeasureMenuRow(HWND owner, MEASUREITEMSTRUCT& item, const MenuRow& row)
{
    if (row.type & MFT_SEPARATOR) {
        item.itemWidth = 0;
        item.itemHeight = Scale(owner, 9);
        return;
    }
    HDC dc = GetDC(owner);
    HGDIOBJ old = SelectObject(dc, MenuFont(owner, true));
    RECT label = {}, keys = {};
    DrawTextA(dc, row.label.c_str(), -1, &label, DT_SINGLELINE | DT_CALCRECT);
    if (!row.keys.empty()) DrawTextA(dc, row.keys.c_str(), -1, &keys, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(owner, dc);
    item.itemHeight = max(static_cast<int>(label.bottom - label.top) + Scale(owner, 14), Scale(owner, 30));
    int width = MenuLead(owner) + label.right + MenuTail(owner);
    if (!row.keys.empty()) width += Scale(owner, 36) + keys.right;
    // Windows adds room for its own check mark, which these rows don't use.
    width -= GetSystemMetricsForDpi(SM_CXMENUCHECK, DpiOf(owner)) - 1;
    item.itemWidth = max(width, Scale(owner, 140));
}

void DrawMenuRow(HWND owner, const DRAWITEMSTRUCT& item, const MenuRow& row)
{
    const RECT& at = item.rcItem;
    const int w = at.right - at.left, h = at.bottom - at.top;
    if (w <= 0 || h <= 0) return;
    HDC dc = CreateCompatibleDC(item.hDC);
    HBITMAP bitmap = CreateCompatibleBitmap(item.hDC, w, h);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const RECT rc = { 0, 0, w, h };
    const COLORREF back = MenuBack(), ink = FaceText();
    FillRect(dc, &rc, MenuBrush());
    const int inset = Scale(owner, 4);
    if (row.type & MFT_SEPARATOR) {
        RECT line = { inset, h / 2, w - inset, h / 2 + 1 };
        FillRect(dc, &line, CachedBrush(2, Mix(back, ink, DarkMode() ? 14 : 11)));
    } else {
        const bool disabled = (item.itemState & (ODS_GRAYED | ODS_DISABLED)) != 0;
        if (item.itemState & ODS_SELECTED) {
            RECT pill = rc;
            InflateRect(&pill, -inset, -Scale(owner, 2));
            Box(dc, pill, Scale(owner, 4), Mix(back, ink, DarkMode() ? 10 : 7), CLR_INVALID);
        }
        const COLORREF text = disabled ? Mix(ink, back, 55) : ink;

        // The first column: a check mark, a radio dot or a picture.
        const int columnLeft = inset + Scale(owner, 8), column = Scale(owner, 20);
        const int cx = columnLeft + column / 2, cy = h / 2;
        if (item.itemState & ODS_CHECKED) {
            if (row.type & MFT_RADIOCHECK) {
                const int r = Scale(owner, 3);
                const RECT dot = { cx - r, cy - r, cx + r, cy + r };
                Disc(dc, dot, text, CLR_INVALID);
            } else {
                const int size = Scale(owner, 14), left = cx - size / 2, top = cy - size / 2;
                const POINT mark[] = { { left + size * 18 / 100, top + size * 52 / 100 },
                                       { left + size * 40 / 100, top + size * 74 / 100 },
                                       { left + size * 84 / 100, top + size * 28 / 100 } };
                Stroke(dc, mark, 3, text, float(Scale(owner, 12)) / 10);
            }
        } else if (const wchar_t glyph = GlyphFor(row.id)) {
            if (HFONT font = GlyphFont(owner)) {
                HGDIOBJ oldFont = SelectObject(dc, font);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, text);
                RECT box = { columnLeft, 0, columnLeft + column, h };
                DrawTextW(dc, &glyph, 1, &box, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
                SelectObject(dc, oldFont);
            }
        } else if (reinterpret_cast<UINT_PTR>(row.bitmap) > 11) {    // not one of Windows' HBMMENU_ pictures
            BITMAP info = {};
            if (GetObject(row.bitmap, sizeof(info), &info)) {
                HDC picture = CreateCompatibleDC(dc);
                HGDIOBJ oldPicture = SelectObject(picture, row.bitmap);
                const int x = cx - info.bmWidth / 2, y = cy - info.bmHeight / 2;
                if (info.bmBitsPixel == 32) {
                    BLENDFUNCTION blend = { AC_SRC_OVER, 0, static_cast<BYTE>(disabled ? 110 : 255), AC_SRC_ALPHA };
                    GdiAlphaBlend(dc, x, y, info.bmWidth, info.bmHeight, picture, 0, 0, info.bmWidth, info.bmHeight, blend);
                } else {
                    BitBlt(dc, x, y, info.bmWidth, info.bmHeight, picture, 0, 0, SRCCOPY);
                }
                SelectObject(picture, oldPicture);
                DeleteDC(picture);
            }
        }

        // The name, and the shortcut in a quieter colour.
        HGDIOBJ oldFont = SelectObject(dc, MenuFont(owner, (item.itemState & ODS_DEFAULT) != 0));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, text);
        RECT label = { MenuLead(owner), 0, w - MenuTail(owner), h };
        const UINT prefix = (item.itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0;
        DrawTextA(dc, row.label.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_LEFT | prefix);
        if (!row.keys.empty()) {
            SelectObject(dc, MenuFont(owner, false));
            SetTextColor(dc, disabled ? text : Mix(ink, back, 42));
            DrawTextA(dc, row.keys.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        }
        SelectObject(dc, oldFont);

        if (row.sub) {
            const int x = w - inset - Scale(owner, 14), s = Scale(owner, 4);
            const POINT arrow[] = { { x - s / 2, cy - s }, { x + s / 2, cy }, { x - s / 2, cy + s } };
            Stroke(dc, arrow, 3, text, float(Scale(owner, 10)) / 10);
        }
    }
    BitBlt(item.hDC, at.left, at.top, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    // Windows would draw its own submenu arrow over ours.
    ExcludeClipRect(item.hDC, at.left, at.top, at.right, at.bottom);
}

// The item a key chooses, by the letter after its &, as Windows would.
LRESULT MenuMnemonic(HMENU menu, WORD key)
{
    if (!OpenMenus().count(menu)) return 0;
    const int count = GetMenuItemCount(menu);
    int first = -1, matches = 0;
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOA info = { sizeof(info) };
        info.fMask = MIIM_DATA | MIIM_STATE;
        if (!GetMenuItemInfoA(menu, i, TRUE, &info) || (info.fState & MFS_DISABLED)) continue;
        const MenuRow* row = RowOf(info.dwItemData);
        if (!row) continue;
        const std::string& text = row->label;
        for (size_t at = 0; at + 1 < text.size(); ++at) {
            if (text[at] != '&') continue;
            if (text[at + 1] == '&') { ++at; continue; }
            if (tolower(static_cast<unsigned char>(text[at + 1])) == tolower(key & 0xFF)) {
                if (first < 0) first = i;
                ++matches;
            }
            break;
        }
    }
    if (first < 0) return 0;
    return MAKELRESULT(first, matches == 1 ? MNC_EXECUTE : MNC_SELECT);
}

LRESULT CALLBACK MenuOwnerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, MenuOwnerProc, id);
        break;
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_MENU)
            if (const MenuRow* row = RowOf(item->itemData)) {
                MeasureMenuRow(hwnd, *item, *row);
                return TRUE;
            }
        break;
    }
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_MENU)
            if (const MenuRow* row = RowOf(item->itemData)) {
                DrawMenuRow(hwnd, *item, *row);
                return TRUE;
            }
        break;
    }
    case WM_MENUCHAR: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (HIWORD(result) != MNC_IGNORE) return result;
        const LRESULT ours = MenuMnemonic(reinterpret_cast<HMENU>(lParam), LOWORD(wParam));
        return ours ? ours : result;
    }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

// The menu's own window: its edge in the menu colour, rounded on Windows 11.
void PaintMenuFrame(HWND hwnd, HDC dc)
{
    RECT window, client;
    GetWindowRect(hwnd, &window);
    GetClientRect(hwnd, &client);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
    OffsetRect(&client, -window.left, -window.top);
    OffsetRect(&window, -window.left, -window.top);
    const int saved = SaveDC(dc);
    ExcludeClipRect(dc, client.left, client.top, client.right, client.bottom);
    FillRect(dc, &window, MenuBrush());
    if (WindowsBuild() < 22000)     // Windows 10 draws no edge of its own
        FrameRect(dc, &window, CachedBrush(3, MenuEdge()));
    RestoreDC(dc, saved);
}

LRESULT CALLBACK MenuWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR)
{
    switch (message) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, MenuWindowProc, id);
        break;
    case WM_NCPAINT:
        if (!HighContrast()) {
            HDC dc = GetWindowDC(hwnd);
            PaintMenuFrame(hwnd, dc);
            ReleaseDC(hwnd, dc);
            return 0;
        }
        break;
    case WM_PRINT: {
        const LRESULT result = DefSubclassProc(hwnd, message, wParam, lParam);
        if (!HighContrast() && (lParam & PRF_NONCLIENT))
            PaintMenuFrame(hwnd, reinterpret_cast<HDC>(wParam));
        return result;
    }
    }
    return DefSubclassProc(hwnd, message, wParam, lParam);
}

void ThemeMenuWindow(HWND hwnd)
{
    if (HighContrast()) return;
    const DWORD corner = 2;     // DWMWCP_ROUND, as Windows 11's own menus
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    const COLORREF edge = MenuEdge();
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &edge, sizeof(edge));
    SetWindowSubclass(hwnd, MenuWindowProc, kSubclassId, 0);
}

HHOOK s_hook = nullptr;

LRESULT CALLBACK CallWndRetProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION) {
        const CWPRETSTRUCT* call = reinterpret_cast<const CWPRETSTRUCT*>(lParam);
        if (call->message == WM_INITDIALOG) {
            ThemeDialog(call->hwnd);
        } else if (call->message == WM_INITMENUPOPUP) {
            OwnMenu(call->hwnd, reinterpret_cast<HMENU>(call->wParam));
        } else if (call->message == WM_UNINITMENUPOPUP) {
            ReleaseMenu(reinterpret_cast<HMENU>(call->wParam));
        } else if (call->message == WM_CREATE && call->lResult != -1) {
            HWND root = GetAncestor(call->hwnd, GA_ROOT);
            if (root == call->hwnd) {
                if (ClassOf(call->hwnd) == "#32768") {
                    ThemeMenuWindow(call->hwnd);
                } else if (ClassOf(call->hwnd) == TOOLTIPS_CLASSA) {
                    ThemeControl(call->hwnd);
                    const DWORD corner = 3;     // DWMWCP_ROUNDSMALL, as Windows 11's own tooltips
                    DwmSetWindowAttribute(call->hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
                }
                else if (GetWindowLong(call->hwnd, GWL_STYLE) & WS_CAPTION) ThemeFrame(call->hwnd);
            } else if (ClassOf(root) != "#32770") {
                // Dialog controls are styled with their dialog.
                ThemeControl(call->hwnd);
            }
        }
    }
    return CallNextHookEx(s_hook, code, wParam, lParam);
}

} // namespace

bool MicaTitleBars()
{
    // DWMWA_SYSTEMBACKDROP_TYPE arrived in Windows 11 22H2 (build 22621).
    static const bool supported = [] {
        using RtlGetVersionFn = LONG (WINAPI*)(OSVERSIONINFOW*);
        auto get = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion"));
        OSVERSIONINFOW version = { sizeof(version) };
        return get && get(&version) == 0 && version.dwMajorVersion >= 10 && version.dwBuildNumber >= 22621;
    }();
    return supported && Settings().titleBar == TitleBar::Mica && !HighContrast();
}

namespace {

int CALLBACK NoteFont(const LOGFONTA*, const TEXTMETRICA*, DWORD, LPARAM found)
{
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

bool FontInstalled(const char* face)
{
    LOGFONTA font = {};
    font.lfCharSet = DEFAULT_CHARSET;
    lstrcpynA(font.lfFaceName, face, LF_FACESIZE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExA(dc, &font, NoteFont, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

// The dialog's font in the interface typeface, at the same size and weight.
HFONT InUiFace(HFONT base)
{
    static std::map<HFONT, HFONT> cache;
    auto found = cache.find(base);
    if (found != cache.end()) return found->second;
    LOGFONTA font = {};
    HFONT made = base;
    if (GetObjectA(base, sizeof(font), &font) && !_stricmp(font.lfFaceName, "Segoe UI") &&
        _stricmp(UiFaceName(), "Segoe UI")) {
        lstrcpynA(font.lfFaceName, UiFaceName(), LF_FACESIZE);
        if (HFONT variable = CreateFontIndirectA(&font)) made = variable;
    }
    cache[base] = made;
    return made;
}

} // namespace

const char* UiFaceName()
{
    static const char* const face = FontInstalled("Segoe UI Variable Text") ? "Segoe UI Variable Text" : "Segoe UI";
    return face;
}

void ThemeFrame(HWND top)
{
    // DWMWA_SYSTEMBACKDROP_TYPE: Mica for main windows, the lighter acrylic
    // Windows 11 gives dialogs and other transient windows, or none.
    const bool mica = MicaTitleBars();
    const bool transient = GetWindow(top, GW_OWNER) != nullptr || ClassOf(top) == "#32770";
    const DWORD backdrop = !mica ? 1 /*DWMSBT_NONE*/ : transient ? 3 /*DWMSBT_TRANSIENTWINDOW*/ : 2 /*DWMSBT_MAINWINDOW*/;
    DwmSetWindowAttribute(top, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof(backdrop));
    if (HighContrast()) return;
    const BOOL dark = DarkMode();
    if (FAILED(DwmSetWindowAttribute(top, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(top, 19, &dark, sizeof(dark));
    // Windows 11: a caption in the theme's colour, the accent, or Windows' own
    // (Mica needs Windows' own, or the colour covers it).
    const COLORREF kDefault = 0xFFFFFFFF;   // DWMWA_COLOR_DEFAULT
    COLORREF caption = Face(), text = FaceText(), border = Shadow();
    if (Settings().titleBar == TitleBar::Accent) {
        caption = border = Highlight();
        text = HighlightText();
    } else if (Settings().titleBar == TitleBar::Windows || Settings().titleBar == TitleBar::Mica) {
        caption = text = border = kDefault;
    }
    DwmSetWindowAttribute(top, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
    DwmSetWindowAttribute(top, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof(text));
    DwmSetWindowAttribute(top, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
    // DWMWA_WINDOW_CORNER_PREFERENCE: default, square, round, small round.
    static const DWORD kCorner[] = { 0, 2, 3, 1 };
    const DWORD corner = kCorner[static_cast<int>(Settings().corners)];
    DwmSetWindowAttribute(top, 33, &corner, sizeof(corner));
}

namespace {

ITaskbarList3* Taskbar()
{
    static ITaskbarList3* const list = [] {
        ITaskbarList3* made = nullptr;
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&made))))
            return static_cast<ITaskbarList3*>(nullptr);
        if (FAILED(made->HrInit())) { made->Release(); return static_cast<ITaskbarList3*>(nullptr); }
        return made;
    }();
    return list;
}

// A dot in the accent colour, with smooth edges, for the taskbar button.
HICON BadgeIcon()
{
    static HICON icon = nullptr;
    static COLORREF made = CLR_INVALID;
    const COLORREF color = Highlight();
    if (icon && made == color) return icon;
    if (icon) DestroyIcon(icon);
    const int size = GetSystemMetrics(SM_CXSMICON);
    BITMAPV5HEADER header = {};
    header.bV5Size = sizeof(header);
    header.bV5Width = size;
    header.bV5Height = -size;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color32 = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    if (color32 && bits && mask) {
        const double centre = (size - 1) / 2.0, radius = size * 0.38;
        DWORD* pixel = static_cast<DWORD*>(bits);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const double d = sqrt((x - centre) * (x - centre) + (y - centre) * (y - centre));
                // A white ring around the dot keeps it clear on any icon.
                const double ring = d <= radius + 1.5 ? 1.0 : d >= radius + 2.5 ? 0.0 : radius + 2.5 - d;
                const double dot = d <= radius - 0.5 ? 1.0 : d >= radius + 0.5 ? 0.0 : radius + 0.5 - d;
                const int a = static_cast<int>(ring * 255 + 0.5);
                const int r = static_cast<int>((GetRValue(color) * dot + 255 * (1 - dot)) * ring + 0.5);
                const int g = static_cast<int>((GetGValue(color) * dot + 255 * (1 - dot)) * ring + 0.5);
                const int b = static_cast<int>((GetBValue(color) * dot + 255 * (1 - dot)) * ring + 0.5);
                pixel[y * size + x] = (DWORD(a) << 24) | (DWORD(r) << 16) | (DWORD(g) << 8) | DWORD(b);
            }
        ICONINFO info = { TRUE, 0, 0, mask, color32 };
        icon = CreateIconIndirect(&info);
        made = color;
    }
    if (color32) DeleteObject(color32);
    if (mask) DeleteObject(mask);
    return icon;
}

bool s_attention = false;

} // namespace

void RequestAttention(HWND top, const char* why)
{
    if (!top || !IsWindow(top)) return;
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    if (process == GetCurrentProcessId()) return;     // you are here already
    FLASHWINFO flash = { sizeof(flash), top, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0 };
    FlashWindowEx(&flash);
    if (ITaskbarList3* taskbar = Taskbar()) {
        wchar_t text[128] = L"";
        MultiByteToWideChar(CP_ACP, 0, why ? why : "", -1, text, 128);
        if (SUCCEEDED(taskbar->SetOverlayIcon(top, BadgeIcon(), text))) s_attention = true;
    }
}

void PaneFrame(HDC dc, const RECT& rect, int border, COLORREF around, COLORREF fill, bool field, bool focused)
{
    if (rect.right - rect.left <= 2 * border || rect.bottom - rect.top <= 2 * border) return;
    const int saved = SaveDC(dc);
    // Only the border: the pane draws its inside.
    ExcludeClipRect(dc, rect.left + border, rect.top + border, rect.right - border, rect.bottom - border);
    HBRUSH back = CreateSolidBrush(around);
    FillRect(dc, &rect, back);
    DeleteObject(back);
    const int radius = min(Scale(WindowFromDC(dc), 4), border * 2 + 1);
    const COLORREF ink = WindowText();
    Box(dc, rect, radius, fill, Mix(fill, ink, DarkMode() ? 16 : 12));
    if (field)
        Underline(dc, rect, float(radius), focused ? Highlight() : Mix(fill, ink, DarkMode() ? 48 : 52), focused ? min(2, border) : 1);
    RestoreDC(dc, saved);
}

void ClearAttention(HWND top)
{
    if (!s_attention || !top) return;
    s_attention = false;
    if (ITaskbarList3* taskbar = Taskbar()) taskbar->SetOverlayIcon(top, nullptr, nullptr);
}

HICON BadgedIcon(HICON base, int size)
{
    if (!base || size <= 0) return nullptr;
    ICONINFO info = {};
    if (!GetIconInfo(base, &info)) return nullptr;
    std::vector<DWORD> pixels(size_t(size) * size, 0);
    BITMAPINFO header = {};
    header.bmiHeader.biSize = sizeof(header.bmiHeader);
    header.bmiHeader.biWidth = size;
    header.bmiHeader.biHeight = -size;
    header.bmiHeader.biPlanes = 1;
    header.bmiHeader.biBitCount = 32;
    header.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    BITMAP bm = {};
    bool read = info.hbmColor && GetObject(info.hbmColor, sizeof(bm), &bm) && bm.bmWidth == size && bm.bmHeight == size &&
                GetDIBits(screen, info.hbmColor, 0, size, pixels.data(), &header, DIB_RGB_COLORS) == size;
    if (!read) {
        // Another size, or no colour bitmap: let Windows draw it.
        void* bits = nullptr;
        HBITMAP canvas = CreateDIBSection(screen, &header, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (canvas && bits) {
            HDC dc = CreateCompatibleDC(screen);
            HGDIOBJ old = SelectObject(dc, canvas);
            DrawIconEx(dc, 0, 0, base, size, size, 0, nullptr, DI_NORMAL);
            GdiFlush();
            memcpy(pixels.data(), bits, pixels.size() * sizeof(DWORD));
            SelectObject(dc, old);
            DeleteDC(dc);
            read = true;
            // Drawn pixels are premultiplied: icons are not.
            for (DWORD& p : pixels) {
                const DWORD a = p >> 24;
                if (a && a < 255)
                    p = (a << 24) | (min(DWORD(255), ((p >> 16) & 255) * 255 / a) << 16) |
                        (min(DWORD(255), ((p >> 8) & 255) * 255 / a) << 8) | min(DWORD(255), (p & 255) * 255 / a);
            }
        }
        if (canvas) DeleteObject(canvas);
    }
    ReleaseDC(nullptr, screen);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    if (!read) return nullptr;
    // An icon without alpha: every drawn pixel is solid.
    bool alpha = false;
    for (DWORD p : pixels) if (p >> 24) { alpha = true; break; }
    if (!alpha) for (DWORD& p : pixels) if (p) p |= 0xFF000000;

    // The dot, cut out of the icon with a clear gap around it.
    const COLORREF accent = Highlight();
    const double radius = size * 0.22, gap = max(1.0, size / 16.0);
    const double cx = size - radius - 0.5, cy = size - radius - 0.5;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const double d = sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
            const double dot = min(1.0, max(0.0, radius + 0.5 - d));
            const double cut = min(1.0, max(0.0, radius + gap + 0.5 - d));
            if (cut <= 0) continue;
            DWORD& p = pixels[size_t(y) * size + x];
            const double ab = (p >> 24) / 255.0 * (1 - cut);
            const double a = dot + ab * (1 - dot);
            if (a <= 0) { p = 0; continue; }
            auto channel = [&](double fg, double bg) { return DWORD((fg * dot + bg * ab * (1 - dot)) / a + 0.5); };
            p = (DWORD(a * 255 + 0.5) << 24) |
                (channel(GetRValue(accent), (p >> 16) & 255) << 16) |
                (channel(GetGValue(accent), (p >> 8) & 255) << 8) |
                channel(GetBValue(accent), p & 255);
        }

    void* bits = nullptr;
    screen = GetDC(nullptr);
    HBITMAP color32 = CreateDIBSection(screen, &header, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    HICON icon = nullptr;
    if (color32 && bits && mask) {
        memcpy(bits, pixels.data(), pixels.size() * sizeof(DWORD));
        ICONINFO made = { TRUE, 0, 0, mask, color32 };
        icon = CreateIconIndirect(&made);
    }
    if (color32) DeleteObject(color32);
    if (mask) DeleteObject(mask);
    return icon;
}

void ThemeWindowTree(HWND top)
{
    ThemeControl(top);
    EnumChildWindows(top, [](HWND child, LPARAM) -> BOOL { ThemeControl(child); return TRUE; }, 0);
}

namespace {

HHOOK s_createHook = nullptr;

// Windows creates menu windows itself, without the messages the other hook
// sees; this one sees every window as it is made.
LRESULT CALLBACK CreateProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HCBT_CREATEWND) {
        HWND hwnd = reinterpret_cast<HWND>(wParam);
        if (ClassOf(hwnd) == "#32768") ThemeMenuWindow(hwnd);
    }
    return CallNextHookEx(s_createHook, code, wParam, lParam);
}

} // namespace

void InstallThemeHooks()
{
    ApplyAppMode();
    if (!s_hook)
        s_hook = SetWindowsHookEx(WH_CALLWNDPROCRET, CallWndRetProc, nullptr, GetCurrentThreadId());
    if (!s_createHook)
        s_createHook = SetWindowsHookEx(WH_CBT, CreateProc, nullptr, GetCurrentThreadId());
}

namespace {

// Splits the range until each piece has one colour, and recolours it.
void RecolorRange(HWND edit, LONG from, LONG to, bool madeForDark)
{
    CHARRANGE range = { from, to };
    SendMessage(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
    CHARFORMAT2A format = {};
    format.cbSize = sizeof(format);
    SendMessage(edit, EM_GETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    const bool uniform = (format.dwMask & CFM_COLOR) && (format.dwMask & CFM_BACKCOLOR);
    if (!uniform && to - from > 1) {
        const LONG middle = from + (to - from) / 2;
        RecolorRange(edit, from, middle, madeForDark);
        RecolorRange(edit, middle, to, madeForDark);
        return;
    }
    CHARFORMAT2A change = {};
    change.cbSize = sizeof(change);
    if ((format.dwMask & CFM_COLOR) && !(format.dwEffects & CFE_AUTOCOLOR)) {
        change.dwMask |= CFM_COLOR;
        change.crTextColor = Recolor(format.crTextColor, madeForDark);
    }
    if ((format.dwMask & CFM_BACKCOLOR) && !(format.dwEffects & CFE_AUTOBACKCOLOR)) {
        change.dwMask |= CFM_BACKCOLOR;
        change.crBackColor = Recolor(format.crBackColor, madeForDark);
    }
    if (change.dwMask) {
        SendMessage(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        SendMessage(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&change));
    }
}

} // namespace

void RecolorRichText(HWND edit, bool madeForDark)
{
    if (!RecolorNeeded(madeForDark)) return;
    const LONG length = static_cast<LONG>(SendMessage(edit, WM_GETTEXTLENGTH, 0, 0));
    const DWORD events = static_cast<DWORD>(SendMessage(edit, EM_SETEVENTMASK, 0, 0));
    CHARRANGE selection = {};
    SendMessage(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    POINT scroll = {};
    SendMessage(edit, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    SendMessage(edit, WM_SETREDRAW, FALSE, 0);
    // The colour for text typed next, and the colour runs already there.
    CHARFORMAT2A typing = {};
    typing.cbSize = sizeof(typing);
    SendMessage(edit, EM_GETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&typing));
    if (!(typing.dwEffects & CFE_AUTOCOLOR)) {
        typing.dwMask = CFM_COLOR;
        typing.crTextColor = Recolor(typing.crTextColor, madeForDark);
        SendMessage(edit, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&typing));
    }
    if (length > 0)
        RecolorRange(edit, 0, length, madeForDark);
    SendMessage(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessage(edit, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    SendMessage(edit, EM_SETEVENTMASK, 0, events);
    SendMessage(edit, WM_SETREDRAW, TRUE, 0);
}

void RethemeAll(bool wasDark)
{
    ApplyAppMode();
    EnumThreadWindows(GetCurrentThreadId(), [](HWND top, LPARAM wasDark) -> BOOL {
        if (GetWindowLong(top, GWL_STYLE) & WS_CAPTION)
            ThemeFrame(top);
        ThemeWindowTree(top);
        EnumChildWindows(top, [](HWND child, LPARAM wasDark) -> BOOL {
            if (!_strnicmp(ClassOf(child).c_str(), "RichEdit", 8))
                RecolorRichText(child, wasDark != 0);
            return TRUE;
        }, wasDark);
        RedrawWindow(top, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        return TRUE;
    }, wasDark);
}

} // namespace ui
