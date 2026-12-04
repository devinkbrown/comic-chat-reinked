// SPDX-License-Identifier: AGPL-3.0-or-later
//! Source-only, two-attachment call owner. Tickets may be copied. They never
//! contain keys, counters, pointers, or replay windows. No C ABI is exported.
const std = @import("std");
const route = @import("media_route.zig");
const hs = @import("media_handshake.zig");
const pair = @import("media_pairwise.zig");
const frames = @import("media_frame.zig");
pub const authority = @import("media_authority.zig");
const control = @import("media_ws_control.zig");
const ws = @import("media_ws.zig");
const history = @import("media_key_history.zig");
const ecdh = @import("onyx/src/crypto/ecdh_p256.zig");
const entropy = @import("onyx/src/crypto/random.zig");
const ed = std.crypto.sign.Ed25519;
const wipe = std.crypto.secureZero;
const allocator = std.heap.page_allocator;

pub fn provisionKeyHistory(io: std.Io, directory: std.Io.Dir, device: Identity) !void {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    try history.provision(io, directory, device);
}
pub const Ticket = struct { id: [16]u8, generation: u64, nonce: [16]u8 };
pub const Identity = hs.TrustedPeerKeys;
pub const Header = frames.Header;
pub const Kind = frames.Kind;
pub const Route = pair.Route;
pub const headerFor = frames.headerFor;

pub const Name = struct {
    buf: [128]u8 = @splat(0),
    len: usize,
    fn lower(s: []const u8) Name {
        var n = Name{ .len = s.len };
        _ = std.ascii.lowerString(&n.buf, s);
        return n;
    }
    pub fn bytes(n: *const Name) []const u8 {
        return n.buf[0..n.len];
    }
};
pub const Address = struct { nick: Name, attachment: [16]u8 };
pub const NetworkOutput = struct {
    room: Name,
    len: usize,
    message: union(enum) { offer, group_key: struct { sender: Address, recipient: Address, epoch: u32 }, frame: Header, ws_datagram: Header },
};
pub const PlaybackOutput = struct { header: Header, len: usize };
pub const Receipt = struct { ticket: Ticket, sequence: u64, len: usize, tag: [16]u8 };
pub const max_pending = 8;
pub const max_pending_bytes = 8 * 1024 * 1024;
const Payload = union(enum) { offer, group_key, frame: Header, ws_datagram: Header, playback: Header };
const Output = struct {
    sequence: u64 = 0,
    tag: [16]u8 = @splat(0),
    payload: Payload = .offer,
    buffer: ?[]u8 = null,

    fn wipeAndConsume(output: *Output) void {
        wipe(u8, output.buffer.?);
        output.sequence = 0;
        output.tag = @splat(0);
        output.payload = .offer;
    }
    fn release(output: *Output) void {
        if (output.buffer) |buf| {
            if (output.sequence != 0) output.wipeAndConsume();
            allocator.free(buf);
            output.buffer = null;
        }
    }
};
const Participant = struct {
    nick: Name,
    id: Identity,
    attachment: [16]u8,
    fn asPeer(p: *const Participant) frames.Peer {
        return .{ .nick = p.nick.bytes(), .signing_key = p.id.signing, .attachment = p.attachment };
    }
    fn asParty(p: *const Participant) pair.Party {
        return .{ .nick = p.nick.bytes(), .attachment = p.attachment };
    }
};
pub const Grants = struct {
    audio: bool = false,
    video: bool = false,
    fn permits(g: Grants, kind: Kind) bool {
        return if (kind == .audio) g.audio else g.video;
    }
};
/// The host binds a unique ID to the authenticated physical WSS connection
/// and supplies grants for this exact local/remote pair from its verified roster.
pub const WsScope = struct {
    connection: [16]u8,
    server: []const u8,
    remote_nick: []const u8,
    local: Grants,
    remote: Grants,
};
const WsState = struct {
    connection: [16]u8,
    server: [253]u8 = @splat(0),
    server_len: usize,
    peer: Name,
    local: Grants,
    remote: Grants,
    key: ?ws.Key = null,
    audio_sequence: u32 = 0,
    video_sequence: u32 = 0,
};
const Call = struct {
    ticket: Ticket,
    room: Name,
    local: Participant,
    remote: ?Participant = null,
    ephemeral: ecdh.KeyPair,
    nonce: [32]u8,
    directory: std.Io.Dir,
    session: ?*pair.InternalSession = null,
    epoch: ?*frames.InternalEpoch = null,
    number: u32 = 0,
    group_key: [32]u8 = @splat(0),
    leader: bool = false,
    outputs: [max_pending]Output = @splat(.{}),
    next_sequence: u64 = 1,
    receipt_key: [32]u8,
    remote_offer_hash: ?[32]u8 = null,
    transport: ?WsState = null,
    auth: ?authority.State = null,
    pending_wrap: ?[32]u8 = null,
};

var gate: std.Io.Mutex = .init;
var slots: [8]?*Call = @splat(null);
fn invalidateOutputs(s: *Call) void {
    for (&s.outputs) |*output| output.release();
}
fn available(s: *Call, size: usize) !*Output {
    if (s.next_sequence == std.math.maxInt(u64)) return error.SequenceExhausted;
    var first: ?*Output = null;
    var pending: usize = 0;
    for (&s.outputs) |*output| {
        if (output.sequence == 0) {
            // Final takes do no allocation or freeing; producers retire the
            // already-wiped buffers before allocating their next result.
            output.release();
            if (first == null) first = output;
        } else pending += output.buffer.?.len;
    }
    if (size > max_pending_bytes - pending) return error.QueueFull;
    return first orelse error.QueueFull;
}
fn enqueue(s: *Call, output: *Output, payload: Payload, owned: []u8) Receipt {
    var sequence: [8]u8 = undefined;
    std.mem.writeInt(u64, &sequence, s.next_sequence, .big);
    var tag: [32]u8 = undefined;
    std.crypto.auth.hmac.sha2.HmacSha256.create(&tag, &sequence, &s.receipt_key);
    output.* = .{ .sequence = s.next_sequence, .tag = tag[0..16].*, .payload = payload, .buffer = owned };
    s.next_sequence += 1;
    return .{ .ticket = s.ticket, .sequence = output.sequence, .len = owned.len, .tag = output.tag };
}
fn findOutput(s: *Call, receipt: Receipt) !*Output {
    if (!std.meta.eql(s.ticket, receipt.ticket)) return error.WrongDestination;
    for (&s.outputs) |*out| {
        if (out.sequence != 0 and out.sequence == receipt.sequence and out.buffer.?.len == receipt.len and
            std.crypto.timing_safe.eql([16]u8, out.tag, receipt.tag)) return out;
    }
    return error.DeliveryConsumed;
}

fn lookup(ticket: Ticket) !*Call {
    for (slots) |entry| if (entry) |s| {
        if (s.ticket.generation == ticket.generation and std.mem.eql(u8, &s.ticket.id, &ticket.id) and
            std.mem.eql(u8, &s.ticket.nonce, &ticket.nonce)) return s;
    };
    return error.StaleGeneration;
}
fn discard(io: std.Io, s: *Call) void {
    for (&slots) |*entry| if (entry.* == s) {
        entry.* = null;
        break;
    };
    if (s.epoch) |e| e.destroy();
    if (s.session) |p| p.destroy();
    invalidateOutputs(s);
    s.directory.close(io);
    wipe(u8, std.mem.asBytes(s));
    allocator.destroy(s);
}

