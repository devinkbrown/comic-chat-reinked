// SPDX-License-Identifier: AGPL-3.0-or-later
//! Test-only deterministic identities. Native sealing uses a fresh IV prefix.
const std = @import("std");
const frames = @import("media_frame.zig");
const f = @import("tests/media_pairwise_data.zig");
pub fn main(init: std.process.Init) !void {
    const alloc = init.arena.allocator();
    const args = try init.minimal.args.toSlice(alloc);
    if (args.len < 2) return error.InvalidArguments;
    const sealing = std.mem.eql(u8, args[1], "seal-all");
    if ((sealing and args.len != 2) or (!sealing and (!std.mem.eql(u8, args[1], "open") or args.len != 4))) return error.InvalidArguments;
    const alice = try std.crypto.sign.Ed25519.KeyPair.generateDeterministic(@splat(f.alice.sign_seed));
    const bob = try std.crypto.sign.Ed25519.KeyPair.generateDeterministic(@splat(f.bob.sign_seed));
    const author = frames.Peer{ .nick = f.alice.nick, .attachment = f.alice.attachment, .signing_key = alice.public_key.toBytes() };
    const epoch = try frames.InternalEpoch.create(f.room, 7, &f.group_key, if (sealing) author else .{ .nick = f.bob.nick, .attachment = f.bob.attachment, .signing_key = bob.public_key.toBytes() });
    defer epoch.destroy();
    if (sealing) {
        for ([_]frames.Kind{ .audio, .video_delta, .video_keyframe }, 0..) |kind, k| {
            var plain: [13]u8 = undefined;
            for (plain[0 .. 11 + k], 0..) |*byte, j| byte.* = @truncate(17 * k + j * 23);
            const frame = try epoch.seal(alloc, &alice, kind, plain[0 .. 11 + k]);
            const line = try std.fmt.allocPrint(alloc, "{x}\n", .{frame});
            try std.Io.File.stdout().writeStreamingAll(init.io, line);
        }
        return;
    }
    const kind: frames.Kind = if (std.mem.eql(u8, args[2], "AUDIO")) .audio else if (std.mem.eql(u8, args[2], "FRAME")) .video_delta else if (std.mem.eql(u8, args[2], "KEYFRAME")) .video_keyframe else return error.InvalidKind;
    if (args[3].len > 256 or args[3].len % 2 != 0) return error.InvalidLength;
    var received: [128]u8 = undefined;
    const encoded = try std.fmt.hexToBytes(&received, args[3]);
    const data = try epoch.open(alloc, author, try frames.headerFor(f.room, author.nick, kind), encoded);
    defer std.crypto.secureZero(u8, data);
    const hex = try std.fmt.allocPrint(alloc, "{x}", .{data});
    try std.Io.File.stdout().writeStreamingAll(init.io, hex);
}
