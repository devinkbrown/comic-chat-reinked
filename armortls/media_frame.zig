// SPDX-License-Identifier: AGPL-3.0-or-later
//! Inner signed/encrypted payload of one browser Cadence datagram. A caller
//! must own the live call, supply its admitted sender and serialize access.
const std = @import("std");
const routes = @import("media_route.zig");
const entropy = @import("onyx/src/crypto/random.zig");
const ed = std.crypto.sign.Ed25519;
const aes = std.crypto.aead.aes_gcm.Aes256Gcm;
const wipe = std.crypto.secureZero;
const signature_domain = "onyx-media-frame-signature-v2\x00";
pub const overhead = 16 + 12 + 16 + 64;
// Pinned WSS frame limit less the Cadence header and per-stream MAC.
pub const max_plaintext = 4 * 1024 * 1024 - 23 - 16 - overhead;
pub const Peer = struct { nick: []const u8, attachment: [16]u8, signing_key: [32]u8 };
pub const Kind = enum {
    audio,
    video_delta,
    video_keyframe,

    fn name(kind: Kind) []const u8 {
        return if (kind == .audio) "audio" else "video";
    }
};

pub const Header = struct { band: u8, codec: u8, keyframe: bool, stream_id: u32 };

pub fn headerFor(room: []const u8, nick: []const u8, kind: Kind) !Header {
    if (!routes.validRoom(room) or !routes.validNick(nick)) return error.InvalidRoute;
    var hash: u32 = 0x811c9dc5;
    for ([_][]const u8{ room, "\x00", nick, "\x00", kind.name() }) |part| {
        for (part) |byte| hash = (hash ^ std.ascii.toLower(byte)) *% 0x01000193;
    }
    return .{ .band = if (kind == .audio) 66 else 67, .codec = if (kind == .audio) 1 else 2, .keyframe = kind == .video_keyframe, .stream_id = hash };
}

const Window = struct {
    prefix: [8]u8,
    attachment: [16]u8,
    signer: [32]u8,
    nick: [64]u8,
    nick_len: usize,
    highest: u32,
    bitmap: u1024,

    fn accepts(self: *const Window, count: u32) bool {
        if (count > self.highest) return true;
        const gap = self.highest - count;
        return gap < 1024 and (self.bitmap & (@as(u1024, 1) << @intCast(gap))) == 0;
    }

    fn commit(self: *Window, count: u32) void {
        if (count > self.highest) {
            const gap = count - self.highest;
            self.bitmap = if (gap >= 1024) 1 else (self.bitmap << @intCast(gap)) | 1;
            self.highest = count;
        } else self.bitmap |= @as(u1024, 1) << @intCast(self.highest - count);
    }
};