fn freshId() ![16]u8 {
    var id: [16]u8 = undefined;
    try entropy.fillOsEntropy(&id);
    if (std.mem.allEqual(u8, &id, 0)) return error.EntropyUnavailable;
    return id;
}
/// Start from a verified host context and an already provisioned private
/// per-device directory. One call per signing identity can be live here.
pub fn begin(io: std.Io, dir: std.Io.Dir, room: []const u8, nick: []const u8, local: Identity) !Ticket {
    return beginScoped(io, dir, room, nick, local, null, null);
}
pub fn beginWs(io: std.Io, dir: std.Io.Dir, room: []const u8, nick: []const u8, local: Identity, scope: WsScope) !Ticket {
    if (!ws.validServer(scope.server) or !route.validNick(scope.remote_nick) or std.ascii.eqlIgnoreCase(scope.remote_nick, nick) or std.mem.allEqual(u8, &scope.connection, 0)) return error.InvalidRoute;
    return beginScoped(io, dir, room, nick, local, scope, null);
}
/// Dedicated verified WSS connection, no outstanding IRC query/replayed
/// input. Its dispatch lane must report every authority line and local loss.
pub fn beginAuthenticatedWs(io: std.Io, dir: std.Io.Dir, room: []const u8, nick: []const u8, local: Identity, scope: WsScope, cfg: authority.Config) !Ticket {
    if (!ws.validServer(scope.server) or !route.validNick(scope.remote_nick) or std.ascii.eqlIgnoreCase(scope.remote_nick, nick) or std.mem.allEqual(u8, &scope.connection, 0)) return error.InvalidRoute;
    if (std.mem.eql(u8, &local.signing, &cfg.peer_pin.signing) or std.mem.eql(u8, &local.static_ecdh, &cfg.peer_pin.static_ecdh)) return error.InvalidDevice;
    var initial = scope;
    initial.local = .{};
    initial.remote = .{};
    return beginScoped(io, dir, room, nick, local, initial, try authority.State.init(cfg, std.Io.Clock.boot.now(io).toMilliseconds()));
}
fn authorityContext(s: *Call) authority.Context {
    const w = &s.transport.?;
    return .{ .server = w.server[0..w.server_len], .nick = s.local.nick.bytes(), .peer = w.peer.bytes(), .room = s.room.bytes(), .local_pin = s.local.id };
}
fn checkDeadline(io: std.Io, s: *Call) !void {
    if (s.auth) |*a| if (!a.fresh(std.Io.Clock.boot.now(io).toMilliseconds())) return error.AuthorityExpired;
}
fn admitted(io: std.Io, t: Ticket) !*Call {
    const s = try lookup(t);
    try checkDeadline(io, s);
    if (s.auth) |*a| if (!a.ready() or s.pending_wrap != null) return error.AuthorityPending;
    return s;
}
pub fn nextAuthorityRequest(io: std.Io, t: Ticket, connection: [16]u8, out: []u8) ![]const u8 {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try lookup(t);
    _ = try wsFor(s, connection);
    try checkDeadline(io, s);
    const a = if (s.auth) |*state| state else return error.Unavailable;
    return a.request(authorityContext(s), out);
}
pub fn expireAuthority(io: std.Io, id: [16]u8, connection: [16]u8) !bool {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    for (slots) |slot| if (slot) |s| {
        if (!std.mem.eql(u8, &s.ticket.id, &id)) continue;
        _ = try wsFor(s, connection);
        const a = if (s.auth) |*state| state else return error.Unavailable;
        if (a.fresh(std.Io.Clock.boot.now(io).toMilliseconds())) return false;
        discard(io, s);
        return true;
    };
    return error.StaleGeneration;
}
pub fn authorityLine(io: std.Io, id: [16]u8, connection: [16]u8, serial: u64, raw: []const u8) !void {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    for (slots) |slot| if (slot) |s| {
        if (!std.mem.eql(u8, &s.ticket.id, &id)) continue;
        const w = try wsFor(s, connection);
        const a = if (s.auth) |*state| state else return error.Unavailable;
        errdefer discard(io, s);
        try checkDeadline(io, s);
        try a.line(authorityContext(s), serial, raw);
        if (a.ready()) {
            w.local = .{ .audio = a.roster.local.?.audio, .video = a.roster.local.?.video };
            w.remote = .{ .audio = a.roster.remote.?.audio, .video = a.roster.remote.?.video };
            if (control.event(w.server[0..w.server_len], s.local.nick.bytes(), s.room.bytes(), raw)) |ev| {
                if (std.ascii.eqlIgnoreCase(ev.action, "E2EE-HANDSHAKE") and !expectedWsOffer(s, ev.detail)) return error.AttachmentChanged;
                if (std.ascii.eqlIgnoreCase(ev.action, "MACKEY")) {
                    var key = try ws.readKey(w.server[0..w.server_len], s.local.nick.bytes(), s.room.bytes(), raw);
                    defer wipe(u8, &key);
                    if (w.key) |*old| if (!std.crypto.timing_safe.eql(ws.Key, old.*, key)) return error.ChangedMacKey;
                    w.key = key;
                }
                if (std.ascii.eqlIgnoreCase(ev.action, "E2EE-GROUPKEY")) {
                    var parts = std.mem.splitScalar(u8, ev.detail, ' ');
                    const sender = parts.next() orelse return error.WrongRoute;
                    _ = parts.next() orelse return error.WrongRoute;
                    const target = parts.next() orelse return error.WrongRoute;
                    if (std.ascii.eqlIgnoreCase(target, s.local.nick.bytes())) {
                        if (!std.ascii.eqlIgnoreCase(sender, w.peer.bytes()) or s.pending_wrap != null) return error.UnexpectedControl;
                        var digest: [32]u8 = undefined;
                        std.crypto.hash.sha2.Sha256.hash(raw, &digest, .{});
                        s.pending_wrap = digest;
                        invalidateOutputs(s);
                    }
                }
            } else |_| {}
        }
        return;
    };
    return error.StaleGeneration;
}
fn beginScoped(io: std.Io, dir: std.Io.Dir, room: []const u8, nick: []const u8, local: Identity, scope: ?WsScope, auth: ?authority.State) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    if (!route.validRoom(room) or !route.validNick(nick)) return error.InvalidRoute;
    _ = try ed.PublicKey.fromBytes(local.signing);
    _ = try ecdh.parsePoint(local.static_ecdh);
    var vacant: ?*?*Call = null;
    const token = try freshId();
    for (&slots) |*entry| {
        if (entry.*) |s| {
            if (scope) |w| if (s.transport) |existing| if (std.mem.eql(u8, &existing.connection, &w.connection)) return error.AlreadyActive;
            if (std.mem.eql(u8, &local.signing, &s.local.id.signing)) return error.AlreadyActive;
            if (std.mem.eql(u8, &token, &s.ticket.id)) return error.EntropyUnavailable;
        } else vacant = entry;
    }
    const slot = vacant orelse return error.Capacity;
    const handle = try dir.openDir(io, ".", .{});
    errdefer handle.close(io);
    try history.verifyHistory(io, handle, local);
    const s = try allocator.create(Call);
    errdefer {
        wipe(u8, std.mem.asBytes(s));
        allocator.destroy(s);
    }
    var nonce: [32]u8 = undefined;
    try entropy.fillOsEntropy(&nonce);
    var receipt_key: [32]u8 = undefined;
    defer wipe(u8, &receipt_key);
    try entropy.fillOsEntropy(&receipt_key);
    const attachment = try freshId();
    s.* = .{ .ticket = .{ .id = token, .generation = 1, .nonce = try freshId() }, .room = Name.lower(room), .local = .{ .id = local, .nick = Name.lower(nick), .attachment = attachment }, .ephemeral = try ecdh.generate(), .nonce = nonce, .directory = handle, .receipt_key = receipt_key };
    if (scope) |w| {
        s.transport = .{ .connection = w.connection, .server_len = w.server.len, .local = w.local, .remote = w.remote, .peer = Name.lower(w.remote_nick) };
        @memcpy(s.transport.?.server[0..w.server.len], w.server);
    }
    s.auth = auth;
    slot.* = s;
    return s.ticket;
}

