// The index and poses refer only to installed public artwork.
#pragma once
#include <algorithm>
#include <array>
#include <string_view>
namespace classic_pose {
inline constexpr int side = 96;
inline constexpr std::array<std::string_view, 31> library = {
    "anna",    "armando", "bolo",   "buck",    "connor",   "cro",    "dan",      "denise",
    "glenda",  "hugh",    "jordan", "kirby",   "lance",    "lynnea", "margaret", "mike",
    "pedagog", "rainbow", "susan",  "tiki",    "tongtyed", "tux",    "veronica", "waf",
    "xeno",    "kevin",   "kwensa", "maynard", "rebecca",  "sage",   "scotty"};
inline int index(std::string_view name) {
    const auto it = std::find(library.begin(), library.end(), name);
    return it == library.end() ? -1 : static_cast<int>(it - library.begin());
}
// The caller owns the fixed-size opaque BGRA buffer. Only approved catalog
// indices and bounded original pose indices cross from the protected view.
bool draw(int avatar, int face, int torso, unsigned *pixels, size_t count);
} // namespace classic_pose
