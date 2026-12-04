// SPDX-License-Identifier: AGPL-3.0-or-later
//! Standalone static library or shared object. No unchecked admission entry
//! point is exported. Foreign host threads call synchronously; this private
//! IO backend never dispatches tasks or installs process-wide signal handlers.
const std = @import("std");
const core = @import("media_owner.zig");
const ws = @import("media_ws.zig");
const frame = @import("media_frame.zig");
const odd = @import("onyx/src/crypto/ogc_device_directory.zig");
const abi = 1;
const E = ?[*:0]const u8;
const Id = extern struct { bytes: [16]u8 };
const Gen = extern struct { bytes: [40]u8 };
const Session = extern struct { lifetime: Id, generation: Gen };
const Receipt = extern struct { opaque_bytes: [72]u8 };
const Seed = extern struct { bytes: [32]u8 };
const Identity = extern struct { signing: [32]u8, static_ecdh: [65]u8 };
const Bytes = extern struct { data: ?[*]const u8, size: usize };
const Buffer = extern struct { data: ?[*]u8, size: usize };
const Config = extern struct { version: u32, struct_size: u32, policy: u32, reserved: u32, directory: Bytes, server: Bytes, room: Bytes, local_nick: Bytes, peer_nick: Bytes, local_account: Bytes, peer_account: Bytes, connection: Id, local_identity: Identity, peer_identity: Identity };
const Query = extern struct { size: u32, data: [512]u8 };
const Name = extern struct { size: u32, data: [128]u8 };
const Delivery = extern struct { type: u32, size: u32, band: u32, codec: u32, keyframe: u32, stream_id: u32, epoch: u32, room: Name, sender: Name, recipient: Name, sender_attachment: Id, recipient_attachment: Id };
var backend: std.Io.Threaded = .init_single_threaded;
fn io() std.Io {
    return backend.io();
}
fn err(e: anyerror) E {
    return @errorName(e).ptr;
}
fn identity(i: Identity) core.Identity {
    return .{ .signing = i.signing, .static_ecdh = i.static_ecdh };
}
fn bytes(b: Bytes, max: usize) ![]const u8 {
    if (b.size == 0 or b.size > max) return error.InvalidLength;
    const p = b.data orelse return error.NullPointer;
    if (@intFromPtr(p) > std.math.maxInt(usize) - (b.size - 1)) return error.InvalidArgument;
    return p[0..b.size];
}
fn text(b: Bytes, max: usize) ![]const u8 {
    const s = try bytes(b, max);
    for (s) |c| if (c < 32 or c == 127) return error.InvalidArgument;
    return s;
}
fn dir(b: Bytes) !std.Io.Dir {
    const path = try text(b, 4096);
    if (!std.Io.Dir.path.isAbsolute(path) or !std.unicode.utf8ValidateSlice(path)) return error.InvalidDirectory;
    return std.Io.Dir.openDirAbsolute(io(), path, .{});
}
fn key(s: ?*const Seed) !std.crypto.sign.Ed25519.KeyPair {
    const seed = s orelse return error.NullPointer;
    return std.crypto.sign.Ed25519.KeyPair.generateDeterministic(seed.bytes);
}
fn gen(t: core.Ticket) Gen {
    var g: Gen = undefined;
    g.bytes[0..16].* = t.id;
    std.mem.writeInt(u64, g.bytes[16..24], t.generation, .little);
    g.bytes[24..40].* = t.nonce;
    return g;
}
fn ticket(g: Gen) core.Ticket {
    return .{ .id = g.bytes[0..16].*, .generation = std.mem.readInt(u64, g.bytes[16..24], .little), .nonce = g.bytes[24..40].* };
}
fn pack(r: core.Receipt) Receipt {
    var x: Receipt = undefined;
    x.opaque_bytes[0..40].* = gen(r.ticket).bytes;
    std.mem.writeInt(u64, x.opaque_bytes[40..48], r.sequence, .little);
    std.mem.writeInt(u64, x.opaque_bytes[48..56], r.len, .little);
    x.opaque_bytes[56..72].* = r.tag;
    return x;
}
fn unpack(r: Receipt) !core.Receipt {
    const n = std.mem.readInt(u64, r.opaque_bytes[48..56], .little);
    if (n == 0 or n > ws.maximum) return error.InvalidReceipt;
    return .{ .ticket = ticket(.{ .bytes = r.opaque_bytes[0..40].* }), .sequence = std.mem.readInt(u64, r.opaque_bytes[40..48], .little), .len = @intCast(n), .tag = r.opaque_bytes[56..72].* };
}
fn destination(b: Buffer, meta: *Delivery) ![]u8 {
    if (b.size > ws.maximum) return error.InvalidLength;
    if (b.size == 0) return &.{};
    const p = b.data orelse return error.NullPointer;
    const a = @intFromPtr(p);
    const m = @intFromPtr(meta);
    const end = std.math.add(usize, a, b.size) catch return error.InvalidArgument;
    const mend = std.math.add(usize, m, @sizeOf(Delivery)) catch return error.InvalidArgument;
    if (a < mend and m < end) return error.OverlappingOutput;
    return p[0..b.size];
}
fn name(n: core.Name) Name {
    return .{ .size = @intCast(n.len), .data = n.buf };
}
fn header(meta: *Delivery, h: core.Header) void {
    meta.band = h.band;
    meta.codec = h.codec;
    meta.keyframe = @intFromBool(h.keyframe);
    meta.stream_id = h.stream_id;
}
export fn ccm_abi_version() u32 {
    return abi;
}
export fn ccm_provision(directory: Bytes, local: ?*const Identity) E {
    const local_id = local orelse return err(error.NullPointer);
    if (odd.fromParts(local_id.signing, local_id.static_ecdh) == null) return err(error.InvalidDevice);
    const d = dir(directory) catch |e| return err(e);
    defer d.close(io());
    core.provisionKeyHistory(io(), d, identity(local_id.*)) catch |e| return err(e);
    return null;
}
export fn ccm_begin(cfg: ?*const Config, result: ?*Session) E {
    const c = cfg orelse return err(error.NullPointer);
    const out = result orelse return err(error.NullPointer);
    if (c.version != abi or c.struct_size != @sizeOf(Config) or c.reserved != 0) return err(error.InvalidAbi);
    const pol: core.authority.Policy = switch (c.policy) {
        0 => .off,
        1 => .optional,
        2 => .required,
        else => return err(error.InvalidPolicy),
    };
    const room = text(c.room, 128) catch |e| return err(e);
    const nick = text(c.local_nick, 64) catch |e| return err(e);
    const server = text(c.server, 253) catch |e| return err(e);
    const peer = text(c.peer_nick, 64) catch |e| return err(e);
    const la = core.authority.Account.init(text(c.local_account, 64) catch |e| return err(e)) catch |e| return err(e);
    const ra = core.authority.Account.init(text(c.peer_account, 64) catch |e| return err(e)) catch |e| return err(e);
    const d = dir(c.directory) catch |e| return err(e);
    defer d.close(io());
    const t = core.beginAuthenticatedWs(io(), d, room, nick, identity(c.local_identity), .{ .connection = c.connection.bytes, .server = server, .remote_nick = peer, .local = .{}, .remote = .{} }, .{ .local = la, .remote = ra, .peer_pin = identity(c.peer_identity), .policy = pol }) catch |e| return err(e);
    out.* = .{ .lifetime = .{ .bytes = t.id }, .generation = gen(t) };
    return null;
}
export fn ccm_destroy(h: Id) E {
    core.revokeCall(io(), h.bytes) catch |e| return err(e);
    return null;
}
export fn ccm_expire(h: Id, c: Id) E {
    if (!(core.expireAuthority(io(), h.bytes, c.bytes) catch |e| return err(e))) return err(error.NotExpired);
    return null;
}
export fn ccm_requested(g: Gen, c: Id, result: ?*Query) E {
    const out = result orelse return err(error.NullPointer);
    var q = std.mem.zeroes(Query);
    const s = core.nextAuthorityRequest(io(), ticket(g), c.bytes, &q.data) catch |e| return err(e);
    q.size = @intCast(s.len);
    out.* = q;
    return null;
}
export fn ccm_event(h: Id, c: Id, seq: u64, line: Bytes) E {
    // Preserve the core's fail-closed handling of a malformed *delivered*
    // event. An oversized/unreadable callback still consumes this ordinal
    // and retires its matching physical call through the core.
    const s = bytes(line, 2048) catch
        return if (core.authorityLine(io(), h.bytes, c.bytes, seq, "")) |_| err(error.Malformed) else |e| err(e);
    core.authorityLine(io(), h.bytes, c.bytes, seq, s) catch |e| return err(e);
    return null;
}
export fn ccm_mac(g: Gen, c: Id, line: Bytes) E {
    // Oversized authority events are submitted through ccm_event first.
    // Reject out-of-profile foreign lengths without reading their pointers.
    const s = bytes(line, 2048) catch |e| return err(e);
    core.acceptWsMacKey(io(), ticket(g), c.bytes, s) catch |e| return err(e);
    return null;
}
export fn ccm_offer(g: Gen, seed: ?*const Seed, result: ?*Receipt) E {
    const out = result orelse return err(error.NullPointer);
    var k = key(seed) catch |e| return err(e);
    defer std.crypto.secureZero(u8, std.mem.asBytes(&k));
    out.* = pack(core.queueOffer(io(), ticket(g), &k) catch |e| return err(e));
    return null;
}
export fn ccm_admit(g: Gen, c: Id, attachment: Id, peer: ?*const Identity, line: Bytes, result: ?*Gen) E {
    const out = result orelse return err(error.NullPointer);
    const id = peer orelse return err(error.NullPointer);
    const s = bytes(line, 2048) catch |e| return err(e);
    out.* = gen(core.admitWsEvent(io(), ticket(g), c.bytes, attachment.bytes, identity(id.*), s) catch |e| return err(e));
    return null;
}
export fn ccm_rotate(g: Gen, result: ?*Gen) E {
    const out = result orelse return err(error.NullPointer);
    out.* = gen(core.rotate(io(), ticket(g)) catch |e| return err(e));
    return null;
}
export fn ccm_wrap(g: Gen, result: ?*Receipt) E {
    const out = result orelse return err(error.NullPointer);
    out.* = pack(core.queueWrap(io(), ticket(g)) catch |e| return err(e));
    return null;
}
export fn ccm_accept_wrap(g: Gen, c: Id, line: Bytes, result: ?*Gen) E {
    const out = result orelse return err(error.NullPointer);
    const s = bytes(line, 2048) catch |e| return err(e);
    out.* = gen(core.acceptWsWrapEvent(io(), ticket(g), c.bytes, s) catch |e| return err(e));
    return null;
}
export fn ccm_seal(g: Gen, c: Id, seed: ?*const Seed, kind: u32, time: u64, plain: Bytes, result: ?*Receipt) E {
    const out = result orelse return err(error.NullPointer);
    const ty: core.Kind = switch (kind) {
        1 => .audio,
        2 => .video_delta,
        3 => .video_keyframe,
        else => return err(error.InvalidKind),
    };
    const s = bytes(plain, frame.max_plaintext) catch |e| return err(e);
    var k = key(seed) catch |e| return err(e);
    defer std.crypto.secureZero(u8, std.mem.asBytes(&k));
    out.* = pack(core.queueWsSealed(io(), ticket(g), c.bytes, &k, ty, time, s) catch |e| return err(e));
    return null;
}
export fn ccm_receive(g: Gen, c: Id, packet: Bytes, result: ?*Receipt) E {
    const out = result orelse return err(error.NullPointer);
    const s = bytes(packet, ws.maximum) catch |e| return err(e);
    out.* = pack(core.queueWsPlayback(io(), ticket(g), c.bytes, s) catch |e| return err(e));
    return null;
}
export fn ccm_take_network(g: Gen, c: Id, r: Receipt, b: Buffer, result: ?*Delivery) E {
    const out = result orelse return err(error.NullPointer);
    const rec = unpack(r) catch |e| return err(e);
    const dst = destination(b, out) catch |e| return err(e);
    const m = core.takeWsNetwork(io(), ticket(g), c.bytes, rec, dst) catch |e| return err(e);
    var meta = std.mem.zeroes(Delivery);
    meta.room = name(m.room);
    meta.size = @intCast(m.len);
    switch (m.message) {
        .offer => meta.type = 1,
        .group_key => |k| {
            meta.type = 2;
            meta.epoch = k.epoch;
            meta.sender = name(k.sender.nick);
            meta.recipient = name(k.recipient.nick);
            meta.sender_attachment.bytes = k.sender.attachment;
            meta.recipient_attachment.bytes = k.recipient.attachment;
        },
        .ws_datagram => |h| {
            meta.type = 3;
            header(&meta, h);
        },
        .frame => unreachable,
    }
    out.* = meta;
    return null;
}
export fn ccm_take_playback(g: Gen, r: Receipt, b: Buffer, result: ?*Delivery) E {
    const out = result orelse return err(error.NullPointer);
    const rec = unpack(r) catch |e| return err(e);
    const dst = destination(b, out) catch |e| return err(e);
    const m = core.takePlayback(io(), ticket(g), rec, dst) catch |e| return err(e);
    var meta = std.mem.zeroes(Delivery);
    meta.type = 4;
    meta.size = @intCast(m.len);
    header(&meta, m.header);
    out.* = meta;
    return null;
}
/// Advisory bounded size only. Final take checks the live authenticated receipt.
export fn ccm_receipt_size(r: Receipt, result: ?*u32) E {
    const out = result orelse return err(error.NullPointer);
    const rec = unpack(r) catch |e| return err(e);
    out.* = @intCast(rec.len);
    return null;
}
export fn ccm_drop(g: Gen, r: Receipt) E {
    const rec = unpack(r) catch |e| return err(e);
    core.drop(io(), ticket(g), rec) catch |e| return err(e);
    return null;
}
