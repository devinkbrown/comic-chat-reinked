// SPDX-License-Identifier: AGPL-3.0-or-later
// Deterministic public test inputs shared by the offline and WSS fixtures.
const std = @import("std");
pub const room = "#Media[Review]";
pub fn sequence(comptime n: usize, start: u8) [n]u8 {
    var out: [n]u8 = undefined;
    for (&out, 0..) |*byte, i| byte.* = start + @as(u8, @intCast(i));
    return out;
}
pub fn scalar(n: u8) [32]u8 {
    var out: [32]u8 = @splat(0);
    out[31] = n;
    return out;
}
pub fn point(n: u8) [65]u8 {
    return (std.crypto.ecc.P256.basePoint.mul(scalar(n), .big) catch unreachable).toUncompressedSec1();
}
pub const alice = Member{ .nick = "MediaAlice", .ephemeral = 2, .identity = 1, .sign_seed = 0x42, .nonce = sequence(32, 32), .attachment = sequence(16, 1), .prefix = sequence(8, 96) };
pub const bob = Member{ .nick = "MediaBob", .ephemeral = 3, .identity = 4, .sign_seed = 0x43, .nonce = sequence(32, 160), .attachment = sequence(16, 128), .prefix = sequence(8, 160) };
pub const group_key = sequence(32, 80);
pub const Member = struct { nick: []const u8, ephemeral: u8, identity: u8, sign_seed: u8, nonce: [32]u8, attachment: [16]u8, prefix: [8]u8 };
