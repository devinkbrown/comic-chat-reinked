#pragma once

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif
BOOL ChatEnsureOptionalModule(HMODULE* slot, LPCTSTR name);

// WININET.DLL, loaded the first time one of its functions is called.
extern HINSTANCE g_hinstWinInet;
extern const TCHAR c_tszWinInetDLL[];
#ifdef __cplusplus
}
#endif

#undef ENSURE_LOADED
#define ENSURE_LOADED(module, name) ChatEnsureOptionalModule(&(module), (name))