pub fn end(io: std.Io, ticket: Ticket) !void {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    discard(io, try lookup(ticket));
}

/// Connection/policy/device revocation addresses the whole original call,
/// even if a concurrent authorized epoch rotation already advanced its ticket.
pub fn revokeCall(io: std.Io, id: [16]u8) !void {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    for (slots) |entry| if (entry) |s| {
        if (std.mem.eql(u8, &s.ticket.id, &id)) {
            discard(io, s);
            return;
        }
    };
    return error.StaleGeneration;
}

pub fn queueOffer(io: std.Io, ticket: Ticket, signer: *const ed.KeyPair) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (!std.mem.eql(u8, &signer.public_key.toBytes(), &s.local.id.signing)) return error.WrongSigner;
    const out = try available(s, @sizeOf(hs.Wire));
    const wire = try hs.sign(s.room.bytes(), .{ .attachment = s.local.attachment, .ephemeral_ecdh = s.ephemeral.public_sec1, .call_nonce = s.nonce }, s.local.id.static_ecdh, signer);
    return enqueue(s, out, .offer, try allocator.dupe(u8, &wire));
}

fn tuple(p: *const Participant, buf: *[87]u8) []const u8 {
    const n = p.nick.len;
    @memcpy(buf[0..n], p.nick.bytes());
    buf[n] = ':';
    _ = std.base64.url_safe_no_pad.Encoder.encode(buf[n + 1 ..][0..22], &p.attachment);
    return buf[0 .. n + 23];
}
/// The host provides the exact current relay event and independently verified
/// peer keys. This two-party slice admits exactly one other physical attachment.
pub fn admit(io: std.Io, ticket: Ticket, event_room: []const u8, peer_nick: []const u8, attachment: [16]u8, trusted: Identity, wire: []const u8) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (s.transport != null) return error.WrongTransport;
    return admitLocked(s, event_room, peer_nick, attachment, trusted, wire);
}
fn admitLocked(s: *Call, event_room: []const u8, peer_nick: []const u8, attachment: [16]u8, trusted: Identity, wire: []const u8) !Ticket {
    if (!route.validNick(peer_nick) or !std.ascii.eqlIgnoreCase(event_room, s.room.bytes())) return error.InvalidRoute;
    if (s.transport) |*w| if (!std.ascii.eqlIgnoreCase(w.peer.bytes(), peer_nick)) return error.WrongRoute;
    if (s.session != null) return error.AlreadyAdmitted;
    const peer = hs.verify(s.room.bytes(), &trusted, wire) orelse return error.UnverifiedHandshake;
    if (!std.mem.eql(u8, &attachment, &peer.attachment)) return error.WrongAttachment;
    const next = try freshId();
    const p = try pair.InternalSession.create(s.room.bytes(), s.local.asParty(), &s.ephemeral.secret, &s.nonce, peer_nick, &peer);
    s.session = p;
    wipe(u8, &s.ephemeral.secret);
    s.remote = .{ .id = trusted, .nick = Name.lower(peer_nick), .attachment = peer.attachment };
    var a: [87]u8 = undefined;
    var b: [87]u8 = undefined;
    s.leader = std.mem.order(u8, tuple(&s.local, &a), tuple(&s.remote.?, &b)) == .lt;
    invalidateOutputs(s);
    s.ticket.generation += 1;
    s.ticket.nonce = next;
    return s.ticket;
}

fn install(io: std.Io, s: *Call, number: u32, key: *const [32]u8) !Ticket {
    // An authenticated rollback or a failed durability barrier retires the
    // entire call; an old key must never remain usable as a fallback.
    errdefer discard(io, s);
    const next = try freshId();
    const candidate = try frames.InternalEpoch.create(s.room.bytes(), number, key, s.local.asPeer());
    errdefer candidate.destroy();
    try history.reserve(io, s.directory, s.local.id, key);
    if (s.epoch) |old| old.destroy();
    wipe(u8, &s.group_key);
    s.group_key = key.*;
    s.epoch = candidate;
    s.number = number;
    invalidateOutputs(s);
    s.ticket.generation += 1;
    s.ticket.nonce = next;
    return s.ticket;
}

pub fn rotate(io: std.Io, ticket: Ticket) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (!s.leader or s.number == std.math.maxInt(u32)) return error.Unavailable;
    var key: [32]u8 = undefined;
    defer wipe(u8, &key);
    entropy.fillOsEntropy(&key) catch |err| {
        discard(io, s);
        return err;
    };
    return install(io, s, s.number + 1, &key);
}

pub fn queueWrap(io: std.Io, ticket: Ticket) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (!s.leader or s.number == 0) return error.Unavailable;
    const out = try available(s, @sizeOf(pair.Wrapped));
    const frame = try s.session.?.wrap(s.number, &s.group_key);
    return enqueue(s, out, .group_key, try allocator.dupe(u8, &frame));
}
pub fn acceptWrap(io: std.Io, ticket: Ticket, incoming: Route, ciphertext: []const u8) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (s.transport != null) return error.WrongTransport;
    return acceptWrapLocked(io, s, incoming, ciphertext);
}
fn acceptWrapLocked(io: std.Io, s: *Call, incoming: Route, ciphertext: []const u8) !Ticket {
    const p = s.session orelse return error.Unavailable;
    if (s.leader) return error.WrongLeader;
    var key = try p.unwrap(incoming, s.number, ciphertext);
    defer wipe(u8, &key);
    return install(io, s, incoming.epoch, &key);
}
pub fn queueSealed(io: std.Io, ticket: Ticket, signer: *const ed.KeyPair, kind: Kind, plaintext: []const u8) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (s.transport != null) return error.WrongTransport;
    const e = s.epoch orelse return error.Unavailable;
    if (plaintext.len == 0 or plaintext.len > frames.max_plaintext) return error.InvalidLength;
    const out = try available(s, plaintext.len + frames.overhead);
    const header = try headerFor(s.room.bytes(), s.local.nick.bytes(), kind);
    const frame = try e.seal(allocator, signer, kind, plaintext);
    return enqueue(s, out, .{ .frame = header }, frame);
}
pub fn queuePlayback(io: std.Io, ticket: Ticket, header: Header, frame: []const u8) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    if (s.transport != null) return error.WrongTransport;
    return queueInnerPlayback(s, header, frame);
}
fn queueInnerPlayback(s: *Call, header: Header, frame: []const u8) !Receipt {
    const e = s.epoch orelse return error.Unavailable;
    if (frame.len <= frames.overhead or frame.len > frames.max_plaintext + frames.overhead) return error.InvalidLength;
    const out = try available(s, frame.len - frames.overhead);
    const plain = try e.open(allocator, s.remote.?.asPeer(), header, frame);
    return enqueue(s, out, .{ .playback = header }, plain);
}

