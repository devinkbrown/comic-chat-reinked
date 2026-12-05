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

enum class ThemeMode { System = 0, Light = 1, Dark = 2 };

// The accents offered besides the Windows one.
struct NamedAccent { const char* name; COLORREF color; };
extern const NamedAccent kAccents[];
extern const int kAccentCount;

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

bool DarkMode();            // the dark palette is in use
COLORREF TextFor(bool dark); // the text colour of the dark or light palette
bool HighContrast();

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
bool IsDark(COLORREF color);
// A colour picked for the other palette, made to read the same in this one.
COLORREF Recolor(COLORREF color, bool madeForDark);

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
// Text already in a rich edit control, coloured for the other palette,
// recoloured for this one (links and formatting are kept).
void RecolorRichText(HWND edit, bool madeForDark);
// Restyles every window of this thread, recolours the text in its rich edit
// controls, and repaints it.
void RethemeAll(bool wasDark);

} // namespace ui
