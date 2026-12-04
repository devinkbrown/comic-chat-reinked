// SPDX-License-Identifier: AGPL-3.0-or-later
//! Test driver for the disposable WSS fixture, using published fixture keys.
const std = @import("std");
const pairwise = @import("media_pairwise.zig");
const handshake = @import("media_handshake.zig");
const f = @import("tests/media_pairwise_data.zig");

pub fn main(init: std.process.Init) !void {
    const args = try init.minimal.args.toSlice(init.arena.allocator());
    if (args.len < 3) return error.ExpectedModeAndHandshake;
    const sending = std.mem.eql(u8, args[1], "wrap");
    if ((sending and args.len != 3) or (!sending and (!std.mem.eql(u8, args[1], "unwrap") or args.len != 4))) return error.InvalidArguments;
    const local = if (sending) f.alice else f.bob;
    const other = if (sending) f.bob else f.alice;
    const key = try std.crypto.sign.Ed25519.KeyPair.generateDeterministic(@splat(other.sign_seed));
    const peer = handshake.verify(f.room, &.{ .signing = key.public_key.toBytes(), .static_ecdh = f.point(other.identity) }, args[2]) orelse return error.UnverifiedPeer;
    if (!std.mem.eql(u8, &peer.attachment, &other.attachment)) return error.WrongPhysicalAttachment;
    const me = pairwise.Party{ .nick = local.nick, .attachment = local.attachment };
    const session = try pairwise.InternalSession.create(f.room, me, &f.scalar(local.ephemeral), &local.nonce, other.nick, &peer);
    defer session.destroy();
    const stdout = std.Io.File.stdout();
    const b64 = std.base64.standard;
    if (sending) {
        const wrapped = try session.wrap(8, &f.group_key);
        var wire: [b64.Encoder.calcSize(@sizeOf(pairwise.Wrapped))]u8 = undefined;
        try stdout.writeStreamingAll(init.io, b64.Encoder.encode(&wire, &wrapped));
    } else {
        var raw: pairwise.Wrapped = undefined;
        if ((try b64.Decoder.calcSizeForSlice(args[3])) != raw.len) return error.InvalidLength;
        try b64.Decoder.decode(&raw, args[3]);
        var opened = try session.unwrap(.{ .room = f.room, .sender = .{ .nick = other.nick, .attachment = peer.attachment }, .recipient = me, .epoch = 9 }, 8, &raw);
        defer std.crypto.secureZero(u8, &opened);
        if (!std.mem.eql(u8, &opened, &f.group_key)) return error.WrongKey;
        try stdout.writeStreamingAll(init.io, "OK");
    }
}
