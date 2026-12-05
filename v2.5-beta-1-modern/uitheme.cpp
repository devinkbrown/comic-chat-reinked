#include "stdafx.h"
#include "uitheme.h"

#include <math.h>

namespace ui {
namespace {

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
    auto byte = [](double v) { return static_cast<BYTE>(v * 255 + 0.5); };
    return RGB(byte(Channel(p, q, h + 1.0 / 3)), byte(Channel(p, q, h)), byte(Channel(p, q, h - 1.0 / 3)));
}

double HueOf(COLORREF c)
{
    const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
    const double hi = max(r, max(g, b)), lo = min(r, min(g, b)), d = hi - lo;
    if (d <= 0) return 210;
    double h = hi == r ? fmod((g - b) / d, 6.0) : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
    h *= 60;
    return h < 0 ? h + 360 : h;
}

// A colour of the given hue that reads well on the window background:
// darker on light themes, lighter on dark ones.
COLORREF Readable(double hue, double saturation)
{
    return FromHsl(hue, saturation, IsDark(Window()) ? 0.72 : 0.36);
}

} // namespace

COLORREF Window() { return GetSysColor(COLOR_WINDOW); }
COLORREF WindowText() { return GetSysColor(COLOR_WINDOWTEXT); }
COLORREF Face() { return GetSysColor(COLOR_BTNFACE); }
COLORREF FaceText() { return GetSysColor(COLOR_BTNTEXT); }
COLORREF Shadow() { return GetSysColor(COLOR_BTNSHADOW); }
COLORREF Highlight() { return GetSysColor(COLOR_HIGHLIGHT); }

COLORREF Mix(COLORREF a, COLORREF b, int percent)
{
    auto blend = [percent](int x, int y) { return static_cast<BYTE>(x + (y - x) * percent / 100); };
    return RGB(blend(GetRValue(a), GetRValue(b)), blend(GetGValue(a), GetGValue(b)), blend(GetBValue(a), GetBValue(b)));
}

bool IsDark(COLORREF color) { return Luma(color) < 128; }

bool HighContrast()
{
    HIGHCONTRAST contrast = { sizeof(contrast) };
    return SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF ToneColor(Tone tone)
{
    // In high contrast every tone is the user's chosen text or link colour.
    if (HighContrast())
        return tone == Tone::Link || tone == Tone::Accent ? GetSysColor(COLOR_HOTLIGHT) : WindowText();
    const COLORREF link = GetSysColor(COLOR_HOTLIGHT);
    switch (tone) {
    case Tone::Muted:   return GetSysColor(COLOR_GRAYTEXT);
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
    const double linkHue = HueOf(GetSysColor(COLOR_HOTLIGHT));
    double hue = (hash % 300) + linkHue + 30;
    return Readable(hue, 0.50 + (hash >> 16) % 20 / 100.0);
}

} // namespace ui
