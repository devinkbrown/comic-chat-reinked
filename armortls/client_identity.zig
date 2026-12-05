// SPDX-License-Identifier: MIT
//! A TLS client identity read from PEM: one X.509 certificate and its
//! unencrypted private key. Accepted keys are PKCS#8 ("PRIVATE KEY") Ed25519,
//! ECDSA P-256 and RSA, SEC1 ("EC PRIVATE KEY") P-256 and PKCS#1
//! ("RSA PRIVATE KEY"). The key must match the certificate's public key.
const std = @import("std");
const x509 = @import("onyx/src/crypto/x509.zig");
const sign = @import("onyx/src/crypto/sign.zig");
const ecdsa_p256 = @import("onyx/src/crypto/ecdsa_p256.zig");
const rsa_sign = @import("onyx/src/crypto/rsa_sign.zig");

pub const Error = error{
    InvalidInput,
    MissingCertificate,
    MissingPrivateKey,
    EncryptedPrivateKey,
    UnsupportedPrivateKey,
    InvalidPrivateKey,
    KeyDoesNotMatchCertificate,
    OutOfMemory,
};

pub const Key = union(enum) {
    ed25519: sign.KeyPair,
    ecdsa_p256: ecdsa_p256.KeyPair,
    rsa: rsa_sign.PrivateKey,
};

pub const Identity = struct {
    /// DER certificate, owned by the arena passed to `parse`.
    certificate: []const u8,
    key: Key,
    /// SHA-256 of the certificate DER: the CertFP many IRC services use.
    fingerprint: [32]u8,
    /// Decoded key DER in the arena; RSA key slices point into it.
    key_der: []u8 = &.{},

    pub fn deinit(self: *Identity) void {
        std.crypto.secureZero(u8, self.key_der);
        switch (self.key) {
            .ed25519 => |*kp| kp.deinit(),
            .ecdsa_p256 => |*kp| std.crypto.secureZero(u8, std.mem.asBytes(kp)),
            .rsa => {}, // its slices live in the arena, wiped by the caller
        }
    }
};

const max_pem = 256 * 1024;

const oid_ed25519 = [_]u8{ 0x2B, 0x65, 0x70 };
const oid_ec_public_key = [_]u8{ 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x02, 0x01 };
const oid_prime256v1 = [_]u8{ 0x2A, 0x86, 0x48, 0xCE, 0x3D, 0x03, 0x01, 0x07 };
const oid_rsa = [_]u8{ 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01 };

const Block = struct { label: []const u8, body: []const u8 };

/// Finds the next "-----BEGIN label-----" ... "-----END label-----" block.
fn nextBlock(text: []const u8, at: *usize) Error!?Block {
    const begin = "-----BEGIN ";
    const start = std.mem.indexOfPos(u8, text, at.*, begin) orelse return null;
    const label_start = start + begin.len;
    const label_end = std.mem.indexOfPos(u8, text, label_start, "-----") orelse return error.InvalidInput;
    const label = text[label_start..label_end];
    if (label.len == 0 or label.len > 64) return error.InvalidInput;
    const body_start = label_end + 5;
    var end_marker: [80]u8 = undefined;
    const end = std.fmt.bufPrint(&end_marker, "-----END {s}-----", .{label}) catch return error.InvalidInput;
    const body_end = std.mem.indexOfPos(u8, text, body_start, end) orelse return error.InvalidInput;
    at.* = body_end + end.len;
    return .{ .label = label, .body = text[body_start..body_end] };
}

fn decode(a: std.mem.Allocator, body: []const u8) Error![]u8 {
    // RFC 1421 headers ("Proc-Type: 4,ENCRYPTED", "DEK-Info: ...") mark an
    // encrypted legacy key.
    if (std.mem.indexOfScalar(u8, body, ':') != null) return error.EncryptedPrivateKey;
    const decoder = std.base64.standard.decoderWithIgnore(" \t\r\n");
    const size = decoder.calcSizeUpperBound(body.len);
    const out = try a.alloc(u8, size);
    const written = decoder.decode(out, body) catch return error.InvalidInput;
    if (written == 0) return error.InvalidInput;
    return out[0..written];
}

fn read(r: *x509.DerReader, tag: u8) Error!x509.Tlv {
    return r.readExpected(tag) catch error.InvalidPrivateKey;
}
fn child(r: x509.DerReader, tlv: x509.Tlv) Error!x509.DerReader {
    return r.child(tlv) catch error.InvalidPrivateKey;
}
/// Unsigned big-endian magnitude of a DER INTEGER.
fn magnitude(tlv: x509.Tlv) Error![]const u8 {
    var v = tlv.value;
    if (v.len == 0 or v[0] & 0x80 != 0) return error.InvalidPrivateKey;
    while (v.len > 1 and v[0] == 0) v = v[1..];
    return v;
}

fn ecKey(scalar: []const u8) Error!Key {
    if (scalar.len == 0 or scalar.len > 32) return error.InvalidPrivateKey;
    var bytes: [32]u8 = @splat(0);
    defer std.crypto.secureZero(u8, &bytes);
    @memcpy(bytes[32 - scalar.len ..], scalar);
    const secret = ecdsa_p256.SecretKey.fromBytes(bytes) catch return error.InvalidPrivateKey;
    return .{ .ecdsa_p256 = ecdsa_p256.KeyPair.fromSecretKey(secret) catch return error.InvalidPrivateKey };
}

