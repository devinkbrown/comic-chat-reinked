// SPDX-License-Identifier: AGPL-3.0-or-later
const std = @import("std");

// Pinned signatures ASCII-fold room bytes. Pairwise and frame transcripts
// JavaScript-lowercase strings, so the native interop subset is printable ASCII.
pub fn validRoom(room: []const u8) bool {
    if (room.len < 2 or room.len > 128 or room[0] != '#') return false;
    for (room) |c| if (c < '!' or c > '~' or c == ',' or c == ':' or c == '|') return false;
    return true;
}

pub fn validNick(nick: []const u8) bool {
    if (nick.len == 0 or nick.len > 64) return false;
    for (nick) |c| if (!std.ascii.isAlphanumeric(c) and std.mem.indexOfScalar(u8, "-_[]\\`^{}|", c) == null) return false;
    return true;
}
