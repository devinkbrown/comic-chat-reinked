// SPDX-License-Identifier: AGPL-3.0-or-later
//! Long-lived native fixture, one OS process per authenticated WSS session.
//! The test host owns the verified socket. Only public fixture device signing
//! identities are provisioned here. The checked owner generates all call keys.
const std = @import("std");
const owner = @import("media_owner.zig");
const control = @import("media_ws_control.zig");
const hs = @import("media_handshake.zig");
const f = @import("tests/media_pairwise_data.zig");
const ed = std.crypto.sign.Ed25519;
const eq = std.mem.eql;
const enc = std.base64.standard.Encoder;
const url = std.base64.url_safe_no_pad.Encoder;
fn identity(m: f.Member) !owner.Identity {
    return .{ .signing = (try ed.KeyPair.generateDeterministic(@splat(m.sign_seed))).public_key.toBytes(), .static_ecdh = f.point(m.identity) };
}
const vox = @import("onyx/src/substrate/cadencevox_adpcm.zig");
const vis = @import("onyx/src/substrate/cadencevis_delta.zig");
fn colors(seed: []const u8, out: *[4800]u8) void {
    var hash: [32]u8 = undefined;
    std.crypto.hash.sha2.Sha256.hash(seed, &hash, .{});
    for (out, 0..) |*v, i| v.* = hash[(i / 80) % hash.len];
}
fn sample(kind: owner.Kind, seed: []const u8, out: *[512]u8) ![]u8 {
    if (seed.len == 0) return error.MissingFixture;
    if (kind != .audio) {
        var pixels: [4800]u8 = undefined;
        colors(seed, &pixels);
        return out[0..try vis.encodeIntra(&pixels, out)];
    }
    var hash: [32]u8 = undefined;
    std.crypto.hash.sha2.Sha256.hash(seed, &hash, .{});
    var pcm: [960]i16 = undefined;
    for (&pcm, 0..) |*v, i| v.* = @as(i16, @intCast((i * 17 + hash[i % 32]) % 1024)) * 32 - 16000;
    var state = vox.State{};
    const n = vox.encode(&state, &pcm, out);
    if (n != 480) return error.BadAudio;
    return out[0..n];
}
fn checkDecoded(header: owner.Header, seed: []const u8, received: []const u8) !void {
    if (header.band == 67 and header.keyframe) {
        var actual: [4800]u8 = undefined;
        var reference: [4800]u8 = undefined;
        colors(seed, &reference);
        if (try vis.decodeIntra(received, &actual) != actual.len or !eq(u8, &actual, &reference)) return error.BadVideo;
        return;
    }
    if (header.band != 66 or received.len != 480) return error.BadAudio;
    var coded: [512]u8 = undefined;
    const expected = try sample(.audio, seed, &coded);
    var rec_state = vox.State{};
    var ref_state = vox.State{};
    var actual: [960]i16 = undefined;
    var reference: [960]i16 = undefined;
    if (vox.decode(&rec_state, received, 960, &actual) != 960 or vox.decode(&ref_state, expected, 960, &reference) != 960 or !eq(i16, &actual, &reference)) return error.BadAudio;
}
const Peer = struct {
    io: std.Io,
    dir: std.Io.Dir,
    me: f.Member,
    other: f.Member,
    connection: [16]u8,
    signer: ed.KeyPair,
    roster: control.Roster = .{},
    t: ?owner.Ticket = null,
    expected: ?[16]u8 = null,
    net: ?owner.Receipt = null,
    play: ?owner.Receipt = null,
    fn command(p: *Peer, cmd: []const u8, arg: []const u8, out: []u8) ![]const u8 {
        if (eq(u8, cmd, "DIRECTORY")) {
            const odd = @import("onyx/src/crypto/ogc_device_directory.zig");
            const id = try identity(p.me);
            const rec = odd.fromParts(id.signing, id.static_ecdh) orelse return error.InvalidDevice;
            var did: [odd.device_id_len]u8 = undefined;
            var encoded: [odd.encoded_len]u8 = undefined;
            return std.fmt.bufPrint(out, "E2EEKEY ADD {s} {s} {s}", .{ odd.deviceId(rec, &did), odd.stored_algorithm, odd.encodeCanonical(rec, &encoded) });
        }
        if (eq(u8, cmd, "START")) {
            if (p.t != null) return error.AlreadyActive;
            const alice = eq(u8, p.me.nick, f.alice.nick);
            p.t = try owner.beginAuthenticatedWs(p.io, p.dir, f.room, p.me.nick, try identity(p.me), .{ .connection = p.connection, .server = "localhost", .remote_nick = p.other.nick, .local = .{}, .remote = .{} }, .{ .local = try owner.authority.Account.init(if (alice) "alice" else "bob"), .remote = try owner.authority.Account.init(if (alice) "bob" else "alice"), .peer_pin = try identity(p.other), .policy = .off });
            return "ok";
        }
        var t = p.t orelse return error.Unavailable;
        if (eq(u8, cmd, "EXPIRE")) return if (try owner.expireAuthority(p.io, t.id, p.connection)) "retired" else "early";
        if (eq(u8, cmd, "NEXT")) return owner.nextAuthorityRequest(p.io, t, p.connection, out);
        if (eq(u8, cmd, "AUTHLINE")) {
            var parts = std.mem.splitScalar(u8, arg, ' ');
            try owner.authorityLine(p.io, t.id, p.connection, try std.fmt.parseInt(u64, parts.next() orelse return error.InvalidCommand, 10), parts.rest());
            return "ok";
        }
        if (eq(u8, cmd, "MAC")) {
            try owner.acceptWsMacKey(p.io, t, p.connection, arg);
            return "ok";
        }
        if (eq(u8, cmd, "OFFER")) {
            const q = try owner.queueOffer(p.io, t, &p.signer);
            var wire: hs.Wire = undefined;
            const meta = try owner.takeWsNetwork(p.io, t, p.connection, q, &wire);
            if (meta.message != .offer or meta.len != wire.len) return error.InvalidOutput;
            const local = hs.verify(f.room, &(try identity(p.me)), &wire) orelse return error.InvalidOffer;
            var buf: [22]u8 = undefined;
            return std.fmt.bufPrint(out, "{s} {s}", .{ url.encode(&buf, &local.attachment), &wire });
        }
        if (eq(u8, cmd, "CONFIRM")) {
            if (p.expected != null) return error.AlreadyConfirmed;
            p.expected = try control.decode(16, std.base64.url_safe_no_pad, arg);
            return "ok";
        }
        if (eq(u8, cmd, "ADMIT")) {
            p.t = try owner.admitWsEvent(p.io, t, p.connection, p.expected orelse return error.NoConfirmation, try identity(p.other), arg);
            return "ok";
        }
        if (eq(u8, cmd, "ROTATE")) {
            t = try owner.rotate(p.io, t);
            p.t = t;
            const q = try owner.queueWrap(p.io, t);
            var wire: [80]u8 = undefined;
            const m = try owner.takeWsNetwork(p.io, t, p.connection, q, &wire);
            const group = m.message.group_key;
            var a: [22]u8 = undefined;
            var b: [22]u8 = undefined;
            var c: [128]u8 = undefined;
            return std.fmt.bufPrint(out, "MEDIA E2EE-GROUPKEY {s} {s} {s} {s} {d} :{s}", .{ f.room, url.encode(&a, &group.sender.attachment), p.other.nick, url.encode(&b, &group.recipient.attachment), group.epoch, enc.encode(&c, wire[0..m.len]) });
        }
        if (eq(u8, cmd, "KEY")) {
            p.t = try owner.acceptWsWrapEvent(p.io, t, p.connection, arg);
            return "ok";
        }
        if (eq(u8, cmd, "TOPOLOGY")) {
            const retired = try owner.observeWsTopology(p.io, t.id, p.connection, arg);
            return if (retired) "retired" else "ignored";
        }
        if (eq(u8, cmd, "CLOSE")) {
            try owner.revokeCall(p.io, t.id);
            return "retired";
        }
        if (eq(u8, cmd, "QUEUE")) {
            if (p.net != null) return error.AlreadyQueued;
            var fields = std.mem.splitScalar(u8, arg, ' ');
            const label = fields.next() orelse return error.InvalidKind;
            const k: owner.Kind = if (eq(u8, label, "audio")) .audio else if (eq(u8, label, "video")) .video_keyframe else return error.InvalidKind;
            var coded: [512]u8 = undefined;
            p.net = try owner.queueWsSealed(p.io, t, p.connection, &p.signer, k, 9000, try sample(k, fields.rest(), &coded));
            return "ok";
        }
        if (eq(u8, cmd, "SEND")) {
            const q = p.net orelse return error.MissingOutput;
            var bytes: [1536]u8 = undefined;
            const m = owner.takeWsNetwork(p.io, t, p.connection, q, &bytes) catch |err| {
                if (err == error.StaleGeneration) p.net = null;
                return err;
            };
            if (m.message != .ws_datagram) return error.InvalidOutput;
            p.net = null;
            return enc.encode(out, bytes[0..m.len]);
        }
        if (eq(u8, cmd, "RECEIVE")) {
            if (p.play != null) return error.AlreadyQueued;
            var bytes: [1536]u8 = undefined;
            const size = try std.base64.standard.Decoder.calcSizeForSlice(arg);
            if (size > bytes.len) return error.InvalidLength;
            try std.base64.standard.Decoder.decode(bytes[0..size], arg);
            p.play = try owner.queueWsPlayback(p.io, t, p.connection, bytes[0..size]);
            return "ok";
        }
        if (eq(u8, cmd, "PLAY")) {
            const q = p.play orelse return error.MissingOutput;
            const m = owner.takePlayback(p.io, t, q, out) catch |err| {
                if (err == error.StaleGeneration) p.play = null;
                return err;
            };
            p.play = null;
            try checkDecoded(m.header, arg, out[0..m.len]);
            return "ok";
        }
        return error.InvalidCommand;
    }
};
pub fn main(init: std.process.Init) !void {
    const args = try init.minimal.args.toSlice(init.arena.allocator());
    if (args.len != 3) return error.InvalidArguments;
    const alice = eq(u8, args[1], "alice");
    if (!alice and !eq(u8, args[1], "bob")) return error.InvalidArguments;
    const m = if (alice) f.alice else f.bob;
    const dir = try std.Io.Dir.cwd().openDir(init.io, args[2], .{});
    defer dir.close(init.io);
    try owner.provisionKeyHistory(init.io, dir, try identity(m));
    var connection: [16]u8 = undefined;
    try @import("onyx/src/crypto/random.zig").fillOsEntropy(&connection);
    var p = Peer{ .io = init.io, .dir = dir, .me = m, .other = if (alice) f.bob else f.alice, .connection = connection, .signer = try ed.KeyPair.generateDeterministic(@splat(m.sign_seed)) };
    defer if (p.t) |t| owner.revokeCall(init.io, t.id) catch {};
    var buf: [4096]u8 = undefined;
    defer std.crypto.secureZero(u8, &buf);
    var reader = std.Io.File.stdin().readerStreaming(init.io, &buf);
    const stdout = std.Io.File.stdout();
    while (try reader.interface.takeDelimiter('\n')) |raw| {
        const line = std.mem.trimEnd(u8, raw, "\r");
        var fields = std.mem.splitScalar(u8, line, ' ');
        const cmd = fields.next() orelse return error.InvalidCommand;
        var out: [3072]u8 = undefined;
        defer std.crypto.secureZero(u8, &out);
        const answer = p.command(cmd, fields.rest(), &out) catch |err| {
            try stdout.writeStreamingAll(init.io, "ERR ");
            try stdout.writeStreamingAll(init.io, @errorName(err));
            try stdout.writeStreamingAll(init.io, "\n");
            continue;
        };
        try stdout.writeStreamingAll(init.io, answer);
        try stdout.writeStreamingAll(init.io, "\n");
    }
}
