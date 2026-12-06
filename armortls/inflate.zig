// SPDX-License-Identifier: MIT
//! zlib (RFC 1950) decompression for the Windows client's character art.
//!
//! The original client linked zlib for one call, `uncompress()`, to unpack
//! the art in `.avb` files. This exports the same call on Zig's
//! `std.compress.flate`, which is memory-safe and already part of this
//! library, so the client needs no separately built zlib. Like zlib, it
//! checks the stream's Adler-32 and never writes past the caller's buffer.

const std = @import("std");
const flate = std.compress.flate;

/// zlib's return codes, as `uncompress()` gives them.
const z_ok: c_int = 0;
const z_mem_error: c_int = -4;
const z_buf_error: c_int = -5;
const z_data_error: c_int = -3;

/// Inflates the zlib stream `source` into `dest`. On entry `dest_len.*` is the
/// room in `dest`; on success it becomes the number of bytes written. Returns
/// 0 (Z_OK), -5 (Z_BUF_ERROR) when the data does not fit, -3 (Z_DATA_ERROR)
/// for a damaged stream or checksum, or -4 (Z_MEM_ERROR).
pub fn uncompress(dest: []u8, source: []const u8) error{ BufError, DataError, OutOfMemory }!usize {
    const window = std.heap.page_allocator.alloc(u8, flate.max_window_len) catch return error.OutOfMemory;
    defer std.heap.page_allocator.free(window);
    var in: std.Io.Reader = .fixed(source);
    var decompress = flate.Decompress.init(&in, .zlib, window);
    var out: std.Io.Writer = .fixed(dest);
    const written = decompress.reader.streamRemaining(&out) catch |err| switch (err) {
        error.WriteFailed => return error.BufError,
        error.ReadFailed => return error.DataError,
    };
    // The decoder reads the stream's Adler-32 but leaves checking it to us;
    // zlib's uncompress() refuses data that does not match.
    if (std.hash.Adler32.hash(dest[0..written]) != decompress.container_metadata.zlib.adler) return error.DataError;
    return written;
}

export fn cc_zlib_uncompress(dest: ?[*]u8, dest_len: ?*c_ulong, source: ?[*]const u8, source_len: c_ulong) c_int {
    const len = dest_len orelse return z_buf_error;
    const room: usize = @intCast(len.*);
    if ((dest == null and room != 0) or (source == null and source_len != 0)) return z_data_error;
    const out: []u8 = if (dest) |d| d[0..room] else &.{};
    const in: []const u8 = if (source) |s| s[0..@intCast(source_len)] else &.{};
    const written = uncompress(out, in) catch |err| return switch (err) {
        error.BufError => z_buf_error,
        error.DataError => z_data_error,
        error.OutOfMemory => z_mem_error,
    };
    len.* = @intCast(written);
    return z_ok;
}

// ---------------------------------------------------------------------------
// Tests

const testing = std.testing;

// "Comic Chat\n" compressed by zlib at level 9.
const sample = [_]u8{ 0x78, 0xda, 0x73, 0xce, 0xcf, 0xcd, 0x4c, 0x56, 0x70, 0xce, 0x48, 0x2c, 0xe1, 0x02, 0x00, 0x16, 0xd8, 0x03, 0x96 };

test "inflates a zlib stream" {
    var out: [32]u8 = undefined;
    var len: c_ulong = out.len;
    try testing.expectEqual(z_ok, cc_zlib_uncompress(&out, &len, &sample, sample.len));
    try testing.expectEqualStrings("Comic Chat\n", out[0..len]);
}

test "exact fit and too small" {
    var exact: [11]u8 = undefined;
    var len: c_ulong = exact.len;
    try testing.expectEqual(z_ok, cc_zlib_uncompress(&exact, &len, &sample, sample.len));
    try testing.expectEqual(@as(c_ulong, 11), len);
    var small: [10]u8 = undefined;
    len = small.len;
    try testing.expectEqual(z_buf_error, cc_zlib_uncompress(&small, &len, &sample, sample.len));
}

test "damaged streams are refused" {
    var out: [32]u8 = undefined;
    var len: c_ulong = out.len;
    try testing.expectEqual(z_data_error, cc_zlib_uncompress(&out, &len, "not zlib", 8));
    var corrupt = sample;
    corrupt[corrupt.len - 1] ^= 0xff; // bad Adler-32
    len = out.len;
    try testing.expectEqual(z_data_error, cc_zlib_uncompress(&out, &len, &corrupt, corrupt.len));
    len = out.len;
    try testing.expectEqual(z_data_error, cc_zlib_uncompress(&out, &len, &sample, sample.len - 4));
}
