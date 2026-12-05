#include "stdafx.h"
#include "uitheme.h"

#include <math.h>

namespace ui {

const NamedAccent kAccents[] = {
    { "&Blue",     RGB(0, 120, 212) },
    { "&Teal",     RGB(0, 153, 153) },
    { "&Green",    RGB(16, 137, 62) },
    { "&Purple",   RGB(135, 100, 184) },
    { "P&ink",     RGB(227, 0, 140) },
    { "&Red",      RGB(209, 52, 56) },
    { "&Orange",   RGB(202, 80, 16) },
    { "Gr&aphite", RGB(105, 121, 126) },
};
const int kAccentCount = sizeof(kAccents) / sizeof(kAccents[0]);

namespace {

const char kThemeKey[] = "Software\\Microsoft\\Microsoft Comic Chat\\Theme";

struct Palette {
    COLORREF window, text, face, shadow, light, dark, muted;
};

// Light: white text areas on a soft grey face. Dark: text areas a step
// lighter than the bars around them, as dark apps usually do.
const Palette kLight = { RGB(255, 255, 255), RGB(27, 27, 31), RGB(243, 243, 245), RGB(213, 213, 219),
                         RGB(255, 255, 255), RGB(160, 160, 168), RGB(108, 108, 118) };
const Palette kDark  = { RGB(43, 45, 49), RGB(229, 230, 234), RGB(32, 33, 36), RGB(62, 64, 70),
                         RGB(56, 58, 63), RGB(18, 18, 20), RGB(150, 152, 160) };

ThemeMode s_mode = ThemeMode::System;
COLORREF s_accentChoice = CLR_INVALID;
bool s_dark = false;
COLORREF s_windowsAccent = RGB(0, 120, 212);
void (*s_listener)(bool) = nullptr;
HBRUSH s_brushes[COLOR_MENUBAR + 1] = {};

int Luma(COLORREF c)
{
    return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
}

double Channel(double p, double q, double t)
{
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 1.0 / 2) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

COLORREF FromHsl(double hue, double saturation, double lightness)
{
    const double h = fmod(hue, 360.0) / 360.0;
    const double q = lightness < 0.5 ? lightness * (1 + saturation)
                                     : lightness + saturation - lightness * saturation;
    const double p = 2 * lightness - q;
    auto byte = [](double v) { return static_cast<BYTE>(max(0.0, min(1.0, v)) * 255 + 0.5); };
    return RGB(byte(Channel(p, q, h + 1.0 / 3)), byte(Channel(p, q, h)), byte(Channel(p, q, h - 1.0 / 3)));
}

void ToHsl(COLORREF c, double& hue, double& saturation, double& lightness)
{
    const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
    const double hi = max(r, max(g, b)), lo = min(r, min(g, b)), d = hi - lo;
    lightness = (hi + lo) / 2;
    if (d <= 0) { hue = 210; saturation = 0; return; }
    saturation = lightness > 0.5 ? d / (2 - hi - lo) : d / (hi + lo);
    double h = hi == r ? fmod((g - b) / d, 6.0) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    h *= 60;
    hue = h < 0 ? h + 360 : h;
}

double HueOf(COLORREF c)
{
    double h, s, l;
    ToHsl(c, h, s, l);
    return h;
}

// The accent at a lightness between lo and hi.
COLORREF AccentBetween(double lo, double hi)
{
    double h, s, l;
    ToHsl(Accent(), h, s, l);
    if (l >= lo && l <= hi) return Accent();
    return FromHsl(h, s, l < lo ? lo : hi);
}

// A colour of the given hue that reads well on the window background:
// darker on light themes, lighter on dark ones.
COLORREF Readable(double hue, double saturation)
{
    return FromHsl(hue, saturation, IsDark(Window()) ? 0.72 : 0.36);
}

bool WindowsAppsDark()
{
    DWORD light = 1, size = sizeof(light);
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     "AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) != ERROR_SUCCESS)
        return false;
    return light == 0;
}

COLORREF WindowsAccent()
{
    DWORD accent = 0, size = sizeof(accent);
    // AccentColor is 0xAABBGGRR, the same order as a COLORREF.
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\DWM", "AccentColor",
                     RRF_RT_REG_DWORD, nullptr, &accent, &size) == ERROR_SUCCESS)
        return accent & 0xFFFFFF;
    return RGB(0, 120, 212);
}

