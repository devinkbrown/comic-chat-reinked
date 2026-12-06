#pragma once

#include <windows.h>
#include "../../original/inc/dlylddll.h"

#ifdef __cplusplus
extern "C" {
#endif
BOOL ChatEnsureOptionalModule(HMODULE* slot, LPCTSTR name);
#ifdef __cplusplus
}
#endif

#undef ENSURE_LOADED
#define ENSURE_LOADED(module, name) ChatEnsureOptionalModule(&(module), (name))
