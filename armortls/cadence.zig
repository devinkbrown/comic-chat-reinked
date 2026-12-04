// SPDX-License-Identifier: AGPL-3.0-or-later
const vox = @import("onyx/src/substrate/cadencevox_adpcm.zig");
const vis = @import("onyx/src/substrate/cadencevis_delta.zig");

// One independently decodable 20-ms mono frame at 48 kHz.
export fn cc_vox_encode(pcm: *const [960]i16, out: *[480]u8) void {
    var state = vox.State{};
    _ = vox.encode(&state, pcm, out);
}
export fn cc_vox_decode(coded: *const [480]u8, out: *[960]i16) void {
    var state = vox.State{};
    _ = vox.decode(&state, coded, 960, out);
}

// The desktop video profile uses a fixed 80x60 RGB332 pixel plane.
export fn cc_vis_encode(pixels: *const [4800]u8, out: *[14400]u8) usize {
    return vis.encodeIntra(pixels, out) catch 0;
}
export fn cc_vis_decode(coded: [*]const u8, len: usize, out: *[4800]u8) bool {
    if (len == 0 or len > 14400) return false;
    return (vis.decodeIntra(coded[0..len], out) catch return false) == out.len;
}