const Epoch = struct {
    key: [32]u8,
    number: u32,
    room: [128]u8 = @splat(0),
    room_len: usize,
    local_nick: [64]u8 = @splat(0),
    nick_len: usize,
    local_attachment: [16]u8,
    local_signer: [32]u8,
    prefix: [8]u8,
    next: u64 = 0,
    windows: [256]Window = undefined,
    used: usize = 0,
    live: bool = true,

    /// Keep a single owner per live group epoch. Destroy on every revocation.
    pub fn init(room: []const u8, epoch: u32, key: *const [32]u8, local: Peer) !Epoch {
        var prefix: [8]u8 = undefined;
        try entropy.fillOsEntropy(&prefix);
        return initWithPrefix(room, epoch, key, local, prefix);
    }

    fn initWithPrefix(room: []const u8, epoch: u32, key: *const [32]u8, local: Peer, prefix: [8]u8) !Epoch {
        if (epoch == 0 or !routes.validRoom(room) or !routes.validNick(local.nick) or std.mem.allEqual(u8, &local.attachment, 0)) return error.InvalidRoute;
        _ = try ed.PublicKey.fromBytes(local.signing_key);
        var state: Epoch = .{ .number = epoch, .key = key.*, .room_len = room.len, .nick_len = local.nick.len, .local_attachment = local.attachment, .local_signer = local.signing_key, .prefix = prefix };
        _ = std.ascii.lowerString(&state.room, room);
        _ = std.ascii.lowerString(&state.local_nick, local.nick);
        return state;
    }

    pub fn destroy(self: *Epoch) void {
        wipe(u8, std.mem.asBytes(self));
    }

    fn aad(self: *const Epoch, nick: []const u8, kind: Kind, buf: *[256]u8) []const u8 {
        var lower: [64]u8 = undefined;
        return std.fmt.bufPrint(buf, "onyx-media-e2ee-v1\x00{s}\x00{s}\x00{s}\x00{c}", .{ self.room[0..self.room_len], std.ascii.lowerString(&lower, nick), kind.name(), @as(u8, if (kind == .video_keyframe) '1' else '0') }) catch unreachable;
    }

    fn epochBytes(self: *const Epoch) [4]u8 {
        var bytes: [4]u8 = undefined;
        std.mem.writeInt(u32, &bytes, self.number, .big);
        return bytes;
    }

    pub fn seal(self: *Epoch, alloc: std.mem.Allocator, signer: *const ed.KeyPair, kind: Kind, plaintext: []const u8) ![]u8 {
        if (!self.live or self.next > std.math.maxInt(u32)) return error.Unavailable;
        if (plaintext.len == 0 or plaintext.len > max_plaintext) return error.InvalidLength;
        if (!std.mem.eql(u8, &self.local_signer, &signer.public_key.toBytes())) return error.WrongSigner;
        const frame = try alloc.alloc(u8, plaintext.len + overhead);
        errdefer alloc.free(frame);
        const end = frame.len - 64;
        frame[0..16].* = self.local_attachment;
        frame[16..24].* = self.prefix;
        std.mem.writeInt(u32, frame[24..28], @intCast(self.next), .big);
        self.next += 1;
        var buf: [256]u8 = undefined;
        const context = self.aad(self.local_nick[0..self.nick_len], kind, &buf);
        aes.encrypt(frame[28 .. end - 16], frame[end - 16 ..][0..16], plaintext, context, frame[16..28].*, self.key);
        // Deterministic Ed25519 needs two passes; the transcript holds ciphertext only.
        const transcript = try std.mem.concat(alloc, u8, &.{ signature_domain, &self.epochBytes(), frame[0..16], context, frame[16..end] });
        defer alloc.free(transcript);
        frame[end..][0..64].* = (try signer.sign(transcript, null)).toBytes();
        return frame;
    }

    /// The caller resolves the outer stream against the current authenticated
    /// roster and supplies the verified peer record. Returned plaintext is owned
    /// by the caller. No allocation or state insertion occurs before signature verification.
    pub fn open(self: *Epoch, alloc: std.mem.Allocator, peer: Peer, header: Header, frame: []const u8) ![]u8 {
        if (!self.live) return error.Unavailable;
        if (frame.len <= overhead or frame.len > max_plaintext + overhead) return error.InvalidLength;
        const kind: Kind = if (header.band == 66) .audio else if (header.keyframe) .video_keyframe else .video_delta;
        if (!std.meta.eql(header, try headerFor(self.room[0..self.room_len], peer.nick, kind)) or
            std.mem.allEqual(u8, &peer.attachment, 0) or !std.mem.eql(u8, frame[0..16], &peer.attachment) or
            std.mem.eql(u8, &self.local_attachment, &peer.attachment) or std.mem.eql(u8, &self.prefix, frame[16..24])) return error.WrongRoute;
        const count = std.mem.readInt(u32, frame[24..28], .big);
        var tracked: ?*Window = null;
        for (self.windows[0..self.used]) |*window| {
            const same_sender = std.mem.eql(u8, &peer.attachment, &window.attachment);
            if (!std.mem.eql(u8, frame[16..24], &window.prefix)) {
                if (same_sender) return error.PrefixChanged;
                continue;
            }
            if (!same_sender or !std.mem.eql(u8, &peer.signing_key, &window.signer) or !std.ascii.eqlIgnoreCase(peer.nick, window.nick[0..window.nick_len])) return error.WrongRoute;
            if (!window.accepts(count)) return error.Replay;
            tracked = window;
            break;
        }
        if (tracked == null and self.used == self.windows.len) return error.WindowCapacity;
        const end = frame.len - 64;
        var buf: [256]u8 = undefined;
        const context = self.aad(peer.nick, kind, &buf);
        const signature = ed.Signature.fromBytes(frame[end..][0..64].*);
        var verifier = try signature.verifier(try ed.PublicKey.fromBytes(peer.signing_key));
        verifier.update(signature_domain);
        verifier.update(&self.epochBytes());
        verifier.update(frame[0..16]);
        verifier.update(context);
        verifier.update(frame[16..end]);
        try verifier.verifyStrict();
        const plaintext = try alloc.alloc(u8, frame.len - overhead);
        errdefer {
            wipe(u8, plaintext);
            alloc.free(plaintext);
        }
        try aes.decrypt(plaintext, frame[28 .. end - 16], frame[end - 16 ..][0..16].*, context, frame[16..28].*, self.key);
        if (tracked) |window| window.commit(count) else {
            var nick: [64]u8 = @splat(0);
            _ = std.ascii.lowerString(&nick, peer.nick);
            self.windows[self.used] = .{ .prefix = frame[16..24].*, .attachment = peer.attachment, .signer = peer.signing_key, .nick = nick, .nick_len = peer.nick.len, .highest = count, .bitmap = 1 };
            self.used += 1;
        }
        return plaintext;
    }
};

