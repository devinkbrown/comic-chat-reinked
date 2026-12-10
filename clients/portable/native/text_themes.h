// SPDX-License-Identifier: MIT
#pragma once
// The text windows' themes, shared by the native interfaces. Colours are
// 0xRRGGBB. A classic theme draws "[12:34] <nick> text" in a fixed font; the
// others set the time, the nick and the message in columns.
#include <string>

namespace comic_native {

struct TextTheme {
    const char* id;
    const char* name;
    bool dark, classic;
    unsigned background, panel, text, muted, line, accent;
    unsigned event, join, leave, notice, alert, action, mention, mentionBack, link;
    unsigned nicks[10];  // a nick keeps one of these
};

inline constexpr TextTheme kTextThemes[] = {
    {"daylight", "Daylight", false, false,
     0xffffff, 0xf6f7f9, 0x1f2328, 0x8c959f, 0xe4e7eb, 0x2f6feb,
     0x6e7781, 0x1a7f37, 0xb35c5c, 0x8250df, 0xcf222e, 0x8250df, 0x4d2d00, 0xfff1c2, 0x0969da,
     {0x0969da, 0x8250df, 0x1a7f37, 0xbc4c00, 0xbf3989, 0x0f7b8a, 0x9a6700, 0xcf222e, 0x4b5bd6, 0x57722f}},
    {"midnight", "Midnight", true, false,
     0x15171c, 0x1b1e25, 0xdfe2e8, 0x6b7280, 0x2a2e37, 0x6ea8fe,
     0x8b93a1, 0x6fcf97, 0xd98c8c, 0xc4a7f5, 0xff7a7a, 0xc4a7f5, 0xffe3a3, 0x3d3520, 0x7ab7ff,
     {0x7ab7ff, 0xc4a7f5, 0x6fcf97, 0xffa866, 0xf49ac1, 0x5fd3d9, 0xe8c76a, 0xff8f8f, 0x9aa8ff, 0xa8cf74}},
    {"nord", "Nord", true, false,
     0x2e3440, 0x353b49, 0xe5e9f0, 0x7b88a1, 0x434c5e, 0x88c0d0,
     0x8f9bb3, 0xa3be8c, 0xbf616a, 0xb48ead, 0xd9747e, 0xb48ead, 0xebcb8b, 0x4b4637, 0x88c0d0,
     {0x88c0d0, 0xb48ead, 0xa3be8c, 0xd08770, 0xebcb8b, 0x8fbcbb, 0x81a1c1, 0xd9818a, 0xc9a3c4, 0xb7cf9f}},
    {"mocha", "Mocha", true, false,
     0x1e1e2e, 0x27273a, 0xcdd6f4, 0x7f849c, 0x363650, 0xcba6f7,
     0x9399b2, 0xa6e3a1, 0xeba0ac, 0xf5c2e7, 0xf38ba8, 0xcba6f7, 0xf9e2af, 0x45402f, 0x89b4fa,
     {0x89b4fa, 0xcba6f7, 0xa6e3a1, 0xfab387, 0xf5c2e7, 0x94e2d5, 0xf9e2af, 0xf38ba8, 0xb4befe, 0x74c7ec}},
    {"paper", "Paper", false, false,
     0xfbf7ee, 0xf3eee1, 0x3b3a36, 0x9a9484, 0xe5decd, 0xa0612b,
     0x7d776a, 0x4f7a3a, 0xa4524a, 0x7a5299, 0xb3362c, 0x7a5299, 0x4a3300, 0xf6e5ae, 0x1f6f8b,
     {0x1f6f8b, 0x7a5299, 0x4f7a3a, 0xb05a1e, 0xa13d6b, 0x20776b, 0x8a6a10, 0xb3362c, 0x4a569e, 0x6b6a22}},
    {"classic", "Classic mIRC", false, true,
     0xffffff, 0xf0f0f0, 0x000000, 0x7f7f7f, 0xc8c8c8, 0x00007f,
     0x009300, 0x009300, 0x00007f, 0x7f0000, 0xc40000, 0x9c009c, 0xc45500, 0xffffff, 0x0000fc,
     {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000}},
};

// The theme with this id; "auto" (or anything else) follows the system.
inline const TextTheme& textTheme(const std::string& id, bool systemDark) {
    for (const auto& theme : kTextThemes)
        if (id == theme.id) return theme;
    return kTextThemes[systemDark ? 1 : 0];
}

// The same colour for a nick every time, whatever its case.
inline unsigned nickIndex(const std::string& nick) {
    unsigned hash = 2166136261u;
    for (char c : nick) {
        hash ^= static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        hash *= 16777619u;
    }
    return hash % 10;
}
inline unsigned nickColour(const TextTheme& theme, const std::string& nick) { return theme.nicks[nickIndex(nick)]; }

// A person's icon in the member list, as the Windows client chooses it.
inline const char* memberStatusGlyph(char symbol, bool away, bool ignored) {
    if (ignored) return "glyphs/ignored";
    if (away) return "glyphs/coffee";
    switch (symbol) {
    case '*': return "glyphs/rank-netop";
    case '!': return "glyphs/rank-founder";
    case '~': case '.': return "glyphs/rank-owner";
    case '&': return "glyphs/rank-admin";
    case '@': return "glyphs/check";
    case '%': return "glyphs/rank-halfop";
    case '+': return "glyphs/rank-voice";
    }
    return "glyphs/member-say";
}

}  // namespace comic_native
