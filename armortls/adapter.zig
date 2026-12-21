// SPDX-License-Identifier: MIT
const std = @import("std");
const builtin = @import("builtin");
// A library embedded in MSVC applications cannot rely on Zig's executable
// stack-trace loader. Runtime safety checks still trap on a violated invariant.
// Zig 0.17's simple_panic discards an error set in the POSIX runtime path.
// Terminate on the violated invariant without allocating or printing state.
fn trapInvariant(_: []const u8, _: ?usize) noreturn {
    @trap();
}
pub const panic = if (builtin.os.tag == .windows) std.debug.simple_panic else std.debug.FullPanic(trapInvariant);
const tls = @import("onyx/src/crypto/tls_client.zig");
const supported_groups = @import("onyx/src/proto/supported_groups.zig");
const client_identity = @import("client_identity.zig");
const default_hybrid_groups = [_]supported_groups.NamedGroup{
    .x25519mlkem768,
    .x25519,
    .secp256r1,
    .secp256r1mlkem768,
    .secp384r1mlkem1024,
};
const mem = std.heap.page_allocator;
const Bytes = extern struct {
    data: ?[*]const u8 = null,
    size: usize = 0,

    fn from(s: []const u8) Bytes {
        return .{ .data = s.ptr, .size = s.len };
    }
    fn slice(self: Bytes) ![]const u8 {
        if (self.size == 0) return &.{};
        return (self.data orelse return error.InvalidInput)[0..self.size];
    }
};
const Output = extern struct {
    wire: Bytes = .{},
    plain: Bytes = .{},
    ready: c_int = 0,
    peer_closed: c_int = 0,
};
const ErrorName = ?[*:0]const u8;
const List = std.ArrayList(u8);
const Client = struct {
    engine: tls.Client,
    anchors: std.heap.ArenaAllocator,
    record: List = .empty,
    wire: List = .empty,
    plain: List = .empty,
    failed: bool = false,
    peer_closed: bool = false,
    started: bool = false,
    identity: ?client_identity.Identity = null,
    identity_arena: ?std.heap.ArenaAllocator = null,

    fn dropIdentity(self: *Client) void {
        if (self.identity) |*id| id.deinit();
        self.identity = null;
        if (self.identity_arena) |*arena| arena.deinit();
        self.identity_arena = null;
        self.engine.declineClientCertForTest();
    }

    fn clear(self: *Client, out: *Output) !void {
        out.* = .{};
        self.wire.clearRetainingCapacity();
        self.plain.clearRetainingCapacity();
        if (self.failed) return error.BadState;
    }
    fn result(self: *Client, out: *Output) ErrorName {
        out.* = .{ .wire = .from(self.wire.items), .plain = .from(self.plain.items), .ready = @intFromBool(self.engine.handshakeDone()), .peer_closed = @intFromBool(self.peer_closed) };
        return null;
    }
    fn fail(self: *Client, err: anyerror) ErrorName {
        self.failed = true;
        return @errorName(err).ptr;
    }
    fn take(list: *List, owned: []u8) !void {
        defer mem.free(owned);
        try list.appendSlice(mem, owned);
    }
    fn processRecord(self: *Client, rec: []const u8) !void {
        if (!self.engine.handshakeDone()) {
            switch (try self.engine.feed(rec)) {
                .need_more => {},
                .bytes_to_send => |wire| try take(&self.wire, wire),
            }
            if (self.engine.handshakeDone() and self.engine.pendingBytes().len != 0) return error.UnexpectedRecord;
            return;
        }
        const read = self.engine.decryptApp(rec) catch |err| switch (err) {
            error.EndOfStream => {
                self.peer_closed = true;
                return;
            },
            else => return err,
        };
        switch (read) {
            .application_data => |plain| try take(&self.plain, plain),
            .control => {},
        }
        if (try self.engine.takePendingSend()) |wire| try take(&self.wire, wire);
    }
    fn receive(self: *Client, input: []const u8) !void {
        var rest = input;
        while (rest.len != 0 and !self.peer_closed) {
            if (self.record.items.len < 5) {
                const n = @min(rest.len, 5 - self.record.items.len);
                try self.record.appendSlice(mem, rest[0..n]);
                rest = rest[n..];
                if (self.record.items.len < 5) break;
            }
            const len: usize = std.mem.readInt(u16, self.record.items[3..5], .big);
            if (len > 16384 + 256) return error.RecordOverflow;
            const n = @min(rest.len, 5 + len - self.record.items.len);
            try self.record.appendSlice(mem, rest[0..n]);
            rest = rest[n..];
            if (self.record.items.len == 5 + len) {
                try self.processRecord(self.record.items);
                self.record.clearRetainingCapacity();
            }
        }
    }
};