/// Internal to media_owner.zig and the isolated wire fixture. No ABI export.
pub const InternalEpoch = opaque {
    pub fn create(room: []const u8, number: u32, key: *const [32]u8, local: Peer) !*InternalEpoch {
        const state = try std.heap.page_allocator.create(Epoch);
        errdefer std.heap.page_allocator.destroy(state);
        state.* = try Epoch.init(room, number, key, local);
        return @ptrCast(state);
    }
    fn stateOf(self: *InternalEpoch) *Epoch {
        return @ptrCast(@alignCast(self));
    }
    pub fn destroy(self: *InternalEpoch) void {
        self.stateOf().destroy();
        std.heap.page_allocator.destroy(self.stateOf());
    }
    pub fn seal(self: *InternalEpoch, alloc: std.mem.Allocator, signer: *const ed.KeyPair, kind: Kind, plaintext: []const u8) ![]u8 {
        return self.stateOf().seal(alloc, signer, kind, plaintext);
    }
    pub fn open(self: *InternalEpoch, alloc: std.mem.Allocator, peer: Peer, header: Header, data: []const u8) ![]u8 {
        return self.stateOf().open(alloc, peer, header, data);
    }
};

const fixture = @import("tests/media_pairwise_data.zig");
const testing = std.testing;

fn testKey(who: fixture.Member) ed.KeyPair {
    return ed.KeyPair.generateDeterministic(@splat(who.sign_seed)) catch unreachable;
}
fn testPeer(who: fixture.Member) Peer {
    return .{ .nick = who.nick, .signing_key = testKey(who).public_key.toBytes(), .attachment = who.attachment };
}
fn testEpoch(who: fixture.Member, prefix: u8) Epoch {
    return Epoch.initWithPrefix(fixture.room, 7, &fixture.group_key, testPeer(who), prefixBytes(prefix)) catch unreachable;
}
fn prefixBytes(start: u8) [8]u8 {
    var p: [8]u8 = undefined;
    for (&p, 0..) |*c, idx| c.* = start +% @as(u8, @intCast(idx));
    return p;
}
fn accepted(state: *Epoch, peer: Peer, h: Header, payload: []const u8, expected: []const u8) !void {
    const actual = try state.open(testing.allocator, peer, h, payload);
    defer testing.allocator.free(actual);
    try testing.expectEqualSlices(u8, expected, actual);
}
fn rejected(state: *Epoch, peer: Peer, h: Header, payload: []const u8) !void {
    const actual = state.open(testing.allocator, peer, h, payload) catch return;
    testing.allocator.free(actual);
    return error.UnexpectedlyAccepted;
}

