// uitheme.h: colours for the client's own interface.
//
// The interface has a light and a dark palette and an accent colour. The
// theme can follow Windows (light or dark apps, and the Windows accent) or be
// chosen. In high contrast every colour is the user's system colour instead.
// Art (the comic strip, balloons, bitmaps and their mask keys) and the IRC
// colour-code palette keep their own colours and do not use this.
#pragma once

#include <windows.h>

namespace ui {

// What a piece of text means, rather than which colour it is.
enum class Tone {
    Text,       // ordinary text
    Muted,      // timestamps, joins and other quiet detail
    Accent,     // the user's own name, selection-like emphasis
    Link,       // web links
    Info,       // replies from the server
    Notice,     // notices and topics
    Success,    // something worked
    Warning,    // something needs attention
    Error,      // something failed
};

// Light or dark as Windows has it, one of the two built-in palettes, or the
// user's own colours (which may have started from a preset).
enum class ThemeMode { System = 0, Light = 1, Dark = 2, Custom = 3 };
// Mica: Windows 11's backdrop, the desktop's colours faintly through the title
// bar (Windows' own title bar where Windows can't draw it).
enum class TitleBar { Theme = 0, Accent = 1, Windows = 2, Mica = 3 };
enum class Corners { Default = 0, Round = 1, Small = 2, Square = 3 };
enum class TabStyle { Underline = 0, Filled = 1 };
// How speech balloons are drawn in the comic view.
enum class BubbleStyle { Classic = 0, Rounded = 1, Square = 2, Soft = 3 };

// The colours a palette is made from; the rest are worked out from them.
struct Colors {
    COLORREF window;    // text areas
    COLORREF face;      // bars, buttons and dialogs
    COLORREF text;
    COLORREF muted;     // quiet text
    COLORREF border;    // dividers and control borders
};

struct ThemeSettings {
    ThemeMode mode = ThemeMode::System;
    COLORREF accent = CLR_INVALID;      // CLR_INVALID: the Windows accent
    Colors custom = {};                 // used in Custom mode
    char preset[32] = "";               // the preset the custom colours came from
    COLORREF link = CLR_INVALID;        // CLR_INVALID: worked out from the accent
    COLORREF selection = CLR_INVALID;   // likewise
    TitleBar titleBar = TitleBar::Mica;
    Corners corners = Corners::Default;
    TabStyle tabs = TabStyle::Underline;
    BubbleStyle bubbles = BubbleStyle::Classic;
    bool nickColors = true;             // each nickname in its own colour
    bool paperArt = false;              // comic art on white paper in any theme
};

// The accents offered besides the Windows one.
struct NamedAccent { const char* name; COLORREF color; };
extern const NamedAccent kAccents[];
extern const int kAccentCount;

// Ready-made palettes, each with an accent of its own.
struct ThemePreset { const char* name; Colors colors; COLORREF accent; };
extern const ThemePreset kPresets[];
extern const int kPresetCount;

const ThemeSettings& Settings();
// Saves the settings and tells the listener; the whole look follows.
void ApplyTheme(const ThemeSettings& settings);
// Settings for a preset, keeping the window options of these.
ThemeSettings WithPreset(const ThemeSettings& base, int preset);
// The preset these settings are, or -1.
int PresetOf(const ThemeSettings& settings);
Colors LightColors();
Colors DarkColors();
Colors CurrentColors();
// A theme file (an .ini) holding every setting; false if it can't be used.
bool ExportTheme(const char* path, const ThemeSettings& settings);
bool ImportTheme(const char* path, ThemeSettings& settings);

ThemeMode GetThemeMode();
// The chosen accent, or CLR_INVALID for the Windows accent.
COLORREF AccentChoice();
// Saves the choice and, when the look changes, tells the listener.
void SetTheme(ThemeMode mode, COLORREF accent);
void LoadTheme();
// Windows changed its light/dark or accent setting. True when the look
// changed (the listener has then been told).
bool SystemThemeChanged();
// Called after the look changes, with whether it was dark before.
void SetThemeListener(void (*listener)(bool wasDark));

bool DarkMode();            // the palette in use is a dark one
COLORREF PreviousText();    // the text colour before the last change
bool HighContrast();
// Behind comic art: white paper, or the window colour.
COLORREF ArtPaper();
// The balloon style, and the fill and outline the Soft style uses.
BubbleStyle Bubbles();
COLORREF BubbleFill();
COLORREF BubbleInk();

COLORREF Window();          // background of text areas
COLORREF WindowText();
COLORREF Face();            // background of bars, buttons and dialogs
COLORREF FaceText();
COLORREF Shadow();          // dividers and control borders
COLORREF Highlight();       // selection, default buttons, checked boxes
COLORREF HighlightText();
COLORREF Accent();          // the accent as chosen
// A system colour index (COLOR_WINDOW and so on) in the current palette.
COLORREF SysColor(int index);
HBRUSH SysBrush(int index);

// Blend b into a by percent (0 keeps a, 100 gives b).
COLORREF Mix(COLORREF a, COLORREF b, int percent);
// A disabled picture: grey and partly transparent, with smooth edges. (The
// old ILD_BLEND50 dither and DSS_DISABLED emboss made round icons look fuzzy.)
void DrawDisabledImage(HDC dc, HIMAGELIST list, int index, int x, int y);
void DrawDisabledIcon(HDC dc, HICON icon, int x, int y, int width, int height);
bool IsDark(COLORREF color);
// A colour picked for the previous palette, made to read the same in this
// one: its own colours map exactly, others swap light for dark if needed.
COLORREF Recolor(COLORREF color, bool madeForDark);
// Whether text coloured for the previous palette needs recolouring.
bool RecolorNeeded(bool madeForDark);

COLORREF ToneColor(Tone tone);

// A readable colour for a nickname, the same for the same name, chosen to
// stand out from the window background.
COLORREF NickColor(const char* nick);

// --- Windows and dialogs (uiwindows.cpp) ---

// A static with this id in any dialog is drawn as the dialog's heading.
constexpr int kHeadingId = 1336;

// Styles every dialog as it opens: colours, buttons, check boxes, tabs, the
// title bar. Call once on the user-interface thread.
void InstallThemeHooks();
// Styles a window and everything in it (scroll bars, lists, edits, tabs,
// the status bar) for the current palette.
void ThemeWindowTree(HWND top);
// The title bar and frame of a top-level window.
void ThemeFrame(HWND top);
// Whether title bars show Mica: the setting asks for it, Windows can draw it
// (Windows 11 22H2 and later) and high contrast is off.
bool MicaTitleBars();
// The interface's typeface: Segoe UI Variable, Windows 11's, where it is
// installed, otherwise Segoe UI.
const char* UiFaceName();
// Something for you arrived while the program is in the background: the
// taskbar button lights up and gets a badge until you come back to it.
void RequestAttention(HWND top, const char* why);
// You are back: the badge goes.
void ClearAttention(HWND top);
// A copy of an icon with a dot in the accent colour at its lower right, for
// the notification area. The caller destroys it.
HICON BadgedIcon(HICON base, int size);
// The frame Windows 11 gives a pane or text field, drawn in the border of
// `rect` (the pane is inside it, `border` pixels in): rounded, with
// `around` in the corners. A text field also gets a darker bottom edge, in
// the accent colour while you type in it.
void PaneFrame(HDC dc, const RECT& rect, int border, COLORREF around, COLORREF fill, bool field, bool focused);
// Text already in a rich edit control, coloured for the other palette,
// recoloured for this one (links and formatting are kept).
void RecolorRichText(HWND edit, bool madeForDark);
// Restyles every window of this thread, recolours the text in its rich edit
// controls, and repaints it.
void RethemeAll(bool wasDark);

} // namespace ui