fn create(host: Bytes, roots: ?[*]const Bytes, count: usize, now: i64, system: c_int) !*Client {
    const name = try host.slice();
    if (name.len == 0 or name.len > 255 or std.mem.indexOfScalar(u8, name, 0) != null or
        count == 0 or count > 16384 or roots == null or now <= 0 or
        (system != 0 and (system != 1 or builtin.os.tag != .windows))) return error.InvalidInput;
    var arena = std.heap.ArenaAllocator.init(mem);
    errdefer arena.deinit();
    const a = arena.allocator();
    const anchors = try a.alloc([]const u8, count);
    for (anchors, roots.?[0..count]) |*dest, root| {
        if (root.size == 0 or root.size > 256 * 1024) return error.InvalidInput;
        dest.* = try a.dupe(u8, try root.slice());
    }
    const c = try mem.create(Client);
    errdefer mem.destroy(c);
    c.* = .{ .anchors = arena, .engine = try tls.Client.init(mem, .{
        .server_name = name,
        .trust_anchors = anchors,
        .groups = &default_hybrid_groups,
        .initial_share_count = 3,
        .now_unix_seconds = now,
        .windows_chain_policy = system != 0,
    }) };
    return c;
}

export fn cc_armor_create(out: *?*Client, host: Bytes, roots: ?[*]const Bytes, count: usize, now: i64, system: c_int) ErrorName {
    out.* = null;
    out.* = create(host, roots, count, now, system) catch |err| return @errorName(err).ptr;
    return null;
}
export fn cc_armor_destroy(client: ?*Client) void {
    const c = client orelse return;
    c.dropIdentity();
    c.engine.deinit();
    c.anchors.deinit();
    c.record.deinit(mem);
    c.wire.deinit(mem);
    c.plain.deinit(mem);
    mem.destroy(c);
}
export fn cc_armor_start(c: *Client, out: *Output) ErrorName {
    c.clear(out) catch |err| return c.fail(err);
    c.started = true;
    Client.take(&c.wire, c.engine.start() catch |err| return c.fail(err)) catch |err| return c.fail(err);
    return c.result(out);
}
export fn cc_armor_receive(c: *Client, input: Bytes, out: *Output) ErrorName {
    c.clear(out) catch |err| return c.fail(err);
    c.receive(input.slice() catch |err| return c.fail(err)) catch |err| return c.fail(err);
    return c.result(out);
}
export fn cc_armor_send(c: *Client, input: Bytes, out: *Output) ErrorName {
    c.clear(out) catch |err| return c.fail(err);
    const data = input.slice() catch |err| return c.fail(err);
    Client.take(&c.wire, c.engine.encrypt(data) catch |err| return c.fail(err)) catch |err| return c.fail(err);
    return c.result(out);
}
export fn cc_armor_close(c: *Client, out: *Output) ErrorName {
    c.clear(out) catch |err| return c.fail(err);
    Client.take(&c.wire, c.engine.closeNotify() catch |err| return c.fail(err)) catch |err| return c.fail(err);
    return c.result(out);
}
/// Presents a client certificate when the server requests one. `pem` holds
/// one certificate and its unencrypted private key. Call before start. On
/// success `fingerprint` receives the certificate's SHA-256 (CertFP).
export fn cc_armor_set_client_identity(c: *Client, pem: Bytes, fingerprint: ?*[32]u8) ErrorName {
    if (c.started or c.failed) return "BadState";
    c.dropIdentity();
    const text = pem.slice() catch |err| return @errorName(err).ptr;
    var arena = std.heap.ArenaAllocator.init(mem);
    const id = client_identity.parse(arena.allocator(), text) catch |err| {
        arena.deinit();
        return @errorName(err).ptr;
    };
    c.identity_arena = arena;
    c.identity = id;
    const owned = &c.identity.?;
    switch (owned.key) {
        .ed25519 => |kp| c.engine.setClientCertForTest(owned.certificate, kp),
        .ecdsa_p256 => |kp| c.engine.setClientCertEcdsaP256ForTest(owned.certificate, kp),
        .rsa => |key| c.engine.setClientCertRsaForTest(owned.certificate, key),
    }
    if (fingerprint) |out| out.* = owned.fingerprint;
    return null;
}
/// SECURITY: accepts any server certificate (no chain, name or date check).
/// The handshake still proves the server holds the presented key, so the
/// fingerprint from cc_armor_peer_fingerprint identifies it. Call before start.
export fn cc_armor_allow_unverified(c: *Client) ErrorName {
    if (c.started or c.failed) return "BadState";
    c.engine.disableServerCertVerification();
    c.engine.windows_chain_policy = false;
    return null;
}
/// Reports the negotiated key-exchange group and cipher suite (IANA values,
/// e.g. 0x11EC X25519MLKEM768 and 0x1302 TLS_AES_256_GCM_SHA384).
export fn cc_armor_session_info(c: *Client, group: *u16, suite: *u16) c_int {
    const chosen = c.engine.selected_suite orelse return 0;
    const g = c.engine.negotiatedGroup() orelse return 0;
    group.* = g.toInt();
    suite.* = @intFromEnum(chosen);
    return 1;
}
/// Static text naming a negotiated group and suite, for status displays.
export fn cc_armor_describe(group: u16, suite: u16) ?[*:0]const u8 {
    const groups = [_]struct { id: u16, name: []const u8 }{
        .{ .id = 0x11EC, .name = "X25519MLKEM768 (post-quantum)" },
        .{ .id = 0x11EB, .name = "SecP256r1MLKEM768 (post-quantum)" },
        .{ .id = 0x11ED, .name = "SecP384r1MLKEM1024 (post-quantum)" },
        .{ .id = 0x0200, .name = "ML-KEM-512 (post-quantum)" },
        .{ .id = 0x0201, .name = "ML-KEM-768 (post-quantum)" },
        .{ .id = 0x0202, .name = "ML-KEM-1024 (post-quantum)" },
        .{ .id = 0x001D, .name = "X25519" },
        .{ .id = 0x0017, .name = "P-256" },
        .{ .id = 0x0018, .name = "P-384" },
    };
    const suites = [_]struct { id: u16, name: []const u8 }{
        .{ .id = 0x1302, .name = "AES-256-GCM" },
        .{ .id = 0x1303, .name = "ChaCha20-Poly1305" },
        .{ .id = 0x1301, .name = "AES-128-GCM" },
    };
    inline for (groups) |g| {
        inline for (suites) |c| {
            if (g.id == group and c.id == suite) return "TLS 1.3, " ++ g.name ++ ", " ++ c.name;
        }
    }
    return null;
}
/// Writes the SHA-256 of the server's leaf certificate once it has arrived.
export fn cc_armor_peer_fingerprint(c: *Client, out: *[32]u8) c_int {
    const digest = c.engine.peer_leaf_sha256 orelse return 0;
    out.* = digest;
    return 1;
}
comptime { _ = @import("ogc.zig"); }
comptime { _ = @import("cadence.zig"); }
comptime { _ = @import("inflate.zig"); }