fn wsFor(s: *Call, connection: [16]u8) !*WsState {
    const w = if (s.transport) |*w| w else return error.WrongTransport;
    if (!std.mem.eql(u8, &w.connection, &connection)) return error.WrongTransport;
    return w;
}
fn scopedEvent(s: *Call, connection: [16]u8, line: []const u8) !control.Event {
    const w = try wsFor(s, connection);
    return control.event(w.server[0..w.server_len], s.local.nick.bytes(), s.room.bytes(), line);
}
/// expected_attachment comes from a separate trusted confirmation of this
/// physical peer. The signed event and roster nick alone cannot supply it.
pub fn admitWsEvent(io: std.Io, ticket: Ticket, connection: [16]u8, expected_attachment: [16]u8, trusted: Identity, line: []const u8) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    const ev = try scopedEvent(s, connection, line);
    if (!std.ascii.eqlIgnoreCase(ev.action, "E2EE-HANDSHAKE")) return error.WrongEvent;
    if (!expectedWsOffer(s, ev.detail)) {
        discard(io, s);
        return error.AttachmentChanged;
    }
    var fields = std.mem.splitScalar(u8, ev.detail, ' ');
    if (s.auth) |state| if (!std.meta.eql(state.cfg.peer_pin, trusted)) return error.UntrustedSigner;
    const peer = fields.next() orelse return error.WrongEvent;
    const wire = try control.trailing(fields.rest());
    return admitLocked(s, s.room.bytes(), peer, expected_attachment, trusted, wire);
}
pub fn acceptWsWrapEvent(io: std.Io, ticket: Ticket, connection: [16]u8, line: []const u8) !Ticket {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try lookup(ticket);
    _ = try wsFor(s, connection);
    try checkDeadline(io, s);
    if (s.auth) |*a| {
        if (!a.ready()) return error.AuthorityPending;
        if (s.pending_wrap) |expected| {
            var digest: [32]u8 = undefined;
            std.crypto.hash.sha2.Sha256.hash(line, &digest, .{});
            if (!std.crypto.timing_safe.eql([32]u8, expected, digest)) return error.WrongEvent;
        } else return error.UnexpectedControl;
    }
    const ev = try scopedEvent(s, connection, line);
    if (!std.ascii.eqlIgnoreCase(ev.action, "E2EE-GROUPKEY")) return error.WrongEvent;
    var fields = std.mem.splitScalar(u8, ev.detail, ' ');
    const from = fields.next() orelse return error.WrongEvent;
    const sender = try control.decode(16, std.base64.url_safe_no_pad, fields.next() orelse return error.WrongEvent);
    const to = fields.next() orelse return error.WrongEvent;
    const dest = try control.decode(16, std.base64.url_safe_no_pad, fields.next() orelse return error.WrongEvent);
    const token = fields.next() orelse return error.WrongEvent;
    if (token.len == 0 or token.len > 10 or token[0] == '0') return error.InvalidEpoch;
    for (token) |c| if (!std.ascii.isDigit(c)) return error.InvalidEpoch;
    const epoch = std.fmt.parseInt(u32, token, 10) catch return error.InvalidEpoch;
    const wrapped = try control.decode(@sizeOf(pair.Wrapped), std.base64.standard, try control.trailing(fields.rest()));
    const next = try acceptWrapLocked(io, s, .{ .room = s.room.bytes(), .sender = .{ .nick = from, .attachment = sender }, .recipient = .{ .nick = to, .attachment = dest }, .epoch = epoch }, &wrapped);
    s.pending_wrap = null;
    return next;
}
/// A fresh roster + new owner is required following scoped membership,
/// attachment or kind changes. Use the stable call ID to tolerate concurrent
/// epoch advancement. Other server/IRC authority losses require revokeCall.
pub fn observeWsTopology(io: std.Io, id: [16]u8, connection: [16]u8, line: []const u8) !bool {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    for (slots) |slot| if (slot) |s| {
        if (!std.mem.eql(u8, &id, &s.ticket.id)) continue;
        const ev = try scopedEvent(s, connection, line);
        if (std.ascii.eqlIgnoreCase(ev.action, "E2EE-HANDSHAKE")) {
            if (!expectedWsOffer(s, ev.detail)) {
                discard(io, s);
                return true;
            }
            return false;
        }
        for ([_][]const u8{ "JOIN", "LEAVE", "MUTE", "UNMUTE", "KIND-DENIED", "E2EE-DETACH" }) |action| {
            if (std.ascii.eqlIgnoreCase(ev.action, action)) {
                discard(io, s);
                return true;
            }
        }
        return false;
    };
    return error.StaleGeneration;
}
fn expectedWsOffer(s: *Call, detail: []const u8) bool {
    var flds = std.mem.splitScalar(u8, detail, ' ');
    const nick = flds.next() orelse return false;
    const wire = control.trailing(flds.rest()) catch return false;
    if (std.ascii.eqlIgnoreCase(nick, s.local.nick.bytes())) {
        const own = hs.verify(s.room.bytes(), &s.local.id, wire) orelse return false;
        return std.mem.eql(u8, &own.attachment, &s.local.attachment) and std.mem.eql(u8, &own.call_nonce, &s.nonce) and
            std.mem.eql(u8, &own.ephemeral_ecdh, &s.ephemeral.public_sec1);
    }
    if (!std.ascii.eqlIgnoreCase(nick, s.transport.?.peer.bytes())) return false;
    if (wire.len != @sizeOf(hs.Wire)) return false;
    var digest: [32]u8 = undefined;
    std.crypto.hash.sha2.Sha256.hash(wire, &digest, .{});
    if (s.remote_offer_hash) |expected| return std.crypto.timing_safe.eql([32]u8, expected, digest);
    // Pin the first observed relay offer even while independent confirmation
    // is pending. The checked admission still verifies the signature and pin.
    s.remote_offer_hash = digest;
    return true;
}
pub fn acceptWsMacKey(io: std.Io, ticket: Ticket, connection: [16]u8, line: []const u8) !void {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    const w = try wsFor(s, connection);
    var key = ws.readKey(w.server[0..w.server_len], s.local.nick.bytes(), s.room.bytes(), line) catch |err| {
        // Once the owner-server and destination match, unusable replacement
        // material cannot leave the old relay grant active.
        if (err == error.InvalidMacKey) discard(io, s);
        return err;
    };
    defer wipe(u8, &key);
    if (w.key) |*known| {
        if (!std.crypto.timing_safe.eql(ws.Key, known.*, key)) {
            discard(io, s);
            return error.ChangedMacKey;
        }
        return;
    }
    w.key = key;
}

pub fn queueWsSealed(io: std.Io, ticket: Ticket, connection: [16]u8, signer: *const ed.KeyPair, kind: Kind, timestamp: u64, plaintext: []const u8) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    const w = try wsFor(s, connection);
    const e = s.epoch orelse return error.Unavailable;
    const key = if (w.key) |*k| k else return error.MissingMacKey;
    if (!w.local.permits(kind)) return error.KindDenied;
    if (timestamp > ws.max_timestamp) return error.InvalidTimestamp;
    if (plaintext.len == 0 or plaintext.len > frames.max_plaintext) return error.InvalidLength;
    const size = ws.overhead + frames.overhead + plaintext.len;
    const out = try available(s, size);
    const header = try headerFor(s.room.bytes(), s.local.nick.bytes(), kind);
    const datagram = try allocator.alloc(u8, size);
    errdefer allocator.free(datagram);
    const inner = try e.seal(allocator, signer, kind, plaintext);
    defer allocator.free(inner);
    const sequence = if (kind == .audio) &w.audio_sequence else &w.video_sequence;
    _ = try ws.encode(key, header, sequence.*, timestamp, inner, datagram);
    sequence.* +%= 1;
    return enqueue(s, out, .{ .ws_datagram = header }, datagram);
}

pub fn queueWsPlayback(io: std.Io, ticket: Ticket, connection: [16]u8, packet: []const u8) !Receipt {
    gate.lockUncancelable(io);
    defer gate.unlock(io);
    const s = try admitted(io, ticket);
    const w = try wsFor(s, connection);
    if (w.key == null) return error.MissingMacKey;
    const view = try ws.parseRelayed(packet);
    const kind: Kind = if (view.header.band == 66) .audio else if (view.header.keyframe) .video_keyframe else .video_delta;
    if (!w.remote.permits(kind)) return error.KindDenied;
    return queueInnerPlayback(s, view.header, view.payload);
}

