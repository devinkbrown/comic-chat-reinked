// SPDX-License-Identifier: AGPL-3.0-or-later
//! Receive-side signed-v2 handshake primitive. The caller must supply BOTH
//! keys from a verified peer record scoped to the current account and server.
//! A signature alone cannot establish a current attachment, membership or freshness.
const std = @import("std");
const Ed25519 = std.crypto.sign.Ed25519;
const P256 = std.crypto.ecc.P256;
const base64 = std.base64.standard;
const domain = "onyx-media-handshake-v2\x00";
const unsigned_len = 211;
const envelope_len = unsigned_len + 64;
const encoded_len = base64.Encoder.calcSize(envelope_len);
const max_room = 128;
pub const Wire = [encoded_len]u8;

pub const TrustedPeerKeys = struct { signing: [32]u8, static_ecdh: [65]u8 };
pub const VerifiedHandshake = struct { attachment: [16]u8, ephemeral_ecdh: [65]u8, call_nonce: [32]u8 };

pub fn sign(room: []const u8, local: VerifiedHandshake, static: [65]u8, keys: *const Ed25519.KeyPair) !Wire {
    if (!@import("media_route.zig").validRoom(room) or std.mem.allEqual(u8, &local.attachment, 0) or !validPoint(&local.ephemeral_ecdh) or !validPoint(&static)) return error.InvalidOffer;
    var envelope: [envelope_len]u8 = undefined;
    envelope[0] = 2;
    envelope[1..17].* = local.attachment;
    envelope[17..82].* = static;
    envelope[82..147].* = local.ephemeral_ecdh;
    envelope[147..179].* = local.call_nonce;
    envelope[179..211].* = keys.public_key.toBytes();
    var buf: [domain.len + max_room + 1 + unsigned_len]u8 = undefined;
    envelope[211..].* = (try keys.sign(transcript(room, envelope[0..unsigned_len], &buf), null)).toBytes();
    var result: Wire = undefined;
    _ = base64.Encoder.encode(&result, &envelope);
    return result;
}

fn validPoint(encoded: *const [65]u8) bool {
    if (encoded[0] != 4) return false;
    const point = P256.fromSec1(encoded) catch return false;
    point.rejectIdentity() catch return false;
    return true;
}

fn transcript(room: []const u8, unsigned: *const [unsigned_len]u8, buf: *[domain.len + max_room + 1 + unsigned_len]u8) []const u8 {
    @memcpy(buf[0..domain.len], domain);
    for (room, 0..) |byte, i| buf[domain.len + i] = std.ascii.toLower(byte);
    const separator = domain.len + room.len;
    buf[separator] = 0;
    @memcpy(buf[separator + 1 ..][0..unsigned_len], unsigned);
    return buf[0 .. separator + 1 + unsigned_len];
}

/// This initial adapter accepts a single printable ASCII #channel. The room must
/// come from the active call, independent of the incoming EVENT.
pub fn verify(room: []const u8, trusted: *const TrustedPeerKeys, wire: []const u8) ?VerifiedHandshake {
    if (!@import("media_route.zig").validRoom(room)) return null;
    if (wire.len != encoded_len or (base64.Decoder.calcSizeForSlice(wire) catch return null) != envelope_len) return null;
    var envelope: [envelope_len]u8 = undefined;
    base64.Decoder.decode(&envelope, wire) catch return null;
    var canonical: [encoded_len]u8 = undefined;
    if (!std.mem.eql(u8, wire, base64.Encoder.encode(&canonical, &envelope))) return null;
    if (envelope[0] != 2 or std.mem.allEqual(u8, envelope[1..17], 0)) return null;
    if (!std.mem.eql(u8, &trusted.static_ecdh, envelope[17..82]) or
        !std.mem.eql(u8, &trusted.signing, envelope[179..211])) return null;
    if (!validPoint(&trusted.static_ecdh) or !validPoint(envelope[82..147])) return null;
    const signer = Ed25519.PublicKey.fromBytes(trusted.signing) catch return null;
    const signature = Ed25519.Signature.fromBytes(envelope[unsigned_len..].*);
    var buf: [domain.len + max_room + 1 + unsigned_len]u8 = undefined;
    signature.verifyStrict(transcript(room, envelope[0..unsigned_len], &buf), signer) catch return null;
    return .{ .attachment = envelope[1..17].*, .ephemeral_ecdh = envelope[82..147].*, .call_nonce = envelope[147..179].* };
}

