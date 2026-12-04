// SPDX-License-Identifier: AGPL-3.0-or-later
//! Private, per-local-device append-only key-use receipts. Missing or unusable
//! storage cannot silently become a new history during a call.
const std = @import("std");
const hash = std.crypto.hash.sha2.Sha256;
const Identity = @import("media_handshake.zig").TrustedPeerKeys;
const filename = "onyx-media-key-use-v1";
const headname = "onyx-media-key-head-v1";
const magic = "CC-MOORING-KEY-USE-1\n";
const header_len = magic.len + 32;
const max_entries = 4096;

fn binding(id: Identity) [32]u8 {
    var h = hash.init(.{});
    h.update("CC-Mooring key history owner v1\x00");
    h.update(&id.signing);
    h.update(&id.static_ecdh);
    return h.finalResult();
}

test "key history binds the device and fails closed on tampering, partial commit or one-file rollback" {
    const io = std.testing.io;
    var root = std.testing.tmpDir(.{});
    defer root.cleanup();
    const id = Identity{ .signing = @splat(1), .static_ecdh = @splat(2) };
    const other = Identity{ .signing = id.signing, .static_ecdh = @splat(3) };
    const k1: [32]u8 = @splat(1);
    const k2: [32]u8 = @splat(2);
    try std.testing.expectError(error.FileNotFound, reserve(io, root.dir, id, &k1));
    try provision(io, root.dir, id);
    try std.testing.expectError(error.PathAlreadyExists, provision(io, root.dir, id));
    try std.testing.expectError(error.WrongDevice, reserve(io, root.dir, other, &k1));
    try reserve(io, root.dir, id, &k1);
    try std.testing.expectError(error.ReusedGroupKey, reserve(io, root.dir, id, &k1));
    const file = try root.dir.openFile(io, filename, .{ .mode = .read_write });
    defer file.close(io);
    const head = try root.dir.openFile(io, headname, .{ .mode = .read_write });
    defer head.close(io);
    var old: [68]u8 = undefined;
    try std.testing.expectEqual(old.len, try head.readPositionalAll(io, &old, 0));
    try reserve(io, root.dir, id, &k2);
    var current: [68]u8 = undefined;
    try std.testing.expectEqual(current.len, try head.readPositionalAll(io, &current, 0));
    try head.writePositionalAll(io, &old, 0);
    try std.testing.expectError(error.HistoryMismatch, verifyHistory(io, root.dir, id));
    try head.writePositionalAll(io, &current, 0);
    try file.setLength(io, header_len + 64);
    try std.testing.expectError(error.HistoryMismatch, reserve(io, root.dir, id, &k2));
    try file.setLength(io, header_len + 1);
    try std.testing.expectError(error.CorruptHistory, verifyHistory(io, root.dir, id));
}

fn witness(device: [32]u8, count: u32, tail: [32]u8) [68]u8 {
    var n: [4]u8 = undefined;
    std.mem.writeInt(u32, &n, count, .big);
    return device ++ n ++ tail;
}

pub fn provision(io: std.Io, dir: std.Io.Dir, id: Identity) !void {
    const file = try dir.createFile(io, filename, .{ .exclusive = true, .lock = .exclusive });
    defer file.close(io);
    const head = try dir.createFile(io, headname, .{ .exclusive = true });
    defer head.close(io);
    const own = binding(id);
    try file.writePositionalAll(io, &(magic.* ++ own), 0);
    try file.sync(io);
    try head.writePositionalAll(io, &witness(own, 0, own), 0);
    try head.sync(io);
}

fn chain(previous: [32]u8, fingerprint: [32]u8) [32]u8 {
    var h = hash.init(.{});
    h.update("CC-Mooring key log v1\x00");
    h.update(&previous);
    h.update(&fingerprint);
    return h.finalResult();
}

pub fn verifyHistory(io: std.Io, dir: std.Io.Dir, id: Identity) !void {
    try checkOrReserve(io, dir, id, null);
}
pub fn reserve(io: std.Io, dir: std.Io.Dir, id: Identity, key: *const [32]u8) !void {
    try checkOrReserve(io, dir, id, key);
}
fn checkOrReserve(io: std.Io, dir: std.Io.Dir, id: Identity, key: ?*const [32]u8) !void {
    const file = try dir.openFile(io, filename, .{ .mode = .read_write, .lock = .exclusive, .lock_nonblocking = true });
    defer file.close(io);
    const head = try dir.openFile(io, headname, .{ .mode = .read_write });
    defer head.close(io);
    const n = try file.length(io);
    if (n < header_len or (n - header_len) % 64 != 0 or n - header_len > max_entries * 64) return error.CorruptHistory;
    const bytes = try std.heap.page_allocator.alloc(u8, @intCast(n));
    defer std.heap.page_allocator.free(bytes);
    if (try file.readPositionalAll(io, bytes, 0) != n or !std.mem.eql(u8, bytes[0..magic.len], magic)) return error.CorruptHistory;
    const own = binding(id);
    if (!std.mem.eql(u8, bytes[magic.len..header_len], &own)) return error.WrongDevice;
    var digest: [32]u8 = undefined;
    if (key) |k| hash.hash(k, &digest, .{});
    var used_before = false;
    var previous = own;
    var offset: usize = header_len;
    while (offset < bytes.len) : (offset += 64) {
        const seen = bytes[offset..][0..32].*;
        previous = chain(previous, seen);
        if (!std.mem.eql(u8, &previous, bytes[offset + 32 ..][0..32])) return error.CorruptHistory;
        if (key != null and std.mem.eql(u8, &digest, &seen)) used_before = true;
    }
    const count: u32 = @intCast((n - header_len) / 64);
    var current: [68]u8 = undefined;
    if (try head.length(io) != current.len or try head.readPositionalAll(io, &current, 0) != current.len or
        !std.mem.eql(u8, &current, &witness(own, count, previous))) return error.HistoryMismatch;
    if (key == null) return;
    if (used_before) return error.ReusedGroupKey;
    if (count == max_entries) return error.HistoryFull;
    const record = digest ++ chain(previous, digest);
    try file.writePositionalAll(io, &record, n);
    try file.sync(io);
    try head.writePositionalAll(io, &witness(own, count + 1, record[32..].*), 0);
    try head.sync(io);
}