/// Final memory handoff. The destination supplies its CURRENT ticket. Only
/// receipts should travel through deferred host queues. On Busy retry the
/// receipt later. An error leaves both destination and receipt untouched.
pub fn takeNetwork(io: std.Io, destination: Ticket, receipt: Receipt, dst: []u8) !NetworkOutput {
    return takeNetworkScoped(io, destination, null, receipt, dst);
}
pub fn takeWsNetwork(io: std.Io, destination: Ticket, connection: [16]u8, receipt: Receipt, dst: []u8) !NetworkOutput {
    return takeNetworkScoped(io, destination, connection, receipt, dst);
}
fn takeNetworkScoped(io: std.Io, destination: Ticket, connection: ?[16]u8, receipt: Receipt, dst: []u8) !NetworkOutput {
    if (!gate.tryLock()) return error.Busy;
    defer gate.unlock(io);
    const s = try admitted(io, destination);
    if (connection) |c| {
        _ = try wsFor(s, c);
    } else if (s.transport != null) return error.WrongTransport;
    const out = try findOutput(s, receipt);
    const meta = NetworkOutput{ .room = s.room, .len = receipt.len, .message = switch (out.payload) {
        .offer => .offer,
        .frame => |h| .{ .frame = h },
        .ws_datagram => |h| .{ .ws_datagram = h },
        .group_key => .{ .group_key = .{ .sender = .{ .nick = s.local.nick, .attachment = s.local.attachment }, .recipient = .{ .nick = s.remote.?.nick, .attachment = s.remote.?.attachment }, .epoch = s.number } },
        .playback => return error.WrongOutput,
    } };
    if (dst.len < receipt.len) return error.BufferTooSmall;
    @memcpy(dst[0..receipt.len], out.buffer.?);
    out.wipeAndConsume();
    return meta;
}
pub fn takePlayback(io: std.Io, destination: Ticket, receipt: Receipt, dst: []u8) !PlaybackOutput {
    if (!gate.tryLock()) return error.Busy;
    defer gate.unlock(io);
    const out = try findOutput(try admitted(io, destination), receipt);
    if (out.payload != .playback) return error.WrongOutput;
    if (dst.len < receipt.len) return error.BufferTooSmall;
    const meta = PlaybackOutput{ .header = out.payload.playback, .len = receipt.len };
    @memcpy(dst[0..receipt.len], out.buffer.?);
    out.wipeAndConsume();
    return meta;
}
pub fn drop(io: std.Io, destination: Ticket, receipt: Receipt) !void {
    if (!gate.tryLock()) return error.Busy;
    defer gate.unlock(io);
    (try findOutput(try admitted(io, destination), receipt)).wipeAndConsume();
}

const testing = std.testing;
const f = @import("tests/media_pairwise_data.zig");
fn fixtureIdentity(person: f.Member) Identity {
    const keys = ed.KeyPair.generateDeterministic(@splat(person.sign_seed)) catch unreachable;
    return .{ .signing = keys.public_key.toBytes(), .static_ecdh = f.point(person.identity) };
}
const Capture = struct {
    content: [512]u8 = undefined,
    len: usize = 0,
    times: usize = 0,
    fn network(c: *Capture, io: std.Io, t: Ticket, receipt: Receipt) !void {
        const output = try takeNetwork(io, t, receipt, &c.content);
        c.len = output.len;
        c.times += 1;
    }
    fn playback(c: *Capture, io: std.Io, t: Ticket, receipt: Receipt) !void {
        const output = try takePlayback(io, t, receipt, &c.content);
        c.len = output.len;
        c.times += 1;
    }
    fn bytes(c: *const Capture) []const u8 {
        return c.content[0..c.len];
    }
};
const Actor = struct {
    keys: ed.KeyPair,
    identity: Identity,
    nick: []const u8,
    start: Ticket,
    current: Ticket,
    wire: Capture = .{},
    attachment: [16]u8,
    fn beginFixture(dir: std.Io.Dir, person: f.Member) !Actor {
        return beginTransportFixture(dir, person, null);
    }
    fn beginTransportFixture(dir: std.Io.Dir, person: f.Member, scope: ?WsScope) !Actor {
        const keys = try ed.KeyPair.generateDeterministic(@splat(person.sign_seed));
        const identity = Identity{ .signing = keys.public_key.toBytes(), .static_ecdh = f.point(person.identity) };
        const ticket = if (scope) |w| try beginWs(testing.io, dir, f.room, person.nick, identity, w) else try begin(testing.io, dir, f.room, person.nick, identity);
        errdefer end(testing.io, ticket) catch {};
        var a = Actor{ .keys = keys, .identity = identity, .nick = person.nick, .start = ticket, .current = ticket, .attachment = undefined };
        const offer = try queueOffer(testing.io, ticket, &keys);
        if (scope) |w| {
            a.wire.len = (try takeWsNetwork(testing.io, ticket, w.connection, offer, &a.wire.content)).len;
        } else try a.wire.network(testing.io, ticket, offer);
        a.attachment = (hs.verify(f.room, &identity, a.wire.bytes()) orelse return error.InvalidOffer).attachment;
        return a;
    }
    fn admitOther(a: *Actor, b: *const Actor) !void {
        if ((try lookup(a.current)).transport) |w| {
            var buf: [1024]u8 = undefined;
            const line = try std.fmt.bufPrint(&buf, ":{s} EVENT {s} MEDIA E2EE-HANDSHAKE {s} {s} :{s}", .{ w.server[0..w.server_len], a.nick, f.room, b.nick, b.wire.bytes() });
            a.current = try admitWsEvent(testing.io, a.current, w.connection, b.attachment, b.identity, line);
        } else a.current = try admit(testing.io, a.current, f.room, b.nick, b.attachment, b.identity, b.wire.bytes());
    }
    fn release(a: *const Actor) void {
        revokeCall(testing.io, a.start.id) catch {};
    }
    fn party(a: *const Actor) pair.Party {
        return .{ .nick = a.nick, .attachment = a.attachment };
    }
};