/// SEC1 ECPrivateKey. `curve_known` is set when PKCS#8 already named P-256.
fn sec1(der: []const u8, curve_known: bool) Error!Key {
    var top = x509.DerReader.init(der);
    var body = try child(top, try read(&top, x509.Tag.sequence));
    const version = try magnitude(try read(&body, x509.Tag.integer));
    if (version.len != 1 or version[0] != 1) return error.InvalidPrivateKey;
    const scalar = try read(&body, x509.Tag.octet_string);
    var named = curve_known;
    while (body.hasRemaining()) {
        const field = body.readTlv() catch return error.InvalidPrivateKey;
        if (field.tag == x509.Tag.context_0_constructed) {
            var params = try child(body, field);
            const oid = try read(&params, x509.Tag.oid);
            if (!std.mem.eql(u8, oid.value, &oid_prime256v1)) return error.UnsupportedPrivateKey;
            named = true;
        }
    }
    if (!named) return error.UnsupportedPrivateKey;
    return ecKey(scalar.value);
}

/// PKCS#1 RSAPrivateKey. The slices point into `der`, which must outlive the key.
fn pkcs1(der: []const u8) Error!Key {
    var top = x509.DerReader.init(der);
    var body = try child(top, try read(&top, x509.Tag.sequence));
    const version = try magnitude(try read(&body, x509.Tag.integer));
    if (version.len != 1 or version[0] != 0) return error.UnsupportedPrivateKey; // multi-prime
    var parts: [8][]const u8 = undefined;
    for (&parts) |*part| part.* = try magnitude(try read(&body, x509.Tag.integer));
    return .{ .rsa = .{ .n = parts[0], .e = parts[1], .d = parts[2], .p = parts[3], .q = parts[4], .dp = parts[5], .dq = parts[6], .qinv = parts[7] } };
}

fn pkcs8(der: []const u8) Error!Key {
    var top = x509.DerReader.init(der);
    var body = try child(top, try read(&top, x509.Tag.sequence));
    _ = try read(&body, x509.Tag.integer);
    var algorithm = try child(body, try read(&body, x509.Tag.sequence));
    const oid = try read(&algorithm, x509.Tag.oid);
    const private = try read(&body, x509.Tag.octet_string);
    if (std.mem.eql(u8, oid.value, &oid_ed25519)) {
        var inner = x509.DerReader.init(private.value);
        const seed = try read(&inner, x509.Tag.octet_string);
        if (seed.value.len != 32) return error.InvalidPrivateKey;
        return .{ .ed25519 = sign.KeyPair.fromSeed(seed.value[0..32].*) catch return error.InvalidPrivateKey };
    }
    if (std.mem.eql(u8, oid.value, &oid_ec_public_key)) {
        const curve = try read(&algorithm, x509.Tag.oid);
        if (!std.mem.eql(u8, curve.value, &oid_prime256v1)) return error.UnsupportedPrivateKey;
        return sec1(private.value, true);
    }
    if (std.mem.eql(u8, oid.value, &oid_rsa)) return pkcs1(private.value);
    return error.UnsupportedPrivateKey;
}

fn matches(key: Key, certificate: []const u8) Error!void {
    const parsed = x509.parse(certificate) catch return error.MissingCertificate;
    const public = x509.extractPublicKey(parsed.spki_der) catch return error.KeyDoesNotMatchCertificate;
    const same = switch (key) {
        .ed25519 => |kp| public == .ed25519 and std.mem.eql(u8, public.ed25519, &kp.public_key),
        .ecdsa_p256 => |kp| public == .ecdsa_p256 and std.mem.eql(u8, public.ecdsa_p256, &kp.public_key.toUncompressedSec1()),
        .rsa => |k| public == .rsa and std.mem.eql(u8, public.rsa.modulus, k.n) and std.mem.eql(u8, public.rsa.exponent, k.e),
    };
    if (!same) return error.KeyDoesNotMatchCertificate;
}

/// Parses the first certificate and the private key from `pem`. All storage
/// comes from `a`; the caller wipes and frees it after `Identity.deinit`.
pub fn parse(a: std.mem.Allocator, pem: []const u8) Error!Identity {
    if (pem.len == 0 or pem.len > max_pem) return error.InvalidInput;
    var at: usize = 0;
    var certificate: ?[]const u8 = null;
    var key: ?Key = null;
    var key_der: []u8 = &.{};
    errdefer {
        std.crypto.secureZero(u8, key_der);
        if (key) |k| {
            var tmp = Identity{ .certificate = &.{}, .key = k, .fingerprint = undefined };
            tmp.deinit();
        }
    }
    while (try nextBlock(pem, &at)) |block| {
        if (std.mem.eql(u8, block.label, "CERTIFICATE")) {
            if (certificate == null) certificate = try decode(a, block.body);
        } else if (std.mem.eql(u8, block.label, "ENCRYPTED PRIVATE KEY")) {
            return error.EncryptedPrivateKey;
        } else if (key == null) {
            if (std.mem.eql(u8, block.label, "PRIVATE KEY")) {
                key_der = try decode(a, block.body);
                key = try pkcs8(key_der);
            } else if (std.mem.eql(u8, block.label, "EC PRIVATE KEY")) {
                key_der = try decode(a, block.body);
                key = try sec1(key_der, false);
            } else if (std.mem.eql(u8, block.label, "RSA PRIVATE KEY")) {
                key_der = try decode(a, block.body);
                key = try pkcs1(key_der);
            }
        }
    }
    const cert = certificate orelse return error.MissingCertificate;
    const found = key orelse return error.MissingPrivateKey;
    try matches(found, cert);
    var fingerprint: [32]u8 = undefined;
    std.crypto.hash.sha2.Sha256.hash(cert, &fingerprint, .{});
    return .{ .certificate = cert, .key = found, .fingerprint = fingerprint, .key_der = key_der };
}
