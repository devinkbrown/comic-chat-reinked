// SPDX-License-Identifier: AGPL-3.0-or-later
//! Synchronous, single-owner Mooring pairwise group-key wrapping. The caller
//! owns authoritative peer verification, leader election and the call epoch floor.
const std = @import("std");
const ecdh = @import("onyx/src/crypto/ecdh_p256.zig");
const entropy = @import("onyx/src/crypto/random.zig");
const VerifiedPeer = @import("media_handshake.zig").VerifiedHandshake;
const hkdf = std.crypto.kdf.hkdf.HkdfSha256;
const sha = std.crypto.hash.sha2.Sha256;
const gcm = std.crypto.aead.aes_gcm.Aes256Gcm;
const clear = std.crypto.secureZero;
const max_room = 128;
const max_nick = 64;
const wrap_domain = "onyx-media-group-wrap-v2\x00";
pub const Party = struct { nick: []const u8, attachment: [16]u8 };
pub const Route = struct { room: []const u8, sender: Party, recipient: Party, epoch: u32 };
pub const Wrapped = [12 + 32 + 16]u8;

const validRoom = @import("media_route.zig").validRoom;
const validNick = @import("media_route.zig").validNick;

const BoundParty = struct {
    nick: [max_nick]u8 = @splat(0),
    len: usize,
    attachment: [16]u8,

    fn init(p: Party) !BoundParty {
        if (!validNick(p.nick) or std.mem.allEqual(u8, &p.attachment, 0)) return error.InvalidParty;
        var out: BoundParty = .{ .attachment = p.attachment, .len = p.nick.len };
        _ = std.ascii.lowerString(&out.nick, p.nick);
        return out;
    }

    fn matches(self: *const BoundParty, p: Party) bool {
        // First-party GCM AAD lowercases the whole nick:attachment string.
        // IRC routing requires exact attachment bytes even for tokens that
        // become identical under that lowercasing.
        return std.ascii.eqlIgnoreCase(self.nick[0..self.len], p.nick) and
            std.mem.eql(u8, &self.attachment, &p.attachment);
    }

    fn foldedToken(self: *const BoundParty) [22]u8 {
        var token: [22]u8 = undefined;
        _ = std.base64.url_safe_no_pad.Encoder.encode(&token, &self.attachment);
        for (&token) |*c| c.* = std.ascii.toLower(c.*);
        return token;
    }
};