test "frame audio video delta and keyframe agree with the pinned sender" {
    const Vector = struct { kind: []const u8, stream: u32, plaintext: []const u8, payload: []const u8 };
    const vectors = try std.json.parseFromSlice([]Vector, testing.allocator, @embedFile("tests/media_frame_v2.json"), .{});
    defer vectors.deinit();
    try testing.expectEqual(@as(usize, 3), vectors.value.len);
    const alice = testPeer(fixture.alice);
    const signer = testKey(fixture.alice);
    var sender = testEpoch(fixture.alice, 0x30);
    defer sender.destroy();
    var receiver = testEpoch(fixture.bob, 0xe0);
    defer receiver.destroy();
    for (vectors.value, [_]Kind{ .audio, .video_delta, .video_keyframe }, [_][]const u8{ "AUDIO", "FRAME", "KEYFRAME" }) |v, kind, name| {
        try testing.expectEqualStrings(name, v.kind);
        const h = try headerFor("#mEDIA[rEVIEW]", "mEDIaALICE", kind);
        try testing.expectEqual(v.stream, h.stream_id);
        var p: [32]u8 = undefined;
        const plain = try std.fmt.hexToBytes(&p, v.plaintext);
        const sealed = try sender.seal(testing.allocator, &signer, kind, plain);
        defer testing.allocator.free(sealed);
        var w: [160]u8 = undefined;
        const reference = try std.fmt.hexToBytes(&w, v.payload);
        try testing.expectEqualSlices(u8, reference, sealed);
        try accepted(&receiver, alice, h, reference, plain);
    }
    try testing.expectEqual(@as(usize, 1), receiver.used);
    try testing.expectEqual(@as(u32, 2), receiver.windows[0].highest);
}

test "frame rejects altered signature, key, epoch, attachment and route without poisoning replay state" {
    var sender = testEpoch(fixture.alice, 0x30);
    defer sender.destroy();
    var receiver = testEpoch(fixture.bob, 0xe0);
    defer receiver.destroy();
    const alice = testPeer(fixture.alice);
    const signer = testKey(fixture.alice);
    const h = try headerFor(fixture.room, alice.nick, .video_delta);
    const f = try sender.seal(testing.allocator, &signer, .video_delta, "one");
    defer testing.allocator.free(f);
    for ([_]usize{ 0, 16, 24, 28, 31, f.len - 1 }) |pos| {
        f[pos] ^= 1;
        try rejected(&receiver, alice, h, f);
        f[pos] ^= 1;
    }
    var altered = h;
    altered.keyframe = true;
    try rejected(&receiver, alice, altered, f);
    altered = h;
    altered.stream_id ^= 1;
    try rejected(&receiver, alice, altered, f);
    altered = h;
    altered.codec = 1;
    try rejected(&receiver, alice, altered, f);
    altered = h;
    altered.band = 65;
    try rejected(&receiver, alice, altered, f);
    try rejected(&receiver, alice, try headerFor(fixture.room, alice.nick, .audio), f);
    var peer = alice;
    peer.nick = "other";
    try rejected(&receiver, peer, try headerFor(fixture.room, peer.nick, .video_delta), f);
    peer = alice;
    peer.signing_key = testPeer(fixture.bob).signing_key;
    try rejected(&receiver, peer, h, f);
    peer = alice;
    peer.attachment[0] ^= 1;
    try rejected(&receiver, peer, h, f);
    receiver.number += 1;
    try rejected(&receiver, alice, h, f);
    receiver.number -= 1;
    receiver.key[0] ^= 1;
    try testing.expectError(error.AuthenticationFailed, receiver.open(testing.allocator, alice, h, f));
    receiver.key[0] ^= 1;
    const original_room = receiver.room;
    receiver.room[1] = 'x';
    try rejected(&receiver, alice, try headerFor(receiver.room[0..receiver.room_len], alice.nick, .video_delta), f);
    receiver.room = original_room;
    try testing.expectEqual(@as(usize, 0), receiver.used);
    try accepted(&receiver, alice, h, f, "one");
    try testing.expectError(error.Replay, receiver.open(testing.allocator, alice, h, f));
    try testing.expectError(error.WrongRoute, sender.open(testing.allocator, alice, h, f));
    const next = try sender.seal(testing.allocator, &signer, .video_delta, "two");
    defer testing.allocator.free(next);
    next[24] = 0xff;
    try rejected(&receiver, alice, h, next);
    next[24] = 0;
    // A member holding the real group key still needs the claimed device's
    // signing key, including when the forged counter could jump the window.
    sender.next = 10000;
    sender.local_signer = testPeer(fixture.bob).signing_key;
    const impersonation = try sender.seal(testing.allocator, &testKey(fixture.bob), .video_delta, "wrong speaker");
    defer testing.allocator.free(impersonation);
    try rejected(&receiver, alice, h, impersonation);
    try testing.expectEqual(@as(u32, 0), receiver.windows[0].highest);
    try accepted(&receiver, alice, h, next, "two");
}

