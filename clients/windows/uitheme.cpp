#include "stdafx.h"
#include "uitheme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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

//                    window              face                text                muted               border
const ThemePreset kPresets[] = {
    { "Midnight", { RGB(18, 18, 21),   RGB(10, 10, 12),    RGB(232, 232, 238), RGB(138, 140, 150), RGB(42, 43, 50) },   RGB(88, 101, 242) },
    { "Slate",    { RGB(38, 43, 52),   RGB(29, 33, 41),    RGB(222, 228, 238), RGB(142, 152, 168), RGB(58, 65, 79) },   RGB(110, 150, 200) },
    { "Ocean",    { RGB(15, 34, 46),   RGB(10, 25, 35),    RGB(208, 228, 236), RGB(118, 150, 166), RGB(30, 56, 72) },   RGB(0, 172, 193) },
    { "Forest",   { RGB(31, 39, 33),   RGB(23, 29, 25),    RGB(220, 232, 222), RGB(138, 160, 144), RGB(50, 62, 53) },   RGB(76, 166, 96) },
    { "Plum",     { RGB(43, 33, 50),   RGB(33, 25, 39),    RGB(236, 225, 242), RGB(160, 140, 172), RGB(66, 52, 75) },   RGB(186, 104, 222) },
    { "Ember",    { RGB(40, 33, 29),   RGB(30, 25, 22),    RGB(242, 229, 218), RGB(168, 146, 130), RGB(65, 54, 47) },   RGB(232, 118, 46) },
    { "Contrast", { RGB(0, 0, 0),      RGB(0, 0, 0),       RGB(255, 255, 255), RGB(205, 205, 205), RGB(140, 140, 140) }, RGB(255, 214, 0) },
    { "Paper",    { RGB(251, 250, 246), RGB(238, 236, 229), RGB(32, 31, 29),   RGB(112, 110, 104), RGB(208, 205, 196) }, RGB(58, 92, 160) },
    { "Sand",     { RGB(253, 246, 227), RGB(238, 232, 213), RGB(56, 62, 66),   RGB(122, 124, 118), RGB(214, 206, 184) }, RGB(181, 137, 0) },
    { "Mint",     { RGB(244, 251, 248), RGB(228, 242, 236), RGB(22, 40, 34),   RGB(98, 124, 114),  RGB(194, 219, 209) }, RGB(0, 150, 110) },
};
const int kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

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

ThemeSettings s_settings;
Palette s_palette = kLight, s_previous = kLight;
bool s_dark = false, s_wasDark = false;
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

Colors ColorsOf(const Palette& p) { return { p.window, p.face, p.text, p.muted, p.shadow }; }

// A palette from its five colours; the 3D light and dark edges follow them.
Palette Build(const Colors& c)
{
    Palette p = { c.window, c.text, c.face, c.border, 0, 0, c.muted };
    if (IsDark(c.window)) {
        p.light = Mix(c.window, c.text, 8);
        p.dark = Mix(c.face, RGB(0, 0, 0), 45);
    } else {
        p.light = Mix(c.window, RGB(255, 255, 255), 70);
        p.dark = Mix(c.border, RGB(0, 0, 0), 25);
    }
    return p;
}

bool Same(const Palette& a, const Palette& b) { return memcmp(&a, &b, sizeof(a)) == 0; }
bool Same(const Colors& a, const Colors& b) { return memcmp(&a, &b, sizeof(a)) == 0; }

void ResetBrushes()
{
    for (HBRUSH& brush : s_brushes) {
        if (brush) DeleteObject(brush);
        brush = nullptr;
    }
}

// Works out the palette from the settings and Windows' own.
void Resolve()
{
    s_windowsAccent = WindowsAccent();
    switch (s_settings.mode) {
    case ThemeMode::Light:  s_palette = kLight; break;
    case ThemeMode::Dark:   s_palette = kDark; break;
    case ThemeMode::Custom: s_palette = Build(s_settings.custom); break;
    default:                s_palette = WindowsAppsDark() ? kDark : kLight; break;
    }
    s_dark = IsDark(s_palette.window);
    ResetBrushes();
}