const fixture = struct {
    const room = "#Media[Review]";
    const wire = std.mem.trimEnd(u8, @embedFile("tests/media_handshake_v2.b64"), "\r\n");
    fn signingKey() Ed25519.KeyPair {
        return Ed25519.KeyPair.generateDeterministic(@splat(0x42)) catch unreachable;
    }
    fn trustedKeys() TrustedPeerKeys {
        return .{ .signing = signingKey().public_key.toBytes(), .static_ecdh = P256.basePoint.toUncompressedSec1() };
    }
    fn envelope() [envelope_len]u8 {
        var raw: [envelope_len]u8 = undefined;
        base64.Decoder.decode(&raw, wire) catch unreachable;
        return raw;
    }
    fn signWire(for_room: []const u8, raw: *[envelope_len]u8, output: *[encoded_len]u8) []const u8 {
        var buf: [domain.len + max_room + 1 + unsigned_len]u8 = undefined;
        const signature = signingKey().sign(transcript(for_room, raw[0..unsigned_len], &buf), null) catch unreachable;
        raw[unsigned_len..].* = signature.toBytes();
        return base64.Encoder.encode(output, raw);
    }
};

test "pinned first-party sender, exact public fields, ASCII-only room folding" {
    const keys = fixture.trustedKeys();
    const opened = verify("#mEdIa[rEVIEW]", &keys, fixture.wire) orelse return error.RejectedFixture;
    for (opened.attachment, 1..) |byte, i| try std.testing.expectEqual(@as(u8, @intCast(i)), byte);
    for (opened.call_nonce, 32..) |byte, i| try std.testing.expectEqual(@as(u8, @intCast(i)), byte);
    try std.testing.expectEqual(P256.basePoint.dbl().toUncompressedSec1(), opened.ephemeral_ecdh);
    for ([_][]const u8{ "#other", "#media{review}", "someone", "", "#", "#two,rooms", "#nul\x00byte", "#\xff" }) |room|
        try std.testing.expect(verify(room, &keys, fixture.wire) == null);
    const too_long = "#" ++ @as([max_room]u8, @splat('a'));
    try std.testing.expect(verify(too_long, &keys, fixture.wire) == null);
    var raw = fixture.envelope();
    var storage: [encoded_len]u8 = undefined;
    const wire = fixture.signWire("#FÉ", &raw, &storage);
    try std.testing.expect(verify("#fÉ", &keys, wire) == null);
    try std.testing.expect(verify("#fé", &keys, wire) == null);
    const longest = "#" ++ @as([max_room - 1]u8, @splat('a'));
    try std.testing.expect(verify(longest, &keys, fixture.signWire(longest, &raw, &storage)) != null);
}

test "independent identity pins and signed fields" {
    var keys = fixture.trustedKeys();
    keys.static_ecdh = P256.basePoint.dbl().toUncompressedSec1();
    try std.testing.expect(verify(fixture.room, &keys, fixture.wire) == null);
    keys = fixture.trustedKeys();
    keys.signing = (try Ed25519.KeyPair.generateDeterministic(@splat(7))).public_key.toBytes();
    try std.testing.expect(verify(fixture.room, &keys, fixture.wire) == null);
    keys = fixture.trustedKeys();
    var storage: [encoded_len]u8 = undefined;
    for ([_]usize{ 0, 1, 17, 82, 147, 179, 211, 274 }) |field| {
        var changed = fixture.envelope();
        changed[field] ^= 1;
        try std.testing.expect(verify(fixture.room, &keys, base64.Encoder.encode(&storage, &changed)) == null);
    }
    // Re-sign malformed fields to test framing and point checks independently.
    var raw = fixture.envelope();
    raw[0] = 1;
    try std.testing.expect(verify(fixture.room, &keys, fixture.signWire(fixture.room, &raw, &storage)) == null);
    raw = fixture.envelope();
    @memset(raw[1..17], 0);
    try std.testing.expect(verify(fixture.room, &keys, fixture.signWire(fixture.room, &raw, &storage)) == null);
    for ([_]usize{ 17, 82 }) |offset| {
        raw = fixture.envelope();
        @memset(raw[offset + 1 ..][0..64], 0);
        if (offset == 17) keys.static_ecdh = raw[17..82].*;
        try std.testing.expect(verify(fixture.room, &keys, fixture.signWire(fixture.room, &raw, &storage)) == null);
        keys = fixture.trustedKeys();
    }
}

test "exact canonical standard base64" {
    const keys = fixture.trustedKeys();
    var alternate = fixture.wire[0..encoded_len].*;
    // The original ends in 'c='; 'd=' changes unused bits in the final symbol.
    alternate[encoded_len - 2] = 'd';
    try std.testing.expect(verify(fixture.room, &keys, &alternate) == null);
    alternate = fixture.wire[0..encoded_len].*;
    const slash = std.mem.indexOfScalar(u8, &alternate, '/').?;
    alternate[slash] = '_';
    try std.testing.expect(verify(fixture.room, &keys, &alternate) == null);
    try std.testing.expect(verify(fixture.room, &keys, fixture.wire[0 .. encoded_len - 1]) == null);
    try std.testing.expect(verify(fixture.room, &keys, fixture.wire ++ "\n") == null);
}
