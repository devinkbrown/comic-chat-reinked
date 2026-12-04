// SPDX-License-Identifier: AGPL-3.0-or-later
//! Isolated process-restart fixture. All device keys and leader group key are
//! public test inputs. The receiving owner's ephemeral keys always come from
//! its production initialization path.
const std = @import("std");
const owner = @import("media_owner.zig");
const hs = @import("media_handshake.zig");
const pair = @import("media_pairwise.zig");
const f = @import("tests/media_pairwise_data.zig");
const ed = std.crypto.sign.Ed25519;
pub fn main(init: std.process.Init) !void {
    const args = try init.minimal.args.toSlice(init.arena.allocator());
    if (args.len != 3) return error.BadArguments;
    const fresh = std.mem.eql(u8, args[1], "first");
    const replay = std.mem.eql(u8, args[1], "repeat");
    if (!fresh and !replay and !std.mem.eql(u8, args[1], "next")) return error.BadArguments;
    const dir = try std.Io.Dir.cwd().openDir(init.io, args[2], .{});
    defer dir.close(init.io);
    const akeys = try ed.KeyPair.generateDeterministic(@splat(f.alice.sign_seed));
    const bkeys = try ed.KeyPair.generateDeterministic(@splat(f.bob.sign_seed));
    const aid = owner.Identity{ .signing = akeys.public_key.toBytes(), .static_ecdh = f.point(f.alice.identity) };
    const bid = owner.Identity{ .signing = bkeys.public_key.toBytes(), .static_ecdh = f.point(f.bob.identity) };
    if (fresh) try owner.provisionKeyHistory(init.io, dir, bid);
    var t = try owner.begin(init.io, dir, f.room, f.bob.nick, bid);
    defer owner.revokeCall(init.io, t.id) catch {};
    var outbound: hs.Wire = undefined;
    const receipt = try owner.queueOffer(init.io, t, &bkeys);
    const output = try owner.takeNetwork(init.io, t, receipt, &outbound);
    if (output.message != .offer or output.len != outbound.len) return error.InvalidOutput;
    const bob = hs.verify(f.room, &bid, &outbound) orelse return error.NoOffer;
    const alice = hs.VerifiedHandshake{ .attachment = f.alice.attachment, .ephemeral_ecdh = f.point(f.alice.ephemeral), .call_nonce = f.alice.nonce };
    const wire = try hs.sign(f.room, alice, aid.static_ecdh, &akeys);
    t = try owner.admit(init.io, t, f.room, f.alice.nick, alice.attachment, aid, &wire);
    const leader = try pair.InternalSession.create(f.room, .{ .nick = f.alice.nick, .attachment = alice.attachment }, &f.scalar(f.alice.ephemeral), &f.alice.nonce, f.bob.nick, &bob);
    defer leader.destroy();
    var key = f.group_key;
    if (!fresh and !replay) key[0] ^= 0x80;
    const wrapped = try leader.wrap(1, &key);
    const r = owner.Route{ .room = f.room, .sender = .{ .nick = f.alice.nick, .attachment = alice.attachment }, .recipient = .{ .nick = f.bob.nick, .attachment = bob.attachment }, .epoch = 1 };
    if (owner.acceptWrap(init.io, t, r, &wrapped)) |next| {
        if (replay) return error.ReusedKeyAccepted;
        t = next;
    } else |err| {
        if (!replay or err != error.ReusedGroupKey) return err;
    }
    try std.Io.File.stdout().writeStreamingAll(init.io, &outbound);
}