const Palette& Current() { return s_dark ? kDark : kLight; }

void ResetBrushes()
{
    for (HBRUSH& brush : s_brushes) {
        if (brush) DeleteObject(brush);
        brush = nullptr;
    }
}

// Works out the palette; true when it differs from before.
bool Resolve()
{
    const bool dark = s_mode == ThemeMode::Dark || (s_mode == ThemeMode::System && WindowsAppsDark());
    const COLORREF accent = WindowsAccent();
    const bool changed = dark != s_dark || accent != s_windowsAccent;
    s_dark = dark;
    s_windowsAccent = accent;
    ResetBrushes();
    return changed;
}

void Notify(bool wasDark)
{
    if (s_listener) s_listener(wasDark);
}

} // namespace

ThemeMode GetThemeMode() { return s_mode; }
COLORREF AccentChoice() { return s_accentChoice; }
void SetThemeListener(void (*listener)(bool)) { s_listener = listener; }

void LoadTheme()
{
    DWORD mode = 0, accent = CLR_INVALID, size = sizeof(DWORD);
    RegGetValueA(HKEY_CURRENT_USER, kThemeKey, "Mode", RRF_RT_REG_DWORD, nullptr, &mode, &size);
    size = sizeof(DWORD);
    RegGetValueA(HKEY_CURRENT_USER, kThemeKey, "Accent", RRF_RT_REG_DWORD, nullptr, &accent, &size);
    s_mode = mode <= 2 ? static_cast<ThemeMode>(mode) : ThemeMode::System;
    s_accentChoice = accent;
    Resolve();
}

void SetTheme(ThemeMode mode, COLORREF accent)
{
    const bool wasDark = s_dark;
    const COLORREF wasAccent = Accent();
    s_mode = mode;
    s_accentChoice = accent;
    DWORD value = static_cast<DWORD>(mode);
    RegSetKeyValueA(HKEY_CURRENT_USER, kThemeKey, "Mode", REG_DWORD, &value, sizeof(value));
    value = accent;
    RegSetKeyValueA(HKEY_CURRENT_USER, kThemeKey, "Accent", REG_DWORD, &value, sizeof(value));
    Resolve();
    if (wasDark != s_dark || wasAccent != Accent())
        Notify(wasDark);
}

bool SystemThemeChanged()
{
    const bool wasDark = s_dark;
    const COLORREF wasAccent = Accent();
    Resolve();
    if (wasDark == s_dark && wasAccent == Accent())
        return false;
    Notify(wasDark);
    return true;
}

bool DarkMode() { return s_dark && !HighContrast(); }

COLORREF TextFor(bool dark) { return HighContrast() ? GetSysColor(COLOR_WINDOWTEXT) : (dark ? kDark : kLight).text; }