const Session = struct {
    send_key: [32]u8,
    receive_key: [32]u8,
    room: [max_room]u8 = @splat(0),
    room_len: usize,
    local: BoundParty,
    remote: BoundParty,
    send_prefix: [8]u8,
    next_counter: u64 = 0,
    receive_prefix: [8]u8 = @splat(0),
    receive_counter: u32 = 0,
    receive_epoch: u32 = 0,
    live: bool = true,

    /// The local scalar is a fresh call-ephemeral secret, never a static device key.
    /// Initialize in final storage, serialize access, and destroy before reuse.
    pub fn init(room: []const u8, local: Party, secret: *const [32]u8, nonce: *const [32]u8, peer_nick: []const u8, peer: *const VerifiedPeer) !Session {
        var prefix: [8]u8 = undefined;
        try entropy.fillOsEntropy(&prefix);
        return establish(room, local, secret, nonce, peer_nick, peer, prefix);
    }

    fn establish(room: []const u8, local: Party, secret: *const [32]u8, nonce: *const [32]u8, peer_nick: []const u8, peer: *const VerifiedPeer, prefix: [8]u8) !Session {
        if (!validRoom(room)) return error.InvalidRoom;
        const local_party = try BoundParty.init(local);
        const remote_party = try BoundParty.init(.{ .nick = peer_nick, .attachment = peer.attachment });
        if (std.mem.eql(u8, &local.attachment, &peer.attachment)) return error.SameAttachment;
        var shared = try ecdh.sharedSecret(secret.*, peer.ephemeral_ecdh);
        defer clear(u8, &shared);
        var pair = try ecdh.generateDeterministic(secret.*);
        defer clear(u8, &pair.secret);
        const ordering = std.mem.order(u8, &pair.public_sec1, &peer.ephemeral_ecdh);
        if (ordering == .eq) return error.ReflectedKey;
        const low = ordering == .lt;
        const first = if (low) pair.public_sec1 else peer.ephemeral_ecdh;
        const second = if (low) peer.ephemeral_ecdh else pair.public_sec1;
        const first_nonce = if (low) nonce.* else peer.call_nonce;
        const second_nonce = if (low) peer.call_nonce else nonce.*;
        var room_buf: [max_room]u8 = undefined;
        const canonical_room = std.ascii.lowerString(&room_buf, room);
        var info_buf: [max_room + 430]u8 = undefined;
        const info = try std.fmt.bufPrint(&info_buf, "onyx-media-e2ee-v2:{s}:{x}:{x}:{x}:{x}", .{ canonical_room, &first, &first_nonce, &second, &second_nonce });
        var salt_hash = sha.init(.{});
        salt_hash.update(info);
        salt_hash.update(":handshake");
        salt_hash.update(&first);
        salt_hash.update(&second);
        const salt = salt_hash.finalResult();
        var prk = hkdf.extract(&salt, &shared);
        defer clear(u8, &prk);
        var session: Session = .{ .send_key = undefined, .receive_key = undefined, .room_len = room.len, .local = local_party, .remote = remote_party, .send_prefix = prefix };
        @memcpy(session.room[0..room.len], canonical_room);
        var label_buf: [info_buf.len + 20]u8 = undefined;
        hkdf.expand(if (low) &session.send_key else &session.receive_key, try std.fmt.bufPrint(&label_buf, "{s}:media:low-to-high", .{info}), prk);
        hkdf.expand(if (low) &session.receive_key else &session.send_key, try std.fmt.bufPrint(&label_buf, "{s}:media:high-to-low", .{info}), prk);
        return session;
    }

    pub fn destroy(self: *Session) void {
        clear(u8, std.mem.asBytes(self));
    }

    const Aad = [wrap_domain.len + max_room + 2 * (max_nick + 1 + 22) + 3 + 10]u8;
    fn aad(self: *const Session, sending: bool, epoch: u32, buf: *Aad) []const u8 {
        const sender = if (sending) &self.local else &self.remote;
        const target = if (sending) &self.remote else &self.local;
        return std.fmt.bufPrint(buf, "{s}{s}\x00{s}:{s}\x00{s}:{s}\x00{d}", .{ wrap_domain, self.room[0..self.room_len], sender.nick[0..sender.len], &sender.foldedToken(), target.nick[0..target.len], &target.foldedToken(), epoch }) catch unreachable;
    }

    pub fn wrap(self: *Session, epoch: u32, group_key: *const [32]u8) !Wrapped {
        if (!self.live or epoch == 0 or self.next_counter > std.math.maxInt(u32)) return error.Unavailable;
        var frame: Wrapped = undefined;
        frame[0..8].* = self.send_prefix;
        std.mem.writeInt(u32, frame[8..12], @intCast(self.next_counter), .big);
        self.next_counter += 1;
        var buf: Aad = undefined;
        gcm.encrypt(frame[12..44], frame[44..60], group_key, self.aad(true, epoch, &buf), frame[0..12].*, self.send_key);
        return frame;
    }

    /// Supply the complete route parsed from an authoritative current EVENT and
    /// the call-wide accepted epoch. A failed open never advances session state.
    pub fn unwrap(self: *Session, route: Route, call_epoch_floor: u32, frame: []const u8) ![32]u8 {
        if (!self.live or frame.len != @sizeOf(Wrapped) or route.epoch <= @max(self.receive_epoch, call_epoch_floor)) return error.Unavailable;
        if (!std.ascii.eqlIgnoreCase(route.room, self.room[0..self.room_len]) or
            !self.remote.matches(route.sender) or !self.local.matches(route.recipient)) return error.WrongRoute;
        const counter = std.mem.readInt(u32, frame[8..12], .big);
        if (self.receive_epoch != 0 and (!std.mem.eql(u8, frame[0..8], &self.receive_prefix) or counter <= self.receive_counter)) return error.UnexpectedNonce;
        var key: [32]u8 = undefined;
        errdefer clear(u8, &key);
        var buf: Aad = undefined;
        try gcm.decrypt(&key, frame[12..44], frame[44..60].*, self.aad(false, route.epoch, &buf), frame[0..12].*, self.receive_key);
        self.receive_prefix = frame[0..8].*;
        self.receive_counter = counter;
        self.receive_epoch = route.epoch;
        return key;
    }
};