test "owner generation, copied tickets, published wire, fresh restart and stale callback isolation" {
    const io = testing.io;
    var tmp_a = testing.tmpDir(.{});
    defer tmp_a.cleanup();
    var tmp_b = testing.tmpDir(.{});
    defer tmp_b.cleanup();
    try provisionKeyHistory(io, tmp_a.dir, fixtureIdentity(f.alice));
    try provisionKeyHistory(io, tmp_b.dir, fixtureIdentity(f.bob));
    var a = try Actor.beginFixture(tmp_a.dir, f.alice);
    defer a.release();
    var b = try Actor.beginFixture(tmp_b.dir, f.bob);
    defer b.release();
    try testing.expectError(error.AlreadyActive, begin(io, tmp_a.dir, f.room, a.nick, a.identity));
    try testing.expectError(error.InvalidRoute, begin(io, tmp_a.dir, "#FÉ", a.nick, a.identity));
    try testing.expectError(error.WrongAttachment, admit(io, a.current, f.room, b.nick, a.attachment, b.identity, b.wire.bytes()));
    try a.admitOther(&b);
    try b.admitOther(&a);
    var guessed = a.start;
    guessed.generation = a.current.generation;
    try testing.expectError(error.StaleGeneration, rotate(io, guessed));
    try testing.expectError(error.Unavailable, rotate(io, b.current));
    var published = Capture{};
    try testing.expectError(error.StaleGeneration, queueOffer(io, a.start, &a.keys));
    a.current = try rotate(io, a.current);
    var wrapped = Capture{};
    try wrapped.network(io, a.current, try queueWrap(io, a.current));
    // Inspect only in this fixture to model an authenticated leader trying
    // to install a previously used group secret in a fresh handshake.
    var prior_key = (try lookup(a.current)).group_key;
    defer wipe(u8, &prior_key);
    var incoming = Route{ .room = f.room, .sender = a.party(), .recipient = b.party(), .epoch = 1 };
    b.current = try acceptWrap(io, b.current, incoming, wrapped.bytes());
    const copy = a.current;
    var x = Capture{};
    var y = Capture{};
    try x.network(io, a.current, try queueSealed(io, a.current, &a.keys, .audio, "one"));
    try y.network(io, copy, try queueSealed(io, copy, &a.keys, .audio, "two"));
    try testing.expectEqualSlices(u8, x.bytes()[16..24], y.bytes()[16..24]);
    try testing.expectEqual(@as(u32, 1), std.mem.readInt(u32, y.bytes()[24..28], .big));
    const h = try headerFor(f.room, a.nick, .audio);
    try published.playback(io, b.current, try queuePlayback(io, b.current, h, y.bytes()));
    try testing.expectEqualStrings("two", published.bytes());
    try testing.expectError(error.Replay, queuePlayback(io, b.current, h, y.bytes()));
    const prior_b = b.current;
    a.current = try rotate(io, copy);
    try testing.expectError(error.StaleGeneration, queueSealed(io, copy, &a.keys, .audio, "late"));
    try wrapped.network(io, a.current, try queueWrap(io, a.current));
    incoming.epoch = 2;
    b.current = try acceptWrap(io, b.current, incoming, wrapped.bytes());
    try testing.expectError(error.StaleGeneration, queuePlayback(io, prior_b, h, x.bytes()));
    try testing.expectEqual(@as(usize, 1), published.times);
    try revokeCall(io, a.start.id);
    try revokeCall(io, b.start.id);
    var a2 = try Actor.beginFixture(tmp_a.dir, f.alice);
    defer a2.release();
    var b2 = try Actor.beginFixture(tmp_b.dir, f.bob);
    defer b2.release();
    const first = hs.verify(f.room, &a.identity, a.wire.bytes()).?;
    const restart = hs.verify(f.room, &a2.identity, a2.wire.bytes()).?;
    try testing.expect(!std.mem.eql(u8, &first.ephemeral_ecdh, &restart.ephemeral_ecdh));
    try testing.expect(!std.mem.eql(u8, &first.call_nonce, &restart.call_nonce));
    try testing.expect(!std.mem.eql(u8, &first.attachment, &restart.attachment));
    try testing.expectError(error.StaleGeneration, revokeCall(io, a.start.id));
    try a2.admitOther(&b2);
    try b2.admitOther(&a2);
    incoming.sender = a2.party();
    incoming.recipient = b2.party();
    try testing.expectError(error.AuthenticationFailed, acceptWrap(io, b2.current, incoming, wrapped.bytes()));
    a2.current = try rotate(io, a2.current);
    try wrapped.network(io, a2.current, try queueWrap(io, a2.current));
    incoming.epoch = 1;
    b2.current = try acceptWrap(io, b2.current, incoming, wrapped.bytes());
    try testing.expectError(error.WrongRoute, queuePlayback(io, b2.current, h, x.bytes()));
    try testing.expectEqual(@as(usize, 1), published.times);
    incoming.epoch = 2;
    const compromised = try (try lookup(a2.current)).session.?.wrap(2, &prior_key);
    try testing.expectError(error.ReusedGroupKey, acceptWrap(io, b2.current, incoming, &compromised));
    try testing.expectError(error.StaleGeneration, queuePlayback(io, b2.current, h, y.bytes()));
}

test "deferred network and playback take validate destination type generation and enforce bounded ownership" {
    const io = testing.io;
    var da = testing.tmpDir(.{});
    defer da.cleanup();
    var db = testing.tmpDir(.{});
    defer db.cleanup();
    try provisionKeyHistory(io, da.dir, fixtureIdentity(f.alice));
    try provisionKeyHistory(io, db.dir, fixtureIdentity(f.bob));
    var a = try Actor.beginFixture(da.dir, f.alice);
    defer a.release();
    var b = try Actor.beginFixture(db.dir, f.bob);
    defer b.release();

    var dest: [512]u8 = @splat(0x91);
    const old_offer = try queueOffer(io, a.current, &a.keys);
    try a.admitOther(&b);
    try b.admitOther(&a);
    try testing.expectError(error.WrongDestination, takeNetwork(io, a.current, old_offer, &dest));
    a.current = try rotate(io, a.current);
    const wrapped = try queueWrap(io, a.current);
    const w = try takeNetwork(io, a.current, wrapped, &dest);
    const r = w.message.group_key;
    try testing.expectEqualStrings((try lookup(a.current)).room.bytes(), w.room.bytes());
    try testing.expect(std.ascii.eqlIgnoreCase(r.sender.nick.bytes(), a.nick));
    try testing.expect(std.ascii.eqlIgnoreCase(r.recipient.nick.bytes(), b.nick));
    try testing.expectEqual(a.attachment, r.sender.attachment);
    try testing.expectEqual(b.attachment, r.recipient.attachment);
    try testing.expectEqual(@as(u32, 1), r.epoch);
    b.current = try acceptWrap(io, b.current, .{ .room = w.room.bytes(), .epoch = r.epoch, .sender = .{ .nick = r.sender.nick.bytes(), .attachment = r.sender.attachment }, .recipient = .{ .nick = r.recipient.nick.bytes(), .attachment = r.recipient.attachment } }, dest[0..w.len]);
    var pending: [max_pending]Receipt = undefined;
    for (&pending) |*p| p.* = try queueSealed(io, a.current, &a.keys, .audio, "outbound");
    try testing.expectError(error.QueueFull, queueSealed(io, a.current, &a.keys, .audio, "full"));
    try testing.expectError(error.WrongDestination, drop(io, b.current, pending[0]));
    var forged = pending[0];
    forged.sequence = pending[1].sequence;
    try testing.expectError(error.DeliveryConsumed, drop(io, a.current, forged));
    forged = pending[0];
    forged.len -= 1;
    try testing.expectError(error.DeliveryConsumed, drop(io, a.current, forged));
    var small = [_]u8{0x91};
    try testing.expectError(error.BufferTooSmall, takeNetwork(io, a.current, pending[0], &small));
    try testing.expectError(error.WrongOutput, takePlayback(io, a.current, pending[0], &small));
    try testing.expectEqual(@as(u8, 0x91), small[0]);
    const net = try takeNetwork(io, a.current, pending[0], &dest);
    try testing.expectEqual(@as(u32, 0), std.mem.readInt(u32, dest[24..28], .big));
    try testing.expectError(error.DeliveryConsumed, takeNetwork(io, a.current, pending[0], &dest));
    for (&pending) |*p| p.* = try queueSealed(io, b.current, &b.keys, .video_delta, "local");
    try testing.expectError(error.QueueFull, queuePlayback(io, b.current, net.message.frame, dest[0..net.len]));
    try drop(io, b.current, pending[0]);
    const play = try queuePlayback(io, b.current, net.message.frame, dest[0..net.len]);
    try testing.expectError(error.Replay, blk: {
        try drop(io, b.current, pending[1]);
        break :blk queuePlayback(io, b.current, net.message.frame, dest[0..net.len]);
    });
    @memset(&dest, 0x91);
    try testing.expectError(error.WrongOutput, takeNetwork(io, b.current, play, &dest));
    try testing.expectError(error.BufferTooSmall, takePlayback(io, b.current, play, &small));
    try testing.expect(std.mem.allEqual(u8, &dest, 0x91));
    const storage = (try findOutput(try lookup(b.current), play)).buffer.?;
    const playback = try takePlayback(io, b.current, play, &dest);
    try testing.expectEqual(net.message.frame, playback.header);
    try testing.expectEqualStrings("outbound", dest[0..playback.len]);
    try testing.expect(std.mem.allEqual(u8, dest[playback.len..], 0x91));
    try testing.expect(std.mem.allEqual(u8, storage, 0));
    try testing.expectError(error.DeliveryConsumed, drop(io, b.current, play));
    const next_receipt = try queueSealed(io, a.current, &a.keys, .audio, "later");
    _ = try takeNetwork(io, a.current, next_receipt, &dest);
    try testing.expectEqual(@as(u32, max_pending), std.mem.readInt(u32, dest[24..28], .big));
    const delayed = try queueSealed(io, a.current, &a.keys, .audio, "epoch one");
    a.current = try rotate(io, a.current);
    try testing.expectError(error.WrongDestination, takeNetwork(io, a.current, delayed, &dest));
    try testing.expectError(error.StaleGeneration, takeNetwork(io, delayed.ticket, delayed, &dest));

    const large = try testing.allocator.alloc(u8, 3 * 1024 * 1024);
    defer testing.allocator.free(large);
    @memset(large, 0x42);
    _ = try queueSealed(io, a.current, &a.keys, .video_keyframe, large);
    _ = try queueSealed(io, a.current, &a.keys, .video_keyframe, large);
    try testing.expectError(error.QueueFull, queueSealed(io, a.current, &a.keys, .video_keyframe, large));
}