bool HighContrast()
{
    HIGHCONTRAST contrast = { sizeof(contrast) };
    return SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF Accent() { return s_accentChoice != CLR_INVALID ? s_accentChoice : s_windowsAccent; }

COLORREF SysColor(int index)
{
    if (HighContrast())
        return GetSysColor(index);
    const Palette& p = Current();
    switch (index) {
    case COLOR_WINDOW:          return p.window;
    case COLOR_WINDOWTEXT:
    case COLOR_BTNTEXT:
    case COLOR_MENUTEXT:
    case COLOR_CAPTIONTEXT:
    case COLOR_INFOTEXT:        return p.text;
    case COLOR_BTNFACE:
    case COLOR_MENU:
    case COLOR_MENUBAR:
    case COLOR_APPWORKSPACE:
    case COLOR_INFOBK:          return p.face;
    case COLOR_BTNSHADOW:
    case COLOR_WINDOWFRAME:
    case COLOR_ACTIVEBORDER:
    case COLOR_INACTIVEBORDER:  return p.shadow;
    case COLOR_3DLIGHT:
    case COLOR_BTNHIGHLIGHT:    return p.light;
    case COLOR_3DDKSHADOW:      return p.dark;
    case COLOR_GRAYTEXT:
    case COLOR_INACTIVECAPTIONTEXT: return p.muted;
    case COLOR_HIGHLIGHT:
    case COLOR_MENUHILIGHT:     return AccentBetween(0.30, 0.48);
    case COLOR_HIGHLIGHTTEXT:   return RGB(255, 255, 255);
    case COLOR_HOTLIGHT:        return s_dark ? AccentBetween(0.66, 0.80) : AccentBetween(0.25, 0.42);
    default:                    return GetSysColor(index);
    }
}

HBRUSH SysBrush(int index)
{
    if (HighContrast() || index < 0 || index > COLOR_MENUBAR)
        return GetSysColorBrush(index);
    if (!s_brushes[index])
        s_brushes[index] = CreateSolidBrush(SysColor(index));
    return s_brushes[index];
}

COLORREF Window() { return SysColor(COLOR_WINDOW); }
COLORREF WindowText() { return SysColor(COLOR_WINDOWTEXT); }
COLORREF Face() { return SysColor(COLOR_BTNFACE); }
COLORREF FaceText() { return SysColor(COLOR_BTNTEXT); }
COLORREF Shadow() { return SysColor(COLOR_BTNSHADOW); }
COLORREF Highlight() { return SysColor(COLOR_HIGHLIGHT); }
COLORREF HighlightText() { return SysColor(COLOR_HIGHLIGHTTEXT); }

COLORREF Mix(COLORREF a, COLORREF b, int percent)
{
    auto blend = [percent](int x, int y) { return static_cast<BYTE>(x + (y - x) * percent / 100); };
    return RGB(blend(GetRValue(a), GetRValue(b)), blend(GetGValue(a), GetGValue(b)), blend(GetBValue(a), GetBValue(b)));
}

bool IsDark(COLORREF color) { return Luma(color) < 128; }

COLORREF Recolor(COLORREF color, bool madeForDark)
{
    if (madeForDark == DarkMode() || color == CLR_INVALID)
        return color;
    // The palettes' own colours map onto each other exactly.
    const Palette& from = madeForDark ? kDark : kLight;
    const Palette& to = madeForDark ? kLight : kDark;
    if (color == from.window) return to.window;
    if (color == from.text) return to.text;
    if (color == from.face) return to.face;
    if (color == from.muted) return to.muted;
    if (color == from.shadow) return to.shadow;
    // Anything else keeps its hue and swaps light for dark.
    double h, s, l;
    ToHsl(color, h, s, l);
    return FromHsl(h, s, 1.0 - l);
}

COLORREF ToneColor(Tone tone)
{
    // In high contrast every tone is the user's chosen text or link colour.
    if (HighContrast())
        return tone == Tone::Link || tone == Tone::Accent ? GetSysColor(COLOR_HOTLIGHT) : WindowText();
    const COLORREF link = SysColor(COLOR_HOTLIGHT);
    switch (tone) {
    case Tone::Muted:   return SysColor(COLOR_GRAYTEXT);
    case Tone::Accent:
    case Tone::Link:    return link;
    case Tone::Info:    return Mix(WindowText(), link, 60);
    case Tone::Notice:  return Readable(HueOf(link) + 150, 0.45);
    case Tone::Success: return Readable(140, 0.55);
    case Tone::Warning: return Readable(35, 0.75);
    case Tone::Error:   return Readable(0, 0.65);
    case Tone::Text:
    default:            return WindowText();
    }
}

COLORREF NickColor(const char* nick)
{
    if (HighContrast() || !nick) return WindowText();
    // FNV-1a, case-insensitive, so a name keeps its colour.
    unsigned hash = 2166136261u;
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(nick); *c; ++c) {
        hash ^= static_cast<unsigned char>(tolower(*c));
        hash *= 16777619u;
    }
    // Spread the hues out and avoid the band closest to the link colour.
    const double linkHue = HueOf(SysColor(COLOR_HOTLIGHT));
    double hue = (hash % 300) + linkHue + 30;
    return Readable(hue, 0.50 + (hash >> 16) % 20 / 100.0);
}

} // namespace ui
