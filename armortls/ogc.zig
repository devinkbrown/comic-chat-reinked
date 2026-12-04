// SPDX-License-Identifier: AGPL-3.0-or-later
const std = @import("std");
const odd = @import("onyx/src/crypto/ogc_device_directory.zig");
const ecdh = @import("onyx/src/crypto/ecdh_p256.zig");
const entropy = @import("onyx/src/crypto/random.zig");
const ed = std.crypto.sign.Ed25519;
const aes = std.crypto.aead.aes_gcm.Aes256Gcm;
const hkdf = std.crypto.kdf.hkdf.HkdfSha256;
const hash = std.crypto.hash.sha2.Sha256;
const allocator = std.heap.page_allocator;
const Device = struct { sign: ed.KeyPair, wrap: ecdh.KeyPair };
fn clear(bytes: []u8) void {
    const ptr: [*]volatile u8 = bytes.ptr;
    for (0..bytes.len) |i| ptr[i] = 0;
}
export fn cc_ogc_device_new(record: *[102]u8) ?*Device {
    var seed: [32]u8 = undefined;
    defer clear(&seed);
    entropy.fillOsEntropy(&seed) catch return null;
    const device = allocator.create(Device) catch return null;
    device.sign = ed.KeyPair.generateDeterministic(seed) catch {
        allocator.destroy(device);
        return null;
    };
    device.wrap = ecdh.generate() catch {
        clear(std.mem.asBytes(device));
        allocator.destroy(device);
        return null;
    };
    record.* = odd.fromParts(device.sign.public_key.toBytes(), device.wrap.public_sec1) orelse unreachable;
    return device;
}
export fn cc_ogc_device_free(device: ?*Device) void {
    const ptr = device orelse return;
    clear(std.mem.asBytes(ptr));
    allocator.destroy(ptr);
}
export fn cc_ogc_device_id(record: *const [102]u8, id: *[27]u8) bool {
    const checked = odd.parseBinary(record) orelse return false;
    _ = odd.deviceId(checked, id);
    return true;
}
export fn cc_ogc_sign(device: *const Device, data: [*]const u8, length: usize, sig: *[64]u8) bool {
    if (length == 0 or length > 4096) return false;
    sig.* = (device.sign.sign(data[0..length], null) catch return false).toBytes();
    return true;
}
export fn cc_ogc_verify(record: *const [102]u8, data: [*]const u8, length: usize, sig: *const [64]u8) bool {
    if (length == 0 or length > 4096) return false;
    _ = odd.parseBinary(record) orelse return false;
    const key = ed.PublicKey.fromBytes(record[5..37].*) catch return false;
    ed.Signature.fromBytes(sig.*).verify(data[0..length], key) catch return false;
    return true;
}
export fn cc_ogc_random(out: [*]u8, n: usize) bool {
    if (n == 0 or n > 64) return false;
    entropy.fillOsEntropy(out[0..n]) catch return false;
    return true;
}
export fn cc_ogc_seal(key: *const [32]u8, aad: [*]const u8, na: usize, plain: [*]const u8, np: usize, nonce: *[12]u8, cipher: [*]u8, tag: *[16]u8) bool {
    if (na == 0 or na > 2048 or np == 0 or np > 3031) return false;
    entropy.fillOsEntropy(nonce) catch return false;
    aes.encrypt(cipher[0..np], tag, plain[0..np], aad[0..na], nonce.*, key.*);
    return true;
}
export fn cc_ogc_open(key: *const [32]u8, aad: [*]const u8, na: usize, cipher: [*]const u8, nc: usize, nonce: *const [12]u8, tag: *const [16]u8, plain: [*]u8) bool {
    if (na == 0 or na > 2048 or nc == 0 or nc > 3031) return false;
    aes.decrypt(plain[0..nc], cipher[0..nc], tag.*, aad[0..na], nonce.*, key.*) catch {
        clear(plain[0..nc]);
        return false;
    };
    return true;
}
fn welcomeKey(secret: [32]u8, point: [65]u8, context: []const u8, out: *[32]u8) bool {
    if (context.len == 0 or context.len > 512) return false;
    var shared = ecdh.sharedSecret(secret, point) catch return false;
    defer clear(&shared);
    var salt: [32]u8 = undefined;
    hash.hash(context, &salt, .{});
    var prk = hkdf.extract(&salt, &shared);
    defer clear(&prk);
    const prefix = "ONYX-GROUP-WELCOME-v1\x00";
    var info: [prefix.len + 512]u8 = undefined;
    @memcpy(info[0..prefix.len], prefix);
    @memcpy(info[prefix.len..][0..context.len], context);
    hkdf.expand(out, info[0 .. prefix.len + context.len], prk);
    return true;
}
export fn cc_ogc_wrap(recipient: *const [102]u8, context: [*]const u8, n: usize, plain: *const [109]u8, ephemeral: *[65]u8, nonce: *[12]u8, cipher: *[109]u8, tag: *[16]u8) bool {
    if (n == 0 or n > 512 or odd.parseBinary(recipient) == null) return false;
    var pair = ecdh.generate() catch return false;
    defer clear(&pair.secret);
    var key: [32]u8 = undefined;
    defer clear(&key);
    if (!welcomeKey(pair.secret, recipient[37..102].*, context[0..n], &key)) return false;
    ephemeral.* = pair.public_sec1;
    return cc_ogc_seal(&key, context, n, plain, plain.len, nonce, cipher, tag);
}
export fn cc_ogc_unwrap(device: *const Device, context: [*]const u8, n: usize, ephemeral: *const [65]u8, nonce: *const [12]u8, cipher: *const [109]u8, tag: *const [16]u8, plain: *[109]u8) bool {
    if (n == 0 or n > 512) return false;
    var key: [32]u8 = undefined;
    defer clear(&key);
    if (!welcomeKey(device.wrap.secret, ephemeral.*, context[0..n], &key)) return false;
    return cc_ogc_open(&key, context, n, cipher, cipher.len, nonce, tag, plain);
}
// Derive distinct ODD1 identity keys from an OS-vault-only random root and
// the SHA-256 scope of the verified TLS endpoint plus registered account.
export fn cc_ogc_device_restore(root: *const [32]u8, scope: *const [32]u8, record: *[102]u8) ?*Device {
    if (std.mem.allEqual(u8, root, 0)) return null;
    var prk = hkdf.extract(scope, root);
    defer clear(&prk);
    var seed: [32]u8 = undefined;
    defer clear(&seed);
    const d = allocator.create(Device) catch return null;
    hkdf.expand(&seed, "Comic Chat ODD1 device signing v1", prk);
    d.sign = ed.KeyPair.generateDeterministic(seed) catch {
        clear(std.mem.asBytes(d));
        allocator.destroy(d);
        return null;
    };
    hkdf.expand(&seed, "Comic Chat ODD1 device wrapping v1", prk);
    d.wrap = ecdh.generateDeterministic(seed) catch {
        clear(std.mem.asBytes(d));
        allocator.destroy(d);
        return null;
    };
    record.* = odd.fromParts(d.sign.public_key.toBytes(), d.wrap.public_sec1) orelse unreachable;
    return d;
}
export fn cc_ogc_backup_derive(password: [*]const u8, size: usize, salt: [*]const u8, salt_size: usize, iterations: u32, out: *[32]u8) bool {
    if (size < 12 or size > 1024 or salt_size < 16 or salt_size > 64 or iterations < 600_000 or iterations > 2_000_000) return false;
    std.crypto.pwhash.pbkdf2(out, password[0..size], salt[0..salt_size], iterations, std.crypto.auth.hmac.sha2.HmacSha256) catch return false;
    return true;
}
export fn cc_ogc_backup_open(key: *const [32]u8, aad: [*]const u8, na: usize, cipher: [*]const u8, nc: usize, nonce: *const [12]u8, tag: *const [16]u8, plain: [*]u8) bool {
    if (na == 0 or na > 2048 or nc == 0 or nc > 65536) return false;
    aes.decrypt(plain[0..nc], cipher[0..nc], tag.*, aad[0..na], nonce.*, key.*) catch {
        clear(plain[0..nc]);
        return false;
    };
    return true;
}
export fn cc_ogc_backup_key(password: [*]const u8, size: usize, salt: *const [16]u8, out: *[32]u8) bool {
    if (size < 12 or size > 1024) return false;
    std.crypto.pwhash.pbkdf2(out, password[0..size], salt, 600_000, std.crypto.auth.hmac.sha2.HmacSha256) catch return false;
    return true;
}
