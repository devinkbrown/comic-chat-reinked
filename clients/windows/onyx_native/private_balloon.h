// Acceptance-only original Woodring balloon rendering into an explicitly owned private buffer.
#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace classic_private_balloon {
inline constexpr int width = 320, height = 180;
// The complete UTF-8 input must fit a single balloon and 192 bytes. Extended
// text requires visible, losslessly representable Windows-1252 characters and
// matching glyphs on the original ANSI GDI path. The caller clears the pixels.
bool draw(std::string_view text, int lineWidth, int speakerX, std::span<std::uint32_t> destination);
} // namespace classic_private_balloon