test "a parked media consumer cannot block revocation or take old receipts after teardown and restart" {
    const io = testing.io;
    var da = testing.tmpDir(.{});
    defer da.cleanup();
    var db = testing.tmpDir(.{});
    defer db.cleanup();
    try provisionKeyHistory(io, da.dir, fixtureIdentity(f.alice));
    try provisionKeyHistory(io, db.dir, fixtureIdentity(f.bob));
    var a = try Actor.beginFixture(da.dir, f.alice);
    defer a.release();
    var b = try Actor.beginFixture(db.dir, f.bob);
    defer b.release();
    try a.admitOther(&b);
    try b.admitOther(&a);
    a.current = try rotate(io, a.current);
    var wire = Capture{};
    try wire.network(io, a.current, try queueWrap(io, a.current));
    b.current = try acceptWrap(io, b.current, .{ .room = f.room, .sender = a.party(), .recipient = b.party(), .epoch = 1 }, wire.bytes());
    try wire.network(io, a.current, try queueSealed(io, a.current, &a.keys, .audio, "private"));
    const playback = try queuePlayback(io, b.current, try headerFor(f.room, a.nick, .audio), wire.bytes());
    const outgoing = try queueSealed(io, b.current, &b.keys, .audio, "local");
    const Worker = struct {
        playback: Receipt,
        outgoing: Receipt,
        parked: std.Io.Event = .unset,
        resume_consumer: std.Io.Event = .unset,
        busy: bool = false,
        stale: bool = false,
        fn run(w: *@This()) void {
            var dst: [512]u8 = @splat(0x73);
            if (takePlayback(testing.io, w.playback.ticket, w.playback, &dst)) |_| {} else |err| {
                w.busy = err == error.Busy and std.mem.allEqual(u8, &dst, 0x73);
            }
            w.parked.set(testing.io);
            w.resume_consumer.waitUncancelable(testing.io);
            if (takePlayback(testing.io, w.playback.ticket, w.playback, &dst)) |_| return else |err| {
                if (err != error.StaleGeneration) return;
            }
            if (takeNetwork(testing.io, w.outgoing.ticket, w.outgoing, &dst)) |_| return else |err| {
                w.stale = err == error.StaleGeneration and std.mem.allEqual(u8, &dst, 0x73);
            }
        }
    };
    var w = Worker{ .playback = playback, .outgoing = outgoing };
    gate.lockUncancelable(io);
    const worker = std.Thread.spawn(.{}, Worker.run, .{&w}) catch |err| {
        gate.unlock(io);
        return err;
    };
    w.parked.waitUncancelable(io);
    gate.unlock(io);
    var worker_joined = false;
    defer if (!worker_joined) {
        w.resume_consumer.set(io);
        worker.join();
    };
    try revokeCall(io, b.start.id);
    const replacement = try Actor.beginFixture(db.dir, f.bob);
    defer replacement.release();
    var dst: [512]u8 = @splat(0x73);
    try testing.expectError(error.WrongDestination, takePlayback(io, replacement.current, playback, &dst));
    try testing.expectError(error.WrongDestination, takeNetwork(io, replacement.current, outgoing, &dst));
    w.resume_consumer.set(io);
    worker.join();
    worker_joined = true;
    try testing.expect(w.busy and w.stale);
    try testing.expect(std.mem.allEqual(u8, &dst, 0x73));
}

test "WSS owner binds physical connection signed sender grants MACKEY and replay to its generation" {
    const io = testing.io;
    var da = testing.tmpDir(.{});
    defer da.cleanup();
    var db = testing.tmpDir(.{});
    defer db.cleanup();
    try provisionKeyHistory(io, da.dir, fixtureIdentity(f.alice));
    try provisionKeyHistory(io, db.dir, fixtureIdentity(f.bob));
    const ac: [16]u8 = @splat(0x21);
    const bc: [16]u8 = @splat(0x32);
    var a = try Actor.beginTransportFixture(da.dir, f.alice, .{ .connection = ac, .server = "relay.test", .remote_nick = f.bob.nick, .local = .{ .audio = true }, .remote = .{ .video = true } });
    defer a.release();
    var b = try Actor.beginTransportFixture(db.dir, f.bob, .{ .connection = bc, .server = "relay.test", .remote_nick = f.alice.nick, .local = .{ .video = true }, .remote = .{ .audio = true } });
    defer b.release();
    try testing.expectError(error.WrongTransport, admit(io, a.current, f.room, "Other", b.attachment, b.identity, b.wire.bytes()));
    try a.admitOther(&b);
    try b.admitOther(&a);
    a.current = try rotate(io, a.current);
    var wire: [512]u8 = undefined;
    const wrap = try queueWrap(io, a.current);
    try testing.expectError(error.WrongTransport, takeNetwork(io, a.current, wrap, &wire));
    try testing.expectError(error.WrongTransport, takeWsNetwork(io, a.current, bc, wrap, &wire));
    const w = try takeWsNetwork(io, a.current, ac, wrap, &wire);
    var from: [22]u8 = undefined;
    var to: [22]u8 = undefined;
    var wrap_b64: [80]u8 = undefined;
    var wrap_line: [512]u8 = undefined;
    const delivered = try std.fmt.bufPrint(&wrap_line, ":relay.test EVENT MediaBob MEDIA E2EE-GROUPKEY {s} MediaAlice {s} {s} {s} 1 :{s}", .{ f.room, std.base64.url_safe_no_pad.Encoder.encode(&from, &a.attachment), b.nick, std.base64.url_safe_no_pad.Encoder.encode(&to, &b.attachment), std.base64.standard.Encoder.encode(&wrap_b64, wire[0..w.len]) });
    try testing.expectError(error.WrongTransport, acceptWsWrapEvent(io, b.current, ac, delivered));
    b.current = try acceptWsWrapEvent(io, b.current, bc, delivered);
    try testing.expectError(error.MissingMacKey, queueWsSealed(io, a.current, ac, &a.keys, .audio, 0, "test"));
    const sample = "AyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyM=";
    const bob_sample = "BCMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyM=";
    const keyline = ":relay.test EVENT MediaAlice MEDIA MACKEY #Media[Review] " ++ sample;
    for ([_][]const u8{ ":relay.test!u@v EVENT MediaAlice MEDIA MACKEY " ++ f.room ++ " " ++ sample, ":relay.test EVENT Other MEDIA MACKEY " ++ f.room ++ " " ++ sample, ":relay.test EVENT MediaAlice MEDIA MACKEY #other " ++ sample, "@batch=z " ++ keyline }) |line| {
        try testing.expectError(error.WrongKeyEvent, acceptWsMacKey(io, a.current, ac, line));
    }
    try testing.expectError(error.WrongTransport, acceptWsMacKey(io, a.current, bc, keyline));
    try acceptWsMacKey(io, a.current, ac, keyline);
    try acceptWsMacKey(io, a.current, ac, keyline);
    try acceptWsMacKey(io, b.current, bc, ":relay.test EVENT MediaBob MEDIA MACKEY " ++ f.room ++ " " ++ bob_sample);
    const k = try ws.readKey("relay.test", "MediaAlice", f.room, keyline);
    const r = try queueWsSealed(io, a.current, ac, &a.keys, .audio, 180, "synthetic encoded audio");
    try testing.expectError(error.KindDenied, queueWsSealed(io, a.current, ac, &a.keys, .video_delta, 180, "test"));
    try testing.expectError(error.WrongTransport, queueSealed(io, a.current, &a.keys, .audio, "test"));
    const out = try takeWsNetwork(io, a.current, ac, r, &wire);
    var packet = wire[0..out.len];
    try ws.verifySender(&k, packet);
    const parsed = try ws.parseRelayed(packet);
    try testing.expectEqual(out.message.ws_datagram, parsed.header);
    try testing.expectError(error.WrongTransport, queuePlayback(io, b.current, parsed.header, parsed.payload));
    try testing.expectError(error.WrongTransport, queueWsPlayback(io, b.current, ac, packet));
    packet[5] ^= 1;
    try testing.expectError(error.WrongRoute, queueWsPlayback(io, b.current, bc, packet));
    packet[5] ^= 1;
    packet[23] ^= 1;
    try testing.expectError(error.WrongRoute, queueWsPlayback(io, b.current, bc, packet));
    packet[23] ^= 1;
    packet[4] = 67;
    packet[22] = 2;
    try testing.expectError(error.KindDenied, queueWsPlayback(io, b.current, bc, packet));
    packet[4] = 66;
    packet[22] = 1;
    const playback = try queueWsPlayback(io, b.current, bc, packet);
    var output = Capture{};
    try output.playback(io, b.current, playback);
    try testing.expectEqualStrings("synthetic encoded audio", output.bytes());
    packet[9] ^= 1;
    packet[13] ^= 1;
    try testing.expectError(error.Replay, queueWsPlayback(io, b.current, bc, packet));
    // Packet queued before an authentic malformed replacement cannot escape.
    const pending = try queueWsSealed(io, a.current, ac, &a.keys, .audio, 181, "pending");
    const prior = a.current;
    try testing.expectError(error.InvalidMacKey, acceptWsMacKey(io, prior, ac, ":relay.test EVENT MediaAlice MEDIA MACKEY " ++ f.room ++ " AAA="));
    try testing.expectError(error.StaleGeneration, takeWsNetwork(io, prior, ac, pending, &wire));
    const old = b.current;
    try testing.expectError(error.ChangedMacKey, acceptWsMacKey(io, b.current, bc, ":relay.test EVENT MediaBob MEDIA MACKEY " ++ f.room ++ " " ++ sample));
    try testing.expectError(error.StaleGeneration, queueWsPlayback(io, old, bc, packet));
}

