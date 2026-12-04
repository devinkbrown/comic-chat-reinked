// Native protected speech navigation. Extended character support has a separate build switch.
#pragma once
#include "private_balloon.h"
namespace classic_private_balloon {
inline constexpr unsigned maxContinuationPages = 8;
inline constexpr unsigned maxContinuationBytes = 512;
// Computes an original normal-speech continuation from the caller's current text.
// On failure both the pixel buffer and count are left as supplied.
bool drawContinuationPage(std::string_view text, unsigned page, int wrap, int anchor,
                          std::span<std::uint32_t> destination, unsigned &count);
}
