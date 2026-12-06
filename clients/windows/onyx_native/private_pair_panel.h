// SPDX-License-Identifier: AGPL-3.0-or-later
// Acceptance-only two-speaker establishing shot for the protected room view.
#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace classic_private_pair_panel {
inline constexpr int width = 320, height = 276;
struct Speech {
    int avatar, face, torso;  // public catalog index and original pose indices
    std::string_view text;    // printable ASCII, 1 to 64 bytes
};
// Draws both installed characters and both original Woodring balloons with the
// original two-body layout and joint balloon routing. Returns false, leaving the
// destination cleared, when the pair does not fit a single uncrowded panel:
// non-composite characters, more than three lines a speech, overlapping clouds
// or crossing tails. The caller owns and later wipes the destination.
bool draw(const Speech &first, const Speech &second, std::span<std::uint32_t> destination);
} // namespace classic_private_pair_panel
