// SPDX-License-Identifier: AGPL-3.0-or-later
//! Direct IRCX MEDIA events from a verified WSS connection. This two-person
//! admission profile consumes one outstanding, untagged MEDIA ROSTER query.
const std = @import("std");
const eq = std.ascii.eqlIgnoreCase;
pub const Event = struct { action: []const u8, detail: []const u8 };
pub fn event(server: []const u8, self: []const u8, room: []const u8, line: []const u8) !Event {
    if (line.len < 2 or line.len > 2048 or line[0] != ':') return error.WrongEvent;
    for (line) |c| if (c < 32 or c > 126) return error.WrongEvent;
    var t = std.mem.splitScalar(u8, line[1..], ' ');
    for ([_][]const u8{ server, "EVENT", self, "MEDIA" }) |word|
        if (!eq(t.next() orelse return error.WrongEvent, word)) return error.WrongEvent;
    const action = t.next() orelse return error.WrongEvent;
    if (!eq(t.next() orelse return error.WrongEvent, room)) return error.WrongEvent;
    return .{ .action = action, .detail = t.rest() };
}
pub const Grants = struct { audio: bool = false, video: bool = false };
pub const Roster = struct {
    local: ?Grants = null,
    remote: ?Grants = null,
    complete: bool = false,
    failed: bool = false,
    pub fn row(s: *Roster, ev: Event, self: []const u8, peer: []const u8) !void {
        if (s.failed) return error.InvalidRoster;
        errdefer s.failed = true;
        if (s.complete) return error.InvalidRoster;
        if (eq(ev.action, "ROSTER-END")) {
            if (!std.mem.eql(u8, ev.detail, "count=2") or s.local == null or s.remote == null) return error.InvalidRoster;
            s.complete = true;
            return;
        }
        if (!eq(ev.action, "ROSTER")) return error.InvalidRoster;
        var fields = std.mem.splitScalar(u8, ev.detail, ' ');
        const n = fields.next() orelse return error.InvalidRoster;
        const slot = if (eq(n, self)) &s.local else if (eq(n, peer)) &s.remote else return error.InvalidRoster;
        if (slot.* != null) return error.InvalidRoster;
        var kinds = std.mem.splitScalar(u8, fields.next() orelse return error.InvalidRoster, ',');
        var grants = Grants{};
        while (kinds.next()) |raw| {
            const k = if (std.mem.startsWith(u8, raw, "*")) raw[1..] else raw;
            if (eq(k, "voice") and !grants.audio) grants.audio = true else if (eq(k, "video") and !grants.video) grants.video = true else return error.UnsupportedGrant;
        }
        slot.* = grants;
    }
};
pub fn decode(comptime n: usize, comptime codec: std.base64.Codecs, text: []const u8) ![n]u8 {
    if (text.len != codec.Encoder.calcSize(n) or (codec.Decoder.calcSizeForSlice(text) catch return error.InvalidEncoding) != n) return error.InvalidEncoding;
    var result: [n]u8 = undefined;
    codec.Decoder.decode(&result, text) catch return error.InvalidEncoding;
    var scratch: [codec.Encoder.calcSize(n)]u8 = undefined;
    if (!std.mem.eql(u8, codec.Encoder.encode(&scratch, &result), text)) return error.InvalidEncoding;
    return result;
}
pub fn trailing(s: []const u8) ![]const u8 {
    if (s.len < 2 or s[0] != ':' or std.mem.indexOfScalar(u8, s, ' ') != null) return error.WrongEvent;
    return s[1..];
}
test "only a complete, two-person, direct server roster can enable grants" {
    var r = Roster{};
    try std.testing.expectError(error.WrongEvent, event("irc", "Me", "#a", ":irc!u@h EVENT Me MEDIA ROSTER #a Me voice"));
    try std.testing.expectError(error.WrongEvent, event("irc", "Me", "#a", ":irc EVENT Other MEDIA ROSTER #a Me voice"));
    try std.testing.expectError(error.WrongEvent, event("irc", "Me", "#a", ":irc EVENT Me MEDIA ROSTER #b Me voice"));
    try r.row(.{ .action = "ROSTER", .detail = "me voice,*video -" }, "Me", "Peer");
    try r.row(.{ .action = "ROSTER", .detail = "pEER voice -" }, "Me", "Peer");
    try r.row(.{ .action = "ROSTER-END", .detail = "count=2" }, "Me", "Peer");
    try std.testing.expect(r.complete and r.local.?.video and !r.remote.?.video);
    for ([_][]const u8{ "Peer -voice", "Peer screen", "Other voice", "Peer voice,voice" }) |invalid| {
        var bad = Roster{};
        if (bad.row(.{ .action = "ROSTER", .detail = invalid }, "Me", "Peer")) |_| return error.InvalidAccepted else |_| {}
        try std.testing.expectError(error.InvalidRoster, bad.row(.{ .action = "ROSTER", .detail = "Peer voice" }, "Me", "Peer"));
    }
}
