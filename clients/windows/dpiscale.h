#ifndef _DPISCALE_H_
#define _DPISCALE_H_

// MDI conversation views, the main frame and its docked controls share a monitor.
extern int g_screenDpi;
inline int DpiScale(int logicalPixels) { return ::MulDiv(logicalPixels, g_screenDpi, 96); }
constexpr UINT WM_CHAT_DPI_CHANGED = WM_APP + 0x373;

inline UINT ChatWindowDpi(HWND window)
{
    typedef UINT (WINAPI *WindowDpiFn)(HWND);
    static WindowDpiFn getDpi = reinterpret_cast<WindowDpiFn>(
        ::GetProcAddress(::GetModuleHandle(_T("user32.dll")), "GetDpiForWindow"));
    if (getDpi && window) {
        const UINT dpi = getDpi(window);
        if (dpi) return dpi;
    }
    HDC dc = ::GetDC(window);
    if (!dc) return 96;
    const int dpi = ::GetDeviceCaps(dc, LOGPIXELSX);
    ::ReleaseDC(window, dc);
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

inline void SetChatScreenTwips(CDC& dc)
{
    dc.SetMapMode(MM_ANISOTROPIC);
    dc.SetWindowExt(1440, 1440);
    dc.SetViewportExt(g_screenDpi, -g_screenDpi);
}

#endif
