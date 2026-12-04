// Original ANSI GDI label validation, shared by the private balloon and page fitters.
#pragma once
#include <windows.h>
#include <span>
#include <string_view>
namespace classic_private_balloon {
inline constexpr unsigned maxLabelInput = 512;
// Converts only strict UTF-8 with an exact original-font mapping. The caller wipes the buffer.
int encodeLabel(HDC dc, std::string_view utf8, std::span<char> label);
}
