//*********************************************************************
//*                  Microsoft Windows                               **
//*            Copyright(c) Microsoft Corp., 1994-1996               **
//*********************************************************************
//
// DLYLDDLL.C - uses macros for delay loading of DLLs
//

#include "dlylddll.h"
#include "msconf.h"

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

//--------- msrating.dll ----------------

HINSTANCE g_hinstRatings = NULL;
const TCHAR c_tszRatingsDLL[] = TEXT("MSRATING.DLL");

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingAccessDeniedDialog,
           (HWND hwndParent, LPCTSTR pszUsername, LPCTSTR pszContentDescription, LPVOID pRatingDetails),
           (hwndParent,pszUsername,pszContentDescription,pRatingDetails));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingCheckUserAccess,
           (LPCTSTR pszUsername, LPCTSTR pszURL, LPCTSTR pszRatingInfo, LPBYTE pData, DWORD cbData, LPVOID *ppRatingDetails),
           (pszUsername, pszURL, pszRatingInfo, pData, cbData, ppRatingDetails));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingEnable,
           (HWND hwndParent, LPCSTR pszUsername, BOOL fEnable),
           (hwndParent,pszUsername,fEnable));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingEnabledQuery,
           (), ());

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingFreeDetails,
           (LPVOID pRatingDetails),
	    (pRatingDetails));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingObtainCancel,
           (HANDLE hRatingObtainQuery),
	    (hRatingObtainQuery));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingObtainQuery,
           (LPCTSTR pszTargetURL, DWORD dwUserData,void (*fCallback)(DWORD dwUserData, HRESULT hr, LPCTSTR pszRating, void *lpvRatingDetails), HANDLE *phRatingObtainQuery ),
	    (pszTargetURL, dwUserData, fCallback, phRatingObtainQuery));

DELAY_LOAD(g_hinstRatings, MSRATING.DLL, HRESULT, RatingSetupUI,
           (HWND hDlg, LPCSTR pszUsername),
           (hDlg, pszUsername));



//--------- wininet.dll ----------------

HINSTANCE g_hinstWinInet = NULL;
const TCHAR c_tszWinInetDLL[] = TEXT("WININET.DLL");

DELAY_LOAD(g_hinstWinInet, WININET.DLL, BOOL, InternetCanonicalizeUrlA,
           (LPCSTR lpszUrl, LPSTR lpszBuffer, LPDWORD lpdwBufferLength, DWORD dwFlags),
           (lpszUrl, lpszBuffer, lpdwBufferLength, dwFlags));

DELAY_LOAD(g_hinstWinInet, WININET.DLL, BOOL, InternetCanonicalizeUrlW,
           (LPCWSTR lpszUrl, LPWSTR lpszBuffer, LPDWORD lpdwBufferLength, DWORD dwFlags),
           (lpszUrl, lpszBuffer, lpdwBufferLength, dwFlags));


//--------- msconf.dll ----------------

HINSTANCE g_hinstMSConf = NULL;
const TCHAR c_tszMSConfDLL[] = TEXT("MSCONF.DLL");


DELAY_LOAD(g_hinstMSConf, MSCONF.DLL, DWORD, ConferenceConnectA,
           (HCONF *phConf, LPCONFADDRA lpConfAddr, LPCONFINFO lpConfInfo, LPCONFNOTIFY lpConfNotify),
           (phConf, lpConfAddr, lpConfInfo, lpConfNotify));


DELAY_LOAD(g_hinstMSConf, MSCONF.DLL, DWORD, ConferenceGetInfoA,
           (HCONF hConf, DWORD dwCode, LPVOID lpv),
           (hConf, dwCode, lpv));

DELAY_LOAD(g_hinstMSConf, MSCONF.DLL, DWORD, ConferenceListen,
		   (DWORD dwArg),
		   (dwArg));
