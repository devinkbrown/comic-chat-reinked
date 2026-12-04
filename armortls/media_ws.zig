// SPDX-License-Identifier: AGPL-3.0-or-later
//! The payload of a binary message on the negotiated onyx.irc-media.v1 WSS.
//! The relay authenticates the sender's outer MAC. Recipients authenticate
//! the physical sender using the inner Ed25519/GCM record in media_owner.
const std = @import("std");
const frames = @import("media_frame.zig");

pub const prefix_size = 23;
pub const tag_size = 16;
pub const overhead = prefix_size + tag_size;
pub const maximum = 4 * 1024 * 1024;
pub const max_timestamp = (1 << 53) - 1;
pub const Key = [32]u8;
pub const View = struct { header: frames.Header, payload: []const u8, sequence: u32, timestamp: u64 };

pub fn validServer(server: []const u8) bool {
    if (server.len == 0 or server.len > 253) return false;
    for (server) |c| if (!(std.ascii.isAlphanumeric(c) or c == '.' or c == '-')) return false;
    return true;
}

/// Only a direct, untagged, server-prefixed EVENT addressed to the owner on
/// the host's authenticated WSS connection can supply this sender's MACKEY.
pub fn readKey(server: []const u8, target: []const u8, room: []const u8, line: []const u8) !Key {
    if (line.len == 0 or line[0] != ':') return error.WrongKeyEvent;
    var parts = std.mem.splitScalar(u8, line[1..@min(line.len, 512)], ' ');
    for ([_][]const u8{ server, "EVENT", target, "MEDIA", "MACKEY", room }) |expected| {
        const field = parts.next() orelse return error.WrongKeyEvent;
        if (!std.ascii.eqlIgnoreCase(expected, field)) return error.WrongKeyEvent;
    }
    if (line.len > 512) return error.InvalidMacKey;
    const value = parts.next() orelse return error.InvalidMacKey;
    if (parts.next() != null or value.len != 44) return error.InvalidMacKey;
    var key: Key = undefined;
    defer std.crypto.secureZero(u8, &key);
    const decoder = std.base64.standard.Decoder;
    if ((decoder.calcSizeForSlice(value) catch return error.InvalidMacKey) != key.len) return error.InvalidMacKey;
    decoder.decode(&key, value) catch return error.InvalidMacKey;
    var canonical: [44]u8 = undefined;
    defer std.crypto.secureZero(u8, &canonical);
    if (!std.mem.eql(u8, std.base64.standard.Encoder.encode(&canonical, &key), value)) return error.InvalidMacKey;
    return key;
}

fn tag(key: *const Key, body: []const u8) [tag_size]u8 {
    var mac: [32]u8 = undefined;
    std.crypto.auth.hmac.sha2.HmacSha256.create(&mac, body, key);
    return mac[0..tag_size].*;
}

/// Verify a complete sender datagram when the correct sender key is in scope.
/// The browser recipient is never issued its peer's MAC key.
pub fn verifySender(key: *const Key, packet: []const u8) !void {
    if (packet.len < overhead or packet.len > maximum) return error.InvalidLength;
    const end = packet.len - tag_size;
    if (std.mem.readInt(u32, packet[0..4], .little) != end - prefix_size) return error.InvalidLength;
    if (!std.crypto.timing_safe.eql([tag_size]u8, tag(key, packet[0..end]), packet[end..][0..tag_size].*)) return error.BadMac;
}

fn encryptedRoute(h: frames.Header) bool {
    return (h.band == 66 and h.codec == 1 and !h.keyframe) or (h.band == 67 and h.codec == 2);
}

/// An incoming WSS datagram has no sender's nick or room. Pass the borrowed
/// payload to the admitted peer's verifier before delivering any output.
pub fn parseRelayed(packet: []const u8) !View {
    if (packet.len <= overhead + frames.overhead or packet.len > maximum) return error.InvalidLength;
    const end = packet.len - tag_size;
    if (std.mem.readInt(u32, packet[0..4], .little) != end - prefix_size) return error.InvalidLength;
    const h = frames.Header{ .band = packet[4], .stream_id = std.mem.readInt(u32, packet[5..9], .little), .keyframe = packet[21] != 0, .codec = packet[22] };
    if (packet[21] > 1 or !encryptedRoute(h)) return error.InvalidRoute;
    const timestamp = std.mem.readInt(u64, packet[13..21], .little);
    if (timestamp > max_timestamp) return error.InvalidTimestamp;
    return .{ .header = h, .payload = packet[prefix_size..end], .sequence = std.mem.readInt(u32, packet[9..13], .little), .timestamp = timestamp };
}

