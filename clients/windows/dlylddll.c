//*********************************************************************
//*                  Microsoft Windows                               **
//*            Copyright(c) Microsoft Corp., 1994-1996               **
//*********************************************************************
//
// DLYLDDLL.C - uses macros for delay loading of DLLs
//

#include "dlylddll.h"

// Retain a single reference even if two consumers first request the same DLL together.
BOOL ChatEnsureOptionalModule(HMODULE* slot, LPCTSTR name)
{
    HMODULE existing = (HMODULE)InterlockedCompareExchangePointer((PVOID volatile*)slot, NULL, NULL);
    HMODULE loaded;
    if (existing != NULL)
        return TRUE;
    loaded = LoadLibrary(name);
    if (loaded == NULL)
        return FALSE;
    existing = (HMODULE)InterlockedCompareExchangePointer((PVOID volatile*)slot, loaded, NULL);
    if (existing != NULL)
        FreeLibrary(loaded);
    return TRUE;
}

static FARPROC ChatFindOptionalEntry(HMODULE* module, LPCTSTR dll, LPCSTR name, PVOID volatile* cache)
{
    FARPROC entry = (FARPROC)InterlockedCompareExchangePointer(cache, NULL, NULL);
    if (entry != NULL)
        return entry;
    if (!ChatEnsureOptionalModule(module, dll))
        return NULL;
    entry = GetProcAddress(*module, name);
    if (entry != NULL)
        InterlockedCompareExchangePointer(cache, (PVOID)entry, NULL);
    return entry;
}

#define DELAY_LOAD(module, dll, result, name, args, call)                        \
result WINAPI name args                                                         \
{                                                                               \
    typedef result (WINAPI *EntryPoint) args;                                   \
    static PVOID volatile cache = NULL;                                         \
    EntryPoint entry = (EntryPoint)ChatFindOptionalEntry(&module, TEXT(#dll),   \
                                                          #name, &cache);       \
    return entry != NULL ? entry call : (result)0;                              \
}

//--------- wininet.dll ----------------

HINSTANCE g_hinstWinInet = NULL;
const TCHAR c_tszWinInetDLL[] = TEXT("WININET.DLL");

DELAY_LOAD(g_hinstWinInet, WININET.DLL, BOOL, InternetCanonicalizeUrlA,
           (LPCSTR lpszUrl, LPSTR lpszBuffer, LPDWORD lpdwBufferLength, DWORD dwFlags),
           (lpszUrl, lpszBuffer, lpdwBufferLength, dwFlags));

DELAY_LOAD(g_hinstWinInet, WININET.DLL, BOOL, InternetCanonicalizeUrlW,
           (LPCWSTR lpszUrl, LPWSTR lpszBuffer, LPDWORD lpdwBufferLength, DWORD dwFlags),
           (lpszUrl, lpszBuffer, lpdwBufferLength, dwFlags));
