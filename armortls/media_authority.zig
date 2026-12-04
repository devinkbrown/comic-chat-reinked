// SPDX-License-Identifier: AGPL-3.0-or-later
//! Single-use authority snapshot for a dedicated, authenticated binary WSS.
//! Grants expire from the start of collection. The physical connection's
//! dispatcher must report events in order and synchronously report local loss.
const std = @import("std");
const odd = @import("onyx/src/crypto/ogc_device_directory.zig");
const ctrl = @import("media_ws_control.zig");
const hs = @import("media_handshake.zig");
const eq = std.ascii.eqlIgnoreCase;
const exact = std.mem.eql;
pub const lifetime_ms: i64 = 30_000;
pub const Id = hs.TrustedPeerKeys;
pub const Account = struct {
    buf: [64]u8 = @splat(0),
    len: usize,
    pub fn init(name: []const u8) !Account {
        if (name.len == 0 or name.len > 64) return error.InvalidAccount;
        for (name) |c| if (!(std.ascii.isAlphanumeric(c) or c == '-' or c == '_' or c == '.')) return error.InvalidAccount;
        var a: Account = .{ .len = name.len };
        _ = std.ascii.lowerString(&a.buf, name);
        return a;
    }
    pub fn bytes(a: *const Account) []const u8 {
        return a.buf[0..a.len];
    }
};
pub const Policy = enum { off, optional, required };
pub const Config = struct { local: Account, remote: Account, peer_pin: Id, policy: Policy };
pub const Context = struct { server: []const u8, nick: []const u8, peer: []const u8, room: []const u8, local_pin: Id };
const Phase = enum { caps, policy, local_who, local_signer, local_device, peer_who, peer_signer, peer_device, roster, ready };
pub const Msg = struct {
    raw: []const u8,
    source: []const u8,
    cmd: []const u8,
    rest: []const u8,
    tagged: bool,
    fn parse(line: []const u8) !Msg {
        if (line.len == 0 or line.len > 2048) return error.Malformed;
        for (line) |c| if (c < 32 or c == 127) return error.Malformed;
        const tagged = line[0] == '@';
        const body = if (tagged) blk: {
            const end = std.mem.indexOfScalar(u8, line, ' ') orelse return error.Malformed;
            if (end <= 1 or end > 768) return error.Malformed;
            break :blk line[end + 1 ..];
        } else line;
        if (body.len == 0 or body[0] != ':') return error.NoSource;
        var tokens = std.mem.splitScalar(u8, body[1..], ' ');
        const source = tokens.next() orelse return error.Malformed;
        const cmd = tokens.next() orelse return error.Malformed;
        if (source.len == 0 or cmd.len == 0 or std.mem.startsWith(u8, tokens.rest(), " ")) return error.Malformed;
        return .{ .raw = body, .source = source, .cmd = cmd, .rest = tokens.rest(), .tagged = tagged };
    }
};
fn field(word: ?[]const u8, prefix: []const u8) ![]const u8 {
    const w = word orelse return error.InvalidProof;
    if (!std.mem.startsWith(u8, w, prefix) or w.len == prefix.len) return error.InvalidProof;
    return w[prefix.len..];
}
fn match(word: ?[]const u8, wanted: []const u8) !void {
    if (!eq(word orelse return error.InvalidProof, wanted)) return error.InvalidProof;
}
fn nickOf(prefix: []const u8) []const u8 {
    return prefix[0 .. std.mem.indexOfAny(u8, prefix, "!@") orelse prefix.len];
}
fn one(s: []const u8, set: []const []const u8) bool {
    for (set) |v| if (eq(v, s)) return true;
    return false;
}
/// IRC case-map ambiguity may withdraw authority, never confer it.
fn possibleRoom(a: []const u8, b: []const u8) bool {
    if (a.len != b.len) return false;
    for (a, b) |left, right| {
        const x = std.ascii.toLower(left);
        const y = std.ascii.toLower(right);
        if (x == y) continue;
        if (!((x == '[' and y == '{') or (x == '{' and y == '[') or (x == ']' and y == '}') or (x == '}' and y == ']') or
            (x == 92 and y == '|') or (x == '|' and y == 92) or (x == '^' and y == '~') or (x == '~' and y == '^'))) return false;
    }
    return true;
}
pub const State = struct {
    cfg: Config,
    phase: Phase = .caps,
    pending: bool = false,
    seen: bool = false,
    serial: u64 = 0,
    start_ms: i64,
    stored: bool = false,
    roster: ctrl.Roster = .{},
    pub fn init(cfg: Config, now: i64) !State {
        if (cfg.local.len > cfg.local.buf.len or cfg.remote.len > cfg.remote.buf.len) return error.InvalidAccount;
        _ = try Account.init(cfg.local.bytes());
        _ = try Account.init(cfg.remote.bytes());
        if (odd.fromParts(cfg.peer_pin.signing, cfg.peer_pin.static_ecdh) == null) return error.InvalidDevice;
        if (eq(cfg.local.bytes(), cfg.remote.bytes())) return error.InvalidAccount;
        return .{ .cfg = cfg, .start_ms = now };
    }
    pub fn fresh(s: *const State, now: i64) bool {
        return now >= s.start_ms and @as(i128, now) - s.start_ms < lifetime_ms;
    }
    pub fn ready(s: *const State) bool {
        return s.phase == .ready;
    }
    fn local(s: *const State) bool {
        return @backingInt(s.phase) < @backingInt(Phase.peer_who);
    }
    pub fn request(s: *State, c: Context, out: []u8) ![]const u8 {
        if (s.pending or s.ready()) return error.NoRequest;
        const name = if (s.local()) s.cfg.local.bytes() else s.cfg.remote.bytes();
        const result = try switch (s.phase) {
            .caps => std.fmt.bufPrint(out, "CAP LIST", .{}),
            .policy => std.fmt.bufPrint(out, "PROP {s} SECURITY,encryption-policy", .{c.room}),
            .local_who, .peer_who => std.fmt.bufPrint(out, "WHOIS {s}", .{if (s.local()) c.nick else c.peer}),
            .local_signer, .peer_signer => std.fmt.bufPrint(out, "IDENTITY LIST {s}", .{name}),
            .local_device, .peer_device => std.fmt.bufPrint(out, "E2EEKEY LIST {s}", .{name}),
            .roster => std.fmt.bufPrint(out, "MEDIA ROSTER {s}", .{c.room}),
            .ready => unreachable,
        };
        s.pending = true;
        return result;
    }
    fn advance(s: *State) void {
        s.phase = @fromBackingInt(@intCast(@backingInt(s.phase) + 1));
        s.seen = false;
        s.pending = false;
    }
    pub fn line(s: *State, c: Context, seq: u64, raw: []const u8) !void {
        if (s.serial == std.math.maxInt(u64) or seq != s.serial + 1) return error.EventOrder;
        s.serial = seq;
        const m = Msg.parse(raw) catch |e| {
            if (e == error.NoSource and (std.mem.startsWith(u8, raw, "PING ") or std.mem.startsWith(u8, raw, "PONG "))) return;
            return error.Malformed;
        };
        const server = eq(m.source, c.server);
        const sender = nickOf(m.source);
        var f = std.mem.splitScalar(u8, m.rest, ' ');
        const dest = f.next() orelse "";
        if (one(m.cmd, &.{ "NICK", "CHGHOST", "ACCOUNT", "QUIT" }) and (eq(sender, c.nick) or eq(sender, c.peer))) return error.AuthorityChanged;
        if (one(m.cmd, &.{ "PART", "KICK", "MODE", "PROP", "JOIN" }) and possibleRoom(std.mem.trimStart(u8, dest, ":"), c.room)) return error.AuthorityChanged;
        if (eq(m.cmd, "MODE") and (eq(dest, c.nick) or eq(dest, c.peer))) return error.AuthorityChanged;
        if (eq(m.cmd, "KILL") and (eq(dest, c.nick) or eq(dest, c.peer))) return error.AuthorityChanged;
        if (!server) return;
        if (one(m.cmd, &.{ "FAIL", "WARN" }) and one(dest, &.{ "MEDIA", "IDENTITY", "E2EEKEY", "WHOIS", "PROP", "CAP" })) return error.AuthorityChanged;
        if (one(m.cmd, &.{ "ERROR", "RECONNECT" })) return error.AuthorityChanged;
        if (eq(dest, c.nick) and one(m.cmd, &.{ "900", "901", "902", "904", "905", "906", "907", "001", "800" })) return error.AuthorityChanged;
        if (eq(m.cmd, "MODE") and (eq(dest, c.nick) or eq(dest, c.peer))) return error.AuthorityChanged;
        if (eq(m.cmd, "CAP")) {
            const op = f.next() orelse return error.Malformed;
            if (one(op, &.{ "DEL", "NAK", "ACK" })) return error.AuthorityChanged;
            if (!eq(op, "LIST")) return;
            if (!eq(dest, c.nick) or m.tagged or !s.pending or s.phase != .caps) return error.UnexpectedProof;
            var list = std.mem.tokenizeScalar(u8, std.mem.trimStart(u8, f.rest(), ":"), ' ');
            var sasl = false;
            var account_notify = false;
            while (list.next()) |cap| {
                if (eq(cap, "sasl")) sasl = true;
                if (eq(cap, "account-notify")) account_notify = true;
            }
            if (!sasl or !account_notify) return error.MissingCapability;
            s.advance();
            return;
        }
        if (!eq(dest, c.nick)) return;
        if (eq(m.cmd, "818") or eq(m.cmd, "819")) {
            if (!eq(f.next() orelse "", c.room)) return;
            if (!s.pending or m.tagged or s.phase != .policy) return error.UnexpectedProof;
            if (eq(m.cmd, "819")) {
                if (!s.seen) return error.MissingProof;
                s.advance();
                return;
            }
            const k = f.next() orelse return error.InvalidProof;
            const value = std.mem.trimStart(u8, f.rest(), ":");
            if (eq(k, "SECURITY")) {
                if (s.seen) return error.DuplicateProof;
                var words = std.mem.tokenizeScalar(u8, value, ' ');
                while (words.next()) |v| {
                    if (!std.mem.startsWith(u8, v, "e2ee=")) continue;
                    if (s.seen or !eq(v[5..], @tagName(s.cfg.policy))) return error.PolicyMismatch;
                    s.seen = true;
                }
                if (!s.seen) return error.MissingProof;
            } else if (eq(k, "encryption-policy")) {
                if (s.stored or !eq(value, @tagName(s.cfg.policy))) return error.PolicyMismatch;
                s.stored = true;
            } else return error.InvalidProof;
            return;
        }
        if (eq(m.cmd, "404") or eq(m.cmd, "FAIL")) return error.AuthorityChanged;
        var action: []const u8 = "";
        if (eq(m.cmd, "EVENT")) {
            const class = f.next() orelse return error.Malformed;
            action = f.next() orelse return error.Malformed;
            if (!eq(class, "MEDIA")) {
                if (one(class, &.{ "CHANNEL", "MEMBER" }) and eq(f.next() orelse "", c.room)) return error.AuthorityChanged;
                return;
            }
        }
        if (action.len != 0) {
            const channel = f.next() orelse return error.Malformed;
            if (!possibleRoom(channel, c.room)) return;
            if (!eq(channel, c.room)) return error.AuthorityChanged;
            if (one(action, &.{ "JOIN", "LEAVE", "MUTE", "UNMUTE", "KIND-DENIED", "E2EE-DETACH" })) return error.AuthorityChanged;
            if (one(action, &.{ "E2EE-HANDSHAKE", "E2EE-GROUPKEY", "MACKEY" }) and (m.tagged or !s.ready())) return error.UnexpectedControl;
            if (!one(action, &.{ "ROSTER", "ROSTER-END" })) {
                if (!one(action, &.{ "E2EE-HANDSHAKE", "E2EE-GROUPKEY", "MACKEY", "SPEAKING", "SILENT" })) return error.AuthorityChanged;
                return;
            }
            if (!s.pending or s.phase != .roster or m.tagged) return error.UnexpectedProof;
            try s.roster.row(.{ .action = action, .detail = f.rest() }, c.nick, c.peer);
            if (s.roster.complete) s.advance();
            return;
        }
        if (eq(m.cmd, "330") or eq(m.cmd, "318")) {
            if (!s.pending or (s.phase != .local_who and s.phase != .peer_who) or m.tagged) return error.UnexpectedProof;
            try match(f.next(), if (s.local()) c.nick else c.peer);
            if (eq(m.cmd, "330")) {
                try match(f.next(), if (s.local()) s.cfg.local.bytes() else s.cfg.remote.bytes());
                if (s.seen) return error.DuplicateProof;
                s.seen = true;
            } else {
                if (!s.seen) return error.MissingProof;
                s.advance();
            }
            return;
        }
        if (!eq(m.cmd, "NOTICE")) return;
        const dir = f.next() orelse return;
        if (!one(dir, &.{ ":IDENTITY", ":E2EEKEY" })) return;
        if (!s.pending or m.tagged) return error.UnexpectedProof;
        const signer = s.phase == .local_signer or s.phase == .peer_signer;
        const device = s.phase == .local_device or s.phase == .peer_device;
        if (!(signer and eq(dir, ":IDENTITY")) and !(device and eq(dir, ":E2EEKEY"))) return error.UnexpectedProof;
        const cmd = f.next() orelse return error.InvalidProof;
        const acc = if (s.local()) s.cfg.local.bytes() else s.cfg.remote.bytes();
        try match(try field(f.next(), "account="), acc);
        if (eq(cmd, "END")) {
            try match(f.next(), if (signer) "keys=1" else "devices=1");
            if (!s.seen or f.next() != null) return error.MissingProof;
            s.advance();
            return;
        }
        if (s.seen) return error.DuplicateProof;
        const pin = if (s.local()) c.local_pin else s.cfg.peer_pin;
        if (signer) {
            try match(cmd, "KEY");
            const label = try field(f.next(), "label=");
            if (label.len > 64) return error.InvalidProof;
            const pubhex = try field(f.next(), "pub=");
            const sighex = try field(f.next(), "sig=");
            if (pubhex.len != 64 or sighex.len != 128) return error.InvalidProof;
            var pubkey: [32]u8 = undefined;
            _ = try std.fmt.hexToBytes(&pubkey, pubhex);
            if (!exact(u8, &pubkey, &pin.signing)) return error.UntrustedSigner;
            var sig: [64]u8 = undefined;
            _ = try std.fmt.hexToBytes(&sig, sighex);
            var buf: [256]u8 = undefined;
            const signed = try std.fmt.bufPrint(&buf, "ONYX-ACCOUNT-IDENTITY-v1\x00{s}\x00{s}\x00{s}", .{ acc, label, &pubkey });
            const ed = std.crypto.sign.Ed25519;
            var verifier = try ed.Signature.fromBytes(sig).verifier(try ed.PublicKey.fromBytes(pubkey));
            verifier.update(signed);
            try verifier.verifyStrict();
        } else {
            try match(cmd, "DEVICE");
            const id = try field(f.next(), "id=");
            try match(try field(f.next(), "alg="), odd.stored_algorithm);
            const rec = odd.parseCanonical(try field(f.next(), "key=")) orelse return error.InvalidDevice;
            const expected = odd.fromParts(pin.signing, pin.static_ecdh) orelse return error.InvalidDevice;
            var idbuf: [odd.device_id_len]u8 = undefined;
            if (!exact(u8, &rec, &expected) or !eq(id, odd.deviceId(rec, &idbuf))) return error.InvalidDevice;
        }
        if (f.next() != null) return error.InvalidProof;
        s.seen = true;
    }
};

