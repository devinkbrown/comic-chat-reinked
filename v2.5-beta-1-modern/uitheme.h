// uitheme.h: colours for the client's own interface.
//
// Every colour here comes from the Windows system colours, or is mixed from
// them, so the client follows the user's theme and high-contrast settings.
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

COLORREF Window();          // background of text areas
COLORREF WindowText();
COLORREF Face();            // background of bars and buttons
COLORREF FaceText();
COLORREF Shadow();          // dividers
COLORREF Highlight();       // the system selection colour

// Blend b into a by percent (0 keeps a, 100 gives b).
COLORREF Mix(COLORREF a, COLORREF b, int percent);
bool IsDark(COLORREF color);
bool HighContrast();

COLORREF ToneColor(Tone tone);

// A readable colour for a nickname, the same for the same name, chosen to
// stand out from the window background.
COLORREF NickColor(const char* nick);

} // namespace ui
