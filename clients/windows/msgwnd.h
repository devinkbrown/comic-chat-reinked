// msgwnd.h: the program's own message window, in place of the Windows
// message box.
#pragma once

#include <windows.h>

// Asks or tells something in a window drawn like the rest of the interface
// (light or dark, the accent colour, a footer of buttons). It takes the same
// MB_ flags as MessageBox (buttons, icon, default button, MB_TOPMOST,
// MB_SETFOREGROUND) and returns the same IDOK, IDYES and so on. Ctrl+C copies
// the message.
int ChatMessageWindow(HWND owner, LPCSTR text, LPCSTR caption, UINT type);