/// Internal to media_owner.zig and the isolated wire fixture. No ABI export.
pub const InternalSession = opaque {
    pub fn create(room: []const u8, local: Party, secret: *const [32]u8, nonce: *const [32]u8, peer_nick: []const u8, peer: *const VerifiedPeer) !*InternalSession {
        const state = try std.heap.page_allocator.create(Session);
        errdefer std.heap.page_allocator.destroy(state);
        state.* = try Session.init(room, local, secret, nonce, peer_nick, peer);
        return @ptrCast(state);
    }
    fn stateOf(self: *InternalSession) *Session {
        return @ptrCast(@alignCast(self));
    }
    pub fn destroy(self: *InternalSession) void {
        self.stateOf().destroy();
        std.heap.page_allocator.destroy(self.stateOf());
    }
    pub fn wrap(self: *InternalSession, epoch: u32, key: *const [32]u8) !Wrapped {
        return self.stateOf().wrap(epoch, key);
    }
    pub fn unwrap(self: *InternalSession, route: Route, floor: u32, frame: []const u8) ![32]u8 {
        return self.stateOf().unwrap(route, floor, frame);
    }
};

const fixture = @import("tests/media_pairwise_data.zig");
fn testSession(local: fixture.Member, remote: fixture.Member, room: []const u8) !Session {
    return Session.establish(room, .{ .nick = local.nick, .attachment = local.attachment }, &fixture.scalar(local.ephemeral), &local.nonce, remote.nick, &.{
        .attachment = remote.attachment,
        .ephemeral_ecdh = fixture.point(remote.ephemeral),
        .call_nonce = remote.nonce,
    }, local.prefix);
}
fn testRoute(epoch: u32) Route {
    return .{ .room = fixture.room, .sender = .{ .nick = fixture.alice.nick, .attachment = fixture.alice.attachment }, .recipient = .{ .nick = fixture.bob.nick, .attachment = fixture.bob.attachment }, .epoch = epoch };
}

test "pinned first-party keys and both wrap directions" {
    const Vector = struct { aliceSend: []const u8, aliceReceive: []const u8, bobSend: []const u8, bobReceive: []const u8, aliceWrap: []const u8, bobWrap: []const u8 };
    const parsed = try std.json.parseFromSlice(Vector, std.testing.allocator, @embedFile("tests/media_pairwise_v2.json"), .{});
    defer parsed.deinit();
    const v = parsed.value;
    var a = try testSession(fixture.alice, fixture.bob, fixture.room);
    defer a.destroy();
    var b = try testSession(fixture.bob, fixture.alice, "#media[REVIEW]");
    defer b.destroy();
    try std.testing.expectEqualStrings(v.aliceSend, &std.fmt.bytesToHex(a.send_key, .lower));
    try std.testing.expectEqualStrings(v.aliceReceive, &std.fmt.bytesToHex(a.receive_key, .lower));
    try std.testing.expectEqualStrings(v.bobSend, &std.fmt.bytesToHex(b.send_key, .lower));
    try std.testing.expectEqualStrings(v.bobReceive, &std.fmt.bytesToHex(b.receive_key, .lower));
    const aw = try a.wrap(7, &fixture.group_key);
    const bw = try b.wrap(7, &fixture.group_key);
    try std.testing.expectEqualStrings(v.aliceWrap, &std.fmt.bytesToHex(aw, .lower));
    try std.testing.expectEqualStrings(v.bobWrap, &std.fmt.bytesToHex(bw, .lower));
    const route = testRoute(7);
    try std.testing.expectEqual(fixture.group_key, try b.unwrap(route, 6, &aw));
    try std.testing.expectEqual(fixture.group_key, try a.unwrap(.{ .room = route.room, .sender = route.recipient, .recipient = route.sender, .epoch = 7 }, 6, &bw));
}

