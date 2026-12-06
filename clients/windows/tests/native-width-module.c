#include <windows.h>

// The optional module native-width loads in place of WININET.DLL; it only needs
// one named entry for the loader to find.
BOOL WINAPI InternetCanonicalizeUrlA(LPCSTR url, LPSTR buffer, LPDWORD length, DWORD flags)
{
    (void)url; (void)buffer; (void)length; (void)flags;
    return FALSE;
}