test "authenticated replacement offer retires same-nick owner before newly queued handoff" {
    const io = testing.io;
    var da = testing.tmpDir(.{});
    defer da.cleanup();
    var db = testing.tmpDir(.{});
    defer db.cleanup();
    try provisionKeyHistory(io, da.dir, fixtureIdentity(f.alice));
    try provisionKeyHistory(io, db.dir, fixtureIdentity(f.bob));
    const connection: [16]u8 = @splat(0x42);
    var a = try Actor.beginTransportFixture(da.dir, f.alice, .{ .connection = connection, .server = "relay", .remote_nick = f.bob.nick, .local = .{ .audio = true }, .remote = .{ .audio = true } });
    defer a.release();
    const b = try Actor.beginFixture(db.dir, f.bob);
    defer b.release();
    try a.admitOther(&b);
    var buf: [1024]u8 = undefined;
    const prefix = ":relay EVENT MediaAlice MEDIA E2EE-HANDSHAKE " ++ f.room ++ " ";
    for ([_]Actor{ a, b }) |who| {
        const duplicate = try std.fmt.bufPrint(&buf, prefix ++ "{s} :{s}", .{ who.nick, who.wire.bytes() });
        try testing.expect(!(try observeWsTopology(io, a.current.id, connection, duplicate)));
    }
    const pending = try queueOffer(io, a.current, &a.keys);
    var replacement = hs.verify(f.room, &b.identity, b.wire.bytes()).?;
    replacement.call_nonce[0] ^= 1;
    const newer = try hs.sign(f.room, replacement, b.identity.static_ecdh, &b.keys);
    const signal = try std.fmt.bufPrint(&buf, prefix ++ "{s} :{s}", .{ b.nick, &newer });
    try testing.expectError(error.WrongTransport, observeWsTopology(io, a.current.id, @splat(0x71), signal));
    try testing.expect(try observeWsTopology(io, a.start.id, connection, signal));
    try testing.expectError(error.StaleGeneration, takeWsNetwork(io, a.current, connection, pending, &buf));
}

test "authenticated owner refuses pending authority, expires queued handoff and releases on a generation-independent timer" {
    const io = testing.io;
    var tmp = testing.tmpDir(.{});
    defer tmp.cleanup();
    const local = fixtureIdentity(f.alice);
    const remote = fixtureIdentity(f.bob);
    const signer = try ed.KeyPair.generateDeterministic(@splat(f.alice.sign_seed));
    const conn: [16]u8 = @splat(0x37);
    try provisionKeyHistory(io, tmp.dir, local);
    const t = try beginAuthenticatedWs(io, tmp.dir, f.room, f.alice.nick, local, .{ .server = "origin", .connection = conn, .remote_nick = f.bob.nick, .local = .{ .audio = true }, .remote = .{ .audio = true } }, .{ .local = try authority.Account.init("alice"), .remote = try authority.Account.init("bob"), .peer_pin = remote, .policy = .required });
    defer revokeCall(io, t.id) catch {};
    try testing.expectError(error.AuthorityPending, queueOffer(io, t, &signer));
    var buf: [512]u8 = @splat(0x7a);
    try testing.expectError(error.WrongTransport, nextAuthorityRequest(io, t, @splat(0x14), &buf));
    try testing.expectEqualStrings("CAP LIST", try nextAuthorityRequest(io, t, conn, &buf));
    try testing.expect(!(try expireAuthority(io, t.id, conn)));
    // White-box clock seam only: set the test owner to the last instant of
    // a completed lease, enqueue through its normal path, then advance age.
    const s = try lookup(t);
    s.auth.?.phase = .ready;
    const output = try queueOffer(io, t, &signer);
    s.auth.?.start_ms = std.Io.Clock.boot.now(io).toMilliseconds() - authority.lifetime_ms;
    @memset(&buf, 0x7a);
    try testing.expectError(error.AuthorityExpired, takeWsNetwork(io, t, conn, output, &buf));
    try testing.expect(std.mem.allEqual(u8, &buf, 0x7a));
    try testing.expect(try expireAuthority(io, t.id, conn));
    try testing.expectError(error.StaleGeneration, takeWsNetwork(io, t, conn, output, &buf));
}

test "out-of-order callbacks retire only their original connection and cannot restart it" {
    const io = testing.io;
    var tmp = testing.tmpDir(.{});
    defer tmp.cleanup();
    const local = fixtureIdentity(f.alice);
    const conn: [16]u8 = @splat(0x89);
    try provisionKeyHistory(io, tmp.dir, local);
    const t = try beginAuthenticatedWs(io, tmp.dir, f.room, f.alice.nick, local, .{ .server = "origin", .connection = conn, .remote_nick = f.bob.nick, .local = .{}, .remote = .{} }, .{ .local = try authority.Account.init("alice"), .remote = try authority.Account.init("bob"), .peer_pin = fixtureIdentity(f.bob), .policy = .off });
    defer revokeCall(io, t.id) catch {};
    try testing.expectError(error.WrongTransport, authorityLine(io, t.id, @splat(0x29), 1, ":origin 901 MediaAlice :logout"));
    try testing.expectError(error.EventOrder, authorityLine(io, t.id, conn, 2, ":origin CAP MediaAlice LIST :sasl account-notify"));
    try testing.expectError(error.StaleGeneration, authorityLine(io, t.id, conn, 1, ":origin CAP MediaAlice LIST :sasl account-notify"));
}