pub fn encode(key: *const Key, h: frames.Header, sequence: u32, timestamp: u64, inner: []const u8, dst: []u8) ![]u8 {
    if (inner.len <= frames.overhead or inner.len > maximum - overhead) return error.InvalidLength;
    if (!encryptedRoute(h)) return error.InvalidRoute;
    if (timestamp > max_timestamp) return error.InvalidTimestamp;
    const end = prefix_size + inner.len;
    if (dst.len < end + tag_size) return error.BufferTooSmall;
    std.mem.writeInt(u32, dst[0..4], @intCast(inner.len), .little);
    dst[4] = h.band;
    std.mem.writeInt(u32, dst[5..9], h.stream_id, .little);
    std.mem.writeInt(u32, dst[9..13], sequence, .little);
    std.mem.writeInt(u64, dst[13..21], timestamp, .little);
    dst[21] = @intFromBool(h.keyframe);
    dst[22] = h.codec;
    @memcpy(dst[prefix_size..end], inner);
    dst[end..][0..tag_size].* = tag(key, dst[0..end]);
    return dst[0 .. end + tag_size];
}

test "server and browser ws_media_mac.json exact vector and scope" {
    var key: Key = undefined;
    _ = try std.fmt.hexToBytes(&key, "1d4bbde57332c226590945e5a94259b4befe68264f6eeee864fe5adb741c2f0b");
    var packet: [44]u8 = undefined;
    _ = try std.fmt.hexToBytes(&packet, "0500000040443322110700000028230000000000000101766f6963655f274db2216a610c62affc09a34eebc9");
    try verifySender(&key, &packet);
    packet[12] ^= 1;
    try std.testing.expectError(error.BadMac, verifySender(&key, &packet));
    packet[12] ^= 1;
    key[0] ^= 1;
    try std.testing.expectError(error.BadMac, verifySender(&key, &packet));
}

test "signed WSS envelope rejects malformed lengths routes timestamps and truncated tags" {
    const key: Key = @splat(0x73);
    const inner: [110]u8 = @splat(0x19);
    var storage: [200]u8 = @splat(0);
    const h = try frames.headerFor("#room", "peer", .video_keyframe);
    const packet = try encode(&key, h, 0x12345678, 0x010203040506, &inner, &storage);
    try verifySender(&key, packet);
    const view = try parseRelayed(packet);
    try std.testing.expectEqual(h, view.header);
    try std.testing.expectEqual(@as(u32, 0x12345678), view.sequence);
    try std.testing.expectEqual(@as(u64, 0x010203040506), view.timestamp);
    try std.testing.expectEqualSlices(u8, &inner, view.payload);
    for (0..packet.len) |n| try std.testing.expectError(error.InvalidLength, parseRelayed(packet[0..n]));
    try std.testing.expectError(error.InvalidLength, parseRelayed(storage[0 .. packet.len + 1]));
    for ([_]usize{ 4, 21, 22 }) |i| {
        const old = packet[i];
        packet[i] = 0xfe;
        try std.testing.expectError(error.InvalidRoute, parseRelayed(packet));
        packet[i] = old;
    }
    packet[20] = 0xff;
    try std.testing.expectError(error.InvalidTimestamp, parseRelayed(packet));
    @memset(packet[0..4], 0xff);
    try std.testing.expectError(error.InvalidLength, parseRelayed(packet));
}

test "WSS parser bounds at 4 MiB and addressed MACKEY rejects noncanonical input" {
    const key: Key = @splat(0x56);
    const wire = try std.testing.allocator.alloc(u8, maximum + 1);
    defer std.testing.allocator.free(wire);
    @memset(wire, 0);
    std.mem.writeInt(u32, wire[0..4], maximum - overhead, .little);
    wire[4] = 66;
    wire[22] = 1;
    try std.testing.expectEqual(@as(usize, maximum - overhead), (try parseRelayed(wire[0..maximum])).payload.len);
    try std.testing.expectError(error.InvalidLength, parseRelayed(wire));
    try std.testing.expectError(error.InvalidLength, verifySender(&key, wire));
    const prefix = ":relay.test EVENT Local MEDIA MACKEY #call ";
    const valid = "AyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyM=";
    _ = try readKey("relay.test", "Local", "#call", prefix ++ valid);
    try std.testing.expectError(error.InvalidMacKey, readKey("relay.test", "Local", "#call", prefix ++ valid[0..42] ++ "N="));
    try std.testing.expectError(error.InvalidMacKey, readKey("relay.test", "Local", "#call", prefix ++ valid ++ " extra"));
    var long: [600]u8 = @splat('A');
    @memcpy(long[0..prefix.len], prefix);
    try std.testing.expectError(error.InvalidMacKey, readKey("relay.test", "Local", "#call", &long));
}