test "room, ephemeral, nonce and direction separation; invalid or reflected material rejected" {
    var baseline = try testSession(fixture.alice, fixture.bob, fixture.room);
    defer baseline.destroy();
    try std.testing.expect(!std.mem.eql(u8, &baseline.send_key, &baseline.receive_key));
    for (0..4) |case| {
        var me = fixture.alice;
        var peer = fixture.bob;
        var room: []const u8 = fixture.room;
        switch (case) {
            0 => me.nonce[0] ^= 1,
            1 => peer.nonce[0] ^= 1,
            2 => peer.ephemeral = 4,
            else => room = "#media{review}",
        }
        var other = try testSession(me, peer, room);
        defer other.destroy();
        try std.testing.expect(!std.mem.eql(u8, &baseline.send_key, &other.send_key));
        try std.testing.expect(!std.mem.eql(u8, &baseline.receive_key, &other.receive_key));
    }
    var me = fixture.alice;
    me.ephemeral = fixture.bob.ephemeral;
    try std.testing.expectError(error.ReflectedKey, testSession(me, fixture.bob, fixture.room));
    me.ephemeral = 0;
    try std.testing.expectError(error.InvalidPrivateKey, testSession(me, fixture.bob, fixture.room));
    try std.testing.expectError(error.InvalidRoom, testSession(fixture.alice, fixture.bob, "#café"));
}

test "exact attachments even when their base64url tokens collide after lowercasing; reject before state mutation" {
    var a = try testSession(fixture.alice, fixture.bob, fixture.room);
    defer a.destroy();
    var b = try testSession(fixture.bob, fixture.alice, fixture.room);
    defer b.destroy();
    const frame = try a.wrap(7, &fixture.group_key);
    const route = testRoute(7);
    var altered = route;
    var alias_token: [22]u8 = undefined;
    _ = std.base64.url_safe_no_pad.Encoder.encode(&alias_token, &route.sender.attachment);
    alias_token[0] = std.ascii.toLower(alias_token[0]);
    try std.base64.url_safe_no_pad.Decoder.decode(&altered.sender.attachment, &alias_token);
    try std.testing.expect(!std.mem.eql(u8, &altered.sender.attachment, &route.sender.attachment));
    try std.testing.expectError(error.WrongRoute, b.unwrap(altered, 0, &frame));
    altered = route;
    altered.recipient.nick = "Mallory";
    try std.testing.expectError(error.WrongRoute, b.unwrap(altered, 0, &frame));
    altered = route;
    altered.room = "#unrelated";
    try std.testing.expectError(error.WrongRoute, b.unwrap(altered, 0, &frame));
    try std.testing.expectError(error.Unavailable, b.unwrap(route, 7, &frame));
    try std.testing.expectError(error.Unavailable, b.unwrap(route, 0, frame[1..]));
    try std.testing.expectError(error.AuthenticationFailed, b.unwrap(testRoute(8), 0, &frame));
    for ([_]usize{ 0, 8, 12, 44 }) |offset| {
        var changed = frame;
        changed[offset] ^= 1;
        try std.testing.expectError(error.AuthenticationFailed, b.unwrap(route, 0, &changed));
    }
    try std.testing.expectEqual(fixture.group_key, try b.unwrap(route, 0, &frame));
    try std.testing.expectError(error.Unavailable, b.unwrap(route, 0, &frame));
    try std.testing.expectError(error.UnexpectedNonce, b.unwrap(testRoute(8), 0, &frame));
    const next = try a.wrap(8, &fixture.group_key);
    try std.testing.expectEqual(fixture.group_key, try b.unwrap(testRoute(8), 0, &next));
    a.next_counter = std.math.maxInt(u32);
    _ = try a.wrap(9, &fixture.group_key);
    try std.testing.expectError(error.Unavailable, a.wrap(10, &fixture.group_key));
    b.destroy();
    try std.testing.expect(std.mem.allEqual(u8, std.mem.asBytes(&b), 0));
    try std.testing.expectError(error.Unavailable, b.unwrap(route, 0, &frame));
}
