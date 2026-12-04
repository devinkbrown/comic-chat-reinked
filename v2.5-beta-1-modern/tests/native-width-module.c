#include <windows.h>

// A deterministic answer from the optional rating provider used by native-width.
HRESULT WINAPI RatingEnabledQuery(void)
{
    return S_FALSE;
}
