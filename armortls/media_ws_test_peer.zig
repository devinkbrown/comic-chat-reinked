// SPDX-License-Identifier: AGPL-3.0-or-later
//! Source-only interoperability fixture. Real, short-lived relay MAC keys and
//! signed packets enter on stdin. Long-term fixture identities are public.
const std = @import("std");
const ws = @import("media_ws.zig");
const frames = @import("media_frame.zig");
const f = @import("tests/media_pairwise_data.zig");
const ed = std.crypto.sign.Ed25519;
fn party(member: f.Member) !frames.Peer {
    const key = try ed.KeyPair.generateDeterministic(@splat(member.sign_seed));
    return .{ .nick = member.nick, .attachment = member.attachment, .signing_key = key.public_key.toBytes() };
}
pub fn main(init: std.process.Init) !void {
    const alloc = init.arena.allocator();
    const args = try init.minimal.args.toSlice(alloc);
    if (args.len != 4) return error.BadArguments;
    const is_alice = std.mem.eql(u8, args[2], "alice");
    if (!is_alice and !std.mem.eql(u8, args[2], "bob")) return error.BadArguments;
    const sender = if (is_alice) f.alice else f.bob;
    const listener = if (is_alice) f.bob else f.alice;
    const kind: frames.Kind = if (std.mem.eql(u8, args[3], "AUDIO")) .audio else if (std.mem.eql(u8, args[3], "FRAME")) .video_delta else if (std.mem.eql(u8, args[3], "KEYFRAME")) .video_keyframe else return error.BadArguments;
    var scratch: [512]u8 = undefined;
    defer std.crypto.secureZero(u8, &scratch);
    var reader = std.Io.File.stdin().readerStreaming(init.io, &scratch);
    const input = try reader.interface.allocRemaining(alloc, .limited(1024));
    defer std.crypto.secureZero(u8, input);
    const author = try party(sender);
    const h = try frames.headerFor(f.room, sender.nick, kind);
    const stdout = std.Io.File.stdout();
    const pair = std.mem.eql(u8, args[1], "open-pair");
    if (pair or std.mem.eql(u8, args[1], "open-replay")) {
        const epoch = try frames.InternalEpoch.create(f.room, 7, &f.group_key, try party(listener));
        defer epoch.destroy();
        if (input.len < ws.overhead) return error.InvalidLength;
        const payload_len: usize = std.mem.readInt(u32, input[0..4], .little);
        if (payload_len > input.len - ws.overhead) return error.InvalidLength;
        const split = if (pair) ws.overhead + payload_len else input.len;
        const v = try ws.parseRelayed(input[0..split]);
        if (!std.meta.eql(v.header, h)) return error.WrongRoute;
        const bytes = try epoch.open(alloc, author, v.header, v.payload);
        defer std.crypto.secureZero(u8, bytes);
        // The outer sequence is transport metadata. A changed sequence
        // cannot admit an inner record whose authenticated nonce was used.
        if (!pair) input[9] ^= 0x80;
        const second = try ws.parseRelayed(if (pair) input[split..] else input);
        if (epoch.open(alloc, author, second.header, second.payload)) |_| return error.ReplayAccepted else |err| if (err != error.Replay) return err;
        try stdout.writeStreamingAll(init.io, bytes);
        return;
    }
    if (input.len <= 32) return error.InvalidLength;
    const wrapping = std.mem.eql(u8, args[1], "wrap");
    const sealing = std.mem.eql(u8, args[1], "seal");
    if (!wrapping and !sealing) return error.BadArguments;
    const bytes = if (wrapping) input[32..] else blk: {
        const keys = try ed.KeyPair.generateDeterministic(@splat(sender.sign_seed));
        const epoch = try frames.InternalEpoch.create(f.room, 7, &f.group_key, author);
        defer epoch.destroy();
        break :blk try epoch.seal(alloc, &keys, kind, input[32..]);
    };
    var out: [1536]u8 = undefined;
    const datagram = try ws.encode(input[0..32], h, 7, 9000, bytes, &out);
    try ws.verifySender(input[0..32], datagram);
    try stdout.writeStreamingAll(init.io, datagram);
}
