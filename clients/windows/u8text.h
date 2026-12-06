// u8text.h: measures and draws comic text that may be UTF-8.
//
// Text from the server is UTF-8; text typed here is in the Windows code page.
// A run that is valid UTF-8 and not plain ASCII is drawn with the wide GDI
// calls, anything else with the classic ones, so both show properly.
#pragma once

#include <string>

inline bool U8Widen(const char* text, int length, std::wstring& wide)
{
    if (!text || length <= 0) return false;
    bool high = false;
    for (int i = 0; i < length && !high; ++i) high = static_cast<unsigned char>(text[i]) >= 0x80;
    if (!high) return false;
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, length, nullptr, 0);
    if (size <= 0) return false;
    wide.resize(size);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, length, &wide[0], size);
    return true;
}

inline CSize U8Extent(CDC* dc, const char* text, int length)
{
    std::wstring wide;
    if (U8Widen(text, length, wide)) {
        SIZE size = {};
        ::GetTextExtentPoint32W(dc->m_hAttribDC, wide.c_str(), static_cast<int>(wide.size()), &size);
        return CSize(size);
    }
    return dc->GetTextExtent(text, length);
}

inline BOOL U8TextOut(CDC* dc, int x, int y, const char* text, int length)
{
    std::wstring wide;
    if (U8Widen(text, length, wide))
        return ::TextOutW(dc->m_hDC, x, y, wide.c_str(), static_cast<int>(wide.size()));
    return dc->TextOut(x, y, text, length);
}

inline int U8DrawTextEx(HDC dc, const char* text, RECT* rect, UINT format)
{
    std::wstring wide;
    if (U8Widen(text, text ? static_cast<int>(strlen(text)) : 0, wide))
        return ::DrawTextExW(dc, &wide[0], static_cast<int>(wide.size()), rect, format, nullptr);
    return ::DrawTextExA(dc, const_cast<char*>(text), -1, rect, format, nullptr);
}

// The length of the UTF-8 character at text, or fallback when it is not one.
inline int U8CharLength(const char* text, int fallback)
{
    const unsigned char lead = static_cast<unsigned char>(*text);
    const int length = lead >= 0xF0 && lead < 0xF5 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC2 && lead < 0xE0 ? 2 : 1;
    if (length == 1) return fallback;
    for (int i = 1; i < length; ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) return fallback;
    return length;
}