const testing = std.testing;
fn fixtures() !struct { c: Context, s: State, k: std.crypto.sign.Ed25519.KeyPair } {
    const key = try std.crypto.sign.Ed25519.KeyPair.generateDeterministic(@splat(0x5a));
    const id = Id{ .signing = key.public_key.toBytes(), .static_ecdh = odd.kat_wrap };
    return .{ .c = .{ .server = "origin", .nick = "Me", .peer = "Bob", .room = "#room", .local_pin = id }, .s = try State.init(.{ .local = try Account.init("me"), .remote = try Account.init("bob"), .peer_pin = id, .policy = .off }, 14), .k = key };
}
test "tagged revocations and out-of-order authority facts fail closed while lookalike peers cannot supply grants" {
    const t = try fixtures();
    for ([_][]const u8{
        "@batch=z :origin CAP Me DEL :sasl",
        "@time=t :origin 901 Me :x",
        "@label=q :Bob!x@host ACCOUNT elsewhere",
        "@batch=z :origin EVENT Me MEDIA KIND-DENIED #room video",
        "@label=q :origin MODE #room +m",
        "@time=t :operator!u@h PROP #room encryption-policy :optional",
        "@time=t :origin EVENT Me CHANNEL PROP #room security",
        ":Bob!x@y PART #room",
        "@label=q :origin FAIL MEDIA TX_DENIED :publication disabled",
        ":origin EVENT Me MEDIA FUTURE-GRANT-CHANGE #room Bob",
    }) |line| {
        var s = t.s;
        s.phase = .ready;
        try testing.expectError(error.AuthorityChanged, s.line(t.c, 1, line));
    }
    var s = t.s;
    var req: [128]u8 = undefined;
    try testing.expectEqualStrings("CAP LIST", try s.request(t.c, &req));
    try s.line(t.c, 1, ":origin!x@peer CAP Me LIST :sasl account-notify");
    try testing.expect(!s.ready() and s.phase == .caps);
    try testing.expectError(error.EventOrder, s.line(t.c, 3, ":origin CAP Me LIST :sasl account-notify"));
    try testing.expectError(error.UnexpectedProof, s.line(t.c, 2, "@label=x :origin CAP Me LIST :sasl account-notify"));
    var previous = t.s;
    try testing.expectError(error.UnexpectedProof, previous.line(t.c, 1, ":origin 330 Me Bob bob :is logged in as"));
    try testing.expect(t.s.fresh(14 + lifetime_ms - 1) and !t.s.fresh(14 + lifetime_ms) and !t.s.fresh(13));
}
test "directory needs signed account and label plus pinned ODD1 signer wrap and derived device ID" {
    const t = try fixtures();
    const signed = "ONYX-ACCOUNT-IDENTITY-v1\x00bob\x00primary\x00" ++ odd.kat_signer;
    const sig = (try t.k.sign(signed, null)).toBytes();
    var linebuf: [600]u8 = undefined;
    const row = try std.fmt.bufPrint(&linebuf, ":origin NOTICE Me :IDENTITY KEY account=bob label=primary pub={x} sig={x}", .{ &odd.kat_signer, &sig });
    var s = t.s;
    s.phase = .peer_signer;
    s.pending = true;
    var damaged = s;
    linebuf[row.len - 1] = if (linebuf[row.len - 1] == '0') '1' else '0';
    if (damaged.line(t.c, 1, row)) return error.InvalidSignatureAccepted else |_| {}
    const good = try std.fmt.bufPrint(&linebuf, ":origin NOTICE Me :IDENTITY KEY account=bob label=primary pub={x} sig={x}", .{ &odd.kat_signer, &sig });
    try s.line(t.c, 1, good);
    try s.line(t.c, 2, ":origin NOTICE Me :IDENTITY END account=bob keys=1");
    _ = try s.request(t.c, &linebuf);
    const prefix = ":origin NOTICE Me :E2EEKEY DEVICE account=bob id=";
    const suffix = " alg=onyx-ogc1-v1 key=" ++ odd.kat_wire;
    var replaced = s;
    try testing.expectError(error.InvalidDevice, replaced.line(t.c, 3, prefix ++ "someone-else" ++ suffix));
    try s.line(t.c, 3, prefix ++ odd.kat_device_id ++ suffix);
    try s.line(t.c, 4, ":origin NOTICE Me :E2EEKEY END account=bob devices=1");
    try testing.expect(s.phase == .roster);
}