void Notify()
{
    if (s_listener) s_listener(s_wasDark);
}

// Remembers the look before a change, for recolouring what was drawn in it.
void Remember()
{
    s_previous = s_palette;
    s_wasDark = s_dark;
}

// --- Saving ---

DWORD ReadDword(const char* name, DWORD fallback)
{
    DWORD value = fallback, size = sizeof(value);
    if (RegGetValueA(HKEY_CURRENT_USER, kThemeKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return fallback;
    return value;
}

void WriteDword(const char* name, DWORD value)
{
    RegSetKeyValueA(HKEY_CURRENT_USER, kThemeKey, name, REG_DWORD, &value, sizeof(value));
}

void Save(const ThemeSettings& t)
{
    WriteDword("Mode", static_cast<DWORD>(t.mode));
    WriteDword("Accent", t.accent);
    WriteDword("Window", t.custom.window);
    WriteDword("Face", t.custom.face);
    WriteDword("Text", t.custom.text);
    WriteDword("Muted", t.custom.muted);
    WriteDword("Border", t.custom.border);
    WriteDword("Link", t.link);
    WriteDword("Selection", t.selection);
    WriteDword("TitleBar", static_cast<DWORD>(t.titleBar));
    WriteDword("Corners", static_cast<DWORD>(t.corners));
    WriteDword("Tabs", static_cast<DWORD>(t.tabs));
    WriteDword("Bubbles", static_cast<DWORD>(t.bubbles));
    WriteDword("NickColors", t.nickColors);
    WriteDword("PaperArt", t.paperArt);
    RegSetKeyValueA(HKEY_CURRENT_USER, kThemeKey, "Preset", REG_SZ, t.preset, static_cast<DWORD>(strlen(t.preset) + 1));
}

// Keeps settings read from outside within what the program understands.
void Clamp(ThemeSettings& t)
{
    if (static_cast<DWORD>(t.mode) > 3) t.mode = ThemeMode::System;
    if (static_cast<DWORD>(t.titleBar) > 3) t.titleBar = TitleBar::Mica;
    if (static_cast<DWORD>(t.corners) > 3) t.corners = Corners::Default;
    if (static_cast<DWORD>(t.tabs) > 1) t.tabs = TabStyle::Underline;
    if (static_cast<DWORD>(t.bubbles) > 3) t.bubbles = BubbleStyle::Classic;
    auto color = [](COLORREF& c) { if (c != CLR_INVALID) c &= 0xFFFFFF; };
    color(t.accent);
    color(t.link);
    color(t.selection);
    t.custom.window &= 0xFFFFFF;
    t.custom.face &= 0xFFFFFF;
    t.custom.text &= 0xFFFFFF;
    t.custom.muted &= 0xFFFFFF;
    t.custom.border &= 0xFFFFFF;
    t.preset[sizeof(t.preset) - 1] = '\0';
}

// --- Theme files ---

void PutColor(const char* path, const char* key, COLORREF c)
{
    char text[16] = "auto";
    if (c != CLR_INVALID)
        sprintf_s(text, "#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    WritePrivateProfileStringA("Theme", key, text, path);
}

COLORREF GetColor(const char* path, const char* key, COLORREF fallback)
{
    char text[32] = "";
    GetPrivateProfileStringA("Theme", key, "", text, sizeof(text), path);
    unsigned r, g, b;
    if (!_stricmp(text, "auto")) return CLR_INVALID;
    if (sscanf_s(text, "#%02x%02x%02x", &r, &g, &b) == 3) return RGB(r, g, b);
    return fallback;
}

const char* const kModeNames[] = { "system", "light", "dark", "custom" };
const char* const kTitleNames[] = { "theme", "accent", "windows", "mica" };
const char* const kCornerNames[] = { "default", "round", "small", "square" };
const char* const kTabNames[] = { "underline", "filled" };
const char* const kBubbleNames[] = { "classic", "rounded", "square", "soft" };

template <size_t N>
int IndexOf(const char* const (&names)[N], const char* value, int fallback)
{
    for (size_t i = 0; i < N; ++i)
        if (!_stricmp(names[i], value)) return static_cast<int>(i);
    return fallback;
}

} // namespace

const ThemeSettings& Settings() { return s_settings; }
ThemeMode GetThemeMode() { return s_settings.mode; }
COLORREF AccentChoice() { return s_settings.accent; }
void SetThemeListener(void (*listener)(bool)) { s_listener = listener; }
Colors LightColors() { return ColorsOf(kLight); }
Colors DarkColors() { return ColorsOf(kDark); }
Colors CurrentColors() { return ColorsOf(s_palette); }

void LoadTheme()
{
    ThemeSettings t;
    t.mode = static_cast<ThemeMode>(ReadDword("Mode", 0));
    t.accent = ReadDword("Accent", CLR_INVALID);
    const Colors dark = DarkColors();
    t.custom.window = ReadDword("Window", dark.window);
    t.custom.face = ReadDword("Face", dark.face);
    t.custom.text = ReadDword("Text", dark.text);
    t.custom.muted = ReadDword("Muted", dark.muted);
    t.custom.border = ReadDword("Border", dark.border);
    t.link = ReadDword("Link", CLR_INVALID);
    t.selection = ReadDword("Selection", CLR_INVALID);
    t.titleBar = static_cast<TitleBar>(ReadDword("TitleBar", static_cast<DWORD>(TitleBar::Mica)));
    t.corners = static_cast<Corners>(ReadDword("Corners", 0));
    t.tabs = static_cast<TabStyle>(ReadDword("Tabs", 0));
    t.bubbles = static_cast<BubbleStyle>(ReadDword("Bubbles", 0));
    t.nickColors = ReadDword("NickColors", 1) != 0;
    t.paperArt = ReadDword("PaperArt", 0) != 0;
    DWORD size = sizeof(t.preset);
    if (RegGetValueA(HKEY_CURRENT_USER, kThemeKey, "Preset", RRF_RT_REG_SZ, nullptr, t.preset, &size) != ERROR_SUCCESS)
        t.preset[0] = '\0';
    Clamp(t);
    s_settings = t;
    Resolve();
    Remember();
}

void ApplyTheme(const ThemeSettings& settings)
{
    Remember();
    s_settings = settings;
    Clamp(s_settings);
    Save(s_settings);
    Resolve();
    Notify();
}

void SetTheme(ThemeMode mode, COLORREF accent)
{
    ThemeSettings t = s_settings;
    t.mode = mode;
    t.accent = accent;
    ApplyTheme(t);
}

ThemeSettings WithPreset(const ThemeSettings& base, int preset)
{
    ThemeSettings t = base;
    if (preset < 0 || preset >= kPresetCount) return t;
    t.mode = ThemeMode::Custom;
    t.custom = kPresets[preset].colors;
    t.accent = kPresets[preset].accent;
    t.link = t.selection = CLR_INVALID;
    strncpy_s(t.preset, kPresets[preset].name, _TRUNCATE);
    return t;
}

int PresetOf(const ThemeSettings& t)
{
    if (t.mode != ThemeMode::Custom) return -1;
    for (int i = 0; i < kPresetCount; ++i)
        if (!strcmp(t.preset, kPresets[i].name) && Same(t.custom, kPresets[i].colors))
            return i;
    return -1;
}

bool ExportTheme(const char* path, const ThemeSettings& t)
{
    DeleteFileA(path);
    if (!WritePrivateProfileStringA("Theme", "Mode", kModeNames[static_cast<int>(t.mode)], path))
        return false;
    WritePrivateProfileStringA("Theme", "Preset", t.preset, path);
    PutColor(path, "Background", t.custom.window);
    PutColor(path, "Panels", t.custom.face);
    PutColor(path, "Text", t.custom.text);
    PutColor(path, "MutedText", t.custom.muted);
    PutColor(path, "Borders", t.custom.border);
    PutColor(path, "Accent", t.accent);
    PutColor(path, "Links", t.link);
    PutColor(path, "Selection", t.selection);
    WritePrivateProfileStringA("Theme", "TitleBar", kTitleNames[static_cast<int>(t.titleBar)], path);
    WritePrivateProfileStringA("Theme", "Corners", kCornerNames[static_cast<int>(t.corners)], path);
    WritePrivateProfileStringA("Theme", "Tabs", kTabNames[static_cast<int>(t.tabs)], path);
    WritePrivateProfileStringA("Theme", "Bubbles", kBubbleNames[static_cast<int>(t.bubbles)], path);
    WritePrivateProfileStringA("Theme", "NicknameColors", t.nickColors ? "yes" : "no", path);
    const BOOL written = WritePrivateProfileStringA("Theme", "PaperArt", t.paperArt ? "yes" : "no", path);
    WritePrivateProfileStringA(nullptr, nullptr, nullptr, path);   // flush (this always returns FALSE)
    return written != FALSE;
}

bool ImportTheme(const char* path, ThemeSettings& t)
{
    char text[64] = "";
    if (!GetPrivateProfileStringA("Theme", "Mode", "", text, sizeof(text), path))
        return false;
    ThemeSettings in = t;
    in.mode = static_cast<ThemeMode>(IndexOf(kModeNames, text, 3));
    GetPrivateProfileStringA("Theme", "Preset", "", in.preset, sizeof(in.preset), path);
    in.custom.window = GetColor(path, "Background", in.custom.window);
    in.custom.face = GetColor(path, "Panels", in.custom.face);
    in.custom.text = GetColor(path, "Text", in.custom.text);
    in.custom.muted = GetColor(path, "MutedText", in.custom.muted);
    in.custom.border = GetColor(path, "Borders", in.custom.border);
    // The palette's own colours can't be "auto".
    const Colors fallback = DarkColors();
    if (in.custom.window == CLR_INVALID) in.custom.window = fallback.window;
    if (in.custom.face == CLR_INVALID) in.custom.face = fallback.face;
    if (in.custom.text == CLR_INVALID) in.custom.text = fallback.text;
    if (in.custom.muted == CLR_INVALID) in.custom.muted = fallback.muted;
    if (in.custom.border == CLR_INVALID) in.custom.border = fallback.border;
    in.accent = GetColor(path, "Accent", in.accent);
    in.link = GetColor(path, "Links", in.link);
    in.selection = GetColor(path, "Selection", in.selection);
    GetPrivateProfileStringA("Theme", "TitleBar", "", text, sizeof(text), path);
    in.titleBar = static_cast<TitleBar>(IndexOf(kTitleNames, text, static_cast<int>(in.titleBar)));
    GetPrivateProfileStringA("Theme", "Corners", "", text, sizeof(text), path);
    in.corners = static_cast<Corners>(IndexOf(kCornerNames, text, static_cast<int>(in.corners)));
    GetPrivateProfileStringA("Theme", "Tabs", "", text, sizeof(text), path);
    in.tabs = static_cast<TabStyle>(IndexOf(kTabNames, text, static_cast<int>(in.tabs)));
    GetPrivateProfileStringA("Theme", "Bubbles", "", text, sizeof(text), path);
    in.bubbles = static_cast<BubbleStyle>(IndexOf(kBubbleNames, text, static_cast<int>(in.bubbles)));
    GetPrivateProfileStringA("Theme", "NicknameColors", in.nickColors ? "yes" : "no", text, sizeof(text), path);
    in.nickColors = !_stricmp(text, "yes");
    GetPrivateProfileStringA("Theme", "PaperArt", in.paperArt ? "yes" : "no", text, sizeof(text), path);
    in.paperArt = !_stricmp(text, "yes");
    Clamp(in);
    t = in;
    return true;
}

bool SystemThemeChanged()
{
    const Palette before = s_palette;
    const COLORREF accentBefore = Accent();
    Remember();
    Resolve();
    if (Same(before, s_palette) && accentBefore == Accent())
        return false;
    Notify();
    return true;
}

bool DarkMode() { return s_dark && !HighContrast(); }

COLORREF PreviousText() { return HighContrast() ? GetSysColor(COLOR_WINDOWTEXT) : s_previous.text; }

COLORREF ArtPaper() { return s_settings.paperArt || HighContrast() ? RGB(255, 255, 255) : Window(); }

BubbleStyle Bubbles() { return HighContrast() ? BubbleStyle::Classic : s_settings.bubbles; }

// Soft balloons: a pale wash of the accent, outlined in a deep shade of it.
COLORREF BubbleFill() { return Mix(Accent(), RGB(255, 255, 255), 86); }
COLORREF BubbleInk() { return Mix(Accent(), RGB(0, 0, 0), 45); }

bool HighContrast()
{
    HIGHCONTRAST contrast = { sizeof(contrast) };
    return SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF Accent() { return s_settings.accent != CLR_INVALID ? s_settings.accent : s_windowsAccent; }

COLORREF SysColor(int index)
{
    if (HighContrast())
        return GetSysColor(index);
    const Palette& p = s_palette;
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
    case COLOR_MENUHILIGHT:
        return s_settings.selection != CLR_INVALID ? s_settings.selection : AccentBetween(0.30, 0.48);
    case COLOR_HIGHLIGHTTEXT:
        return IsDark(SysColor(COLOR_HIGHLIGHT)) ? RGB(255, 255, 255) : RGB(0, 0, 0);
    case COLOR_HOTLIGHT:
        if (s_settings.link != CLR_INVALID) return s_settings.link;
        return s_dark ? AccentBetween(0.66, 0.80) : AccentBetween(0.25, 0.42);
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

void DrawDisabledImage(HDC dc, HIMAGELIST list, int index, int x, int y)
{
    IMAGELISTDRAWPARAMS draw = { sizeof(draw) };
    draw.himl = list;
    draw.i = index;
    draw.hdcDst = dc;
    draw.x = x;
    draw.y = y;
    draw.rgbBk = CLR_NONE;
    draw.rgbFg = CLR_NONE;
    draw.fStyle = ILD_TRANSPARENT;
    draw.fState = ILS_SATURATE | ILS_ALPHA;
    draw.Frame = 110;   // about 43% opaque
    if (!ImageList_DrawIndirect(&draw))
        ImageList_DrawEx(list, index, dc, x, y, 0, 0, CLR_NONE, CLR_NONE, ILD_TRANSPARENT);
}

void DrawDisabledIcon(HDC dc, HICON icon, int x, int y, int width, int height)
{
    HIMAGELIST list = ImageList_Create(width, height, ILC_COLOR32, 1, 0);
    if (list && ImageList_AddIcon(list, icon) == 0)
        DrawDisabledImage(dc, list, 0, x, y);
    else
        DrawIconEx(dc, x, y, icon, width, height, 0, nullptr, DI_NORMAL);
    if (list) ImageList_Destroy(list);
}

bool IsDark(COLORREF color) { return Luma(color) < 128; }

bool RecolorNeeded(bool madeForDark)
{
    return madeForDark != DarkMode() || !Same(s_previous, s_palette);
}

COLORREF Recolor(COLORREF color, bool madeForDark)
{
    if (color == CLR_INVALID)
        return color;
    // The palettes' own colours map onto each other exactly.
    const Palette& from = s_previous;
    const Palette& to = s_palette;
    if (color == from.window) return to.window;
    if (color == from.text) return to.text;
    if (color == from.face) return to.face;
    if (color == from.muted) return to.muted;
    if (color == from.shadow) return to.shadow;
    if (madeForDark == DarkMode())
        return color;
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
    if (HighContrast() || !nick || !s_settings.nickColors) return WindowText();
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