test "frame replay 1024-counter window tolerates reordering and loss; no eviction under prefix saturation" {
    var sender = testEpoch(fixture.alice, 0);
    defer sender.destroy();
    var receiver = testEpoch(fixture.bob, 0xe0);
    defer receiver.destroy();
    // Reserved local prefix is intentionally outside the fixtures' namespace.
    receiver.prefix = @splat(0xfa);
    const alice = testPeer(fixture.alice);
    const signer = testKey(fixture.alice);
    const h = try headerFor(fixture.room, alice.nick, .audio);
    const plain = "audio";
    const zero = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(zero);
    const one = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(one);
    sender.next = 1024;
    const high = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(high);
    try accepted(&receiver, alice, h, high, plain);
    try accepted(&receiver, alice, h, one, plain);
    try testing.expectError(error.Replay, receiver.open(testing.allocator, alice, h, zero));
    try testing.expectError(error.Replay, receiver.open(testing.allocator, alice, h, one));
    sender.prefix = prefixBytes(1);
    const rollover = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(rollover);
    try testing.expectError(error.PrefixChanged, receiver.open(testing.allocator, alice, h, rollover));
    for (1..256) |i| {
        sender.prefix = prefixBytes(@intCast(i));
        var participant = alice;
        participant.attachment[0] = 0x90;
        participant.attachment[1] = @intCast(i);
        sender.local_attachment = participant.attachment;
        const f = try sender.seal(testing.allocator, &signer, .audio, plain);
        defer testing.allocator.free(f);
        try accepted(&receiver, participant, h, f, plain);
    }
    sender.prefix = @splat(0xfc);
    var extra_peer = alice;
    extra_peer.attachment[0] = 0x91;
    sender.local_attachment = extra_peer.attachment;
    const extra = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(extra);
    try testing.expectError(error.WindowCapacity, receiver.open(testing.allocator, extra_peer, h, extra));
    try testing.expectError(error.Replay, receiver.open(testing.allocator, alice, h, high));
    sender.prefix = prefixBytes(0);
    sender.local_attachment = alice.attachment;
    sender.next = std.math.maxInt(u32);
    const last = try sender.seal(testing.allocator, &signer, .audio, plain);
    defer testing.allocator.free(last);
    try accepted(&receiver, alice, h, last, plain);
    try testing.expectError(error.Unavailable, sender.seal(testing.allocator, &signer, .audio, plain));
}

test "frame size and lifetime bounds, allocation failure, and nonce consumption" {
    var sender = testEpoch(fixture.alice, 0x30);
    defer sender.destroy();
    var receiver = testEpoch(fixture.bob, 0xe0);
    defer receiver.destroy();
    const alice = testPeer(fixture.alice);
    const signer = testKey(fixture.alice);
    const h = try headerFor(fixture.room, alice.nick, .audio);
    try testing.expectError(error.InvalidLength, sender.seal(testing.allocator, &signer, .audio, ""));
    try testing.expectError(error.InvalidLength, receiver.open(testing.allocator, alice, h, &@as([overhead]u8, @splat(0))));
    try testing.expectError(error.WrongSigner, sender.seal(testing.allocator, &testKey(fixture.bob), .audio, "media"));
    var limited: [overhead + 8]u8 = undefined;
    var fail = std.heap.FixedBufferAllocator.init(&limited);
    try testing.expectError(error.OutOfMemory, sender.seal(fail.allocator(), &signer, .audio, "media"));
    try testing.expectEqual(@as(u64, 1), sender.next);
    const max = try testing.allocator.alloc(u8, max_plaintext + 1);
    defer testing.allocator.free(max);
    @memset(max, 0x78);
    try testing.expectError(error.InvalidLength, sender.seal(testing.allocator, &signer, .audio, max));
    const frame = try sender.seal(testing.allocator, &signer, .audio, max[0..max_plaintext]);
    defer testing.allocator.free(frame);
    try testing.expectError(error.OutOfMemory, receiver.open(fail.allocator(), alice, h, frame));
    try testing.expectEqual(@as(usize, 0), receiver.used);
    try accepted(&receiver, alice, h, frame, max[0..max_plaintext]);
    receiver.destroy();
    try testing.expect(std.mem.allEqual(u8, std.mem.asBytes(&receiver), 0));
    try testing.expectError(error.Unavailable, receiver.open(testing.allocator, alice, h, frame));
}
