---
name: armortls-sync
description: >-
  Use this skill when upgrading or syncing armortls/onyx/ from the upstream
  devinkbrown/ArmorTLS repository and verifying the C ABI, OpenSSL interop, and client builds.
---

# ArmorTLS Sync Runbook

`armortls/onyx/` vendors the transitive pure-Zig source closure from `devinkbrown/ArmorTLS` (AGPL-3.0-or-later) plus three Comic Chat-only Onyx modules and two minimal `tls_client.zig` patches.

## Steps

1. **Clone upstream ArmorTLS** (shallow):
   ```sh
   git clone --depth 1 https://github.com/devinkbrown/ArmorTLS.git /tmp/ArmorTLS-upstream
   ```
2. **Preserve Comic Chat-only modules** (do not delete or overwrite):
   - `armortls/onyx/src/crypto/ogc_device_directory.zig`
   - `armortls/onyx/src/substrate/cadencevis_delta.zig`
   - `armortls/onyx/src/substrate/cadencevox_adpcm.zig`
3. **Sync the transitive import closure** starting from all `onyx/src/...` imports in `armortls/*.zig` and `armortls/tests/*.zig` plus top-level TLS modules (`tls_client.zig`, `tls_server.zig`, `tls.zig`, `tls_mldsa.zig`, `tls_mldsa_sign.zig`, `composite_mldsa.zig`, `ecdh_p384.zig`, `xwing.zig`, `sct_v2.zig`), skipping `testdata/wycheproof/`, `*_kat.zig`, `*_acvp.txt`, `*_fuzz.zig`, and `*_props.zig`. Copy `LICENSE` and `NOTICE.md` into `armortls/onyx/`.
4. **Re-apply the two patches to `armortls/onyx/src/crypto/tls_client.zig`:**
   - **`peer_leaf_sha256`:** Add `peer_leaf_sha256: ?[32]u8 = null` to `Client` and hash `chain[0]` right after `try rejectDisallowedCerts(chain, self.disallowed_certs);`.
   - **RFC 6066 §3 SNI:** Add `appendServerName` that returns early on IP literals (`x509.IpAddress.parseLiteral(server_name) != null`) and strips a single trailing `.`. Call it in `writeClientHello` and reject unexpected `.server_name` acks in `handleEncryptedExtensions` when `server_name` is an IP literal.
5. **Verify `armortls/adapter.zig` and `armortls/armor_tls.h`:**
   - `cc_armor_session_info` calls `c.engine.negotiatedGroup()`.
   - `cc_armor_describe` and `cc_armor_group_is_post_quantum` cover all supported PQ groups (`0x11EC`, `0x11EB`, `0x11ED`, `0x0200..0x0202`).
   - Update `armortls/README.md` with the synced ArmorTLS tag/SHA and Onyx Server revision.
6. **Build and test with Zig `0.17.0`:**
   ```sh
   ZIG=/Users/devinbrown/.gemini/antigravity/scratch/.tools/zig-aarch64-macos-0.17.0/zig
   python3 armortls/build.py --zig "$ZIG" --output /tmp/libcomic_chat_armor.dylib
   python3 armortls/test_adapter.py /tmp/libcomic_chat_armor.dylib <cert> <key> <ca>
   "$ZIG" test armortls/media_handshake.zig -O ReleaseSafe
   ```
7. **Clean up** `/tmp/ArmorTLS-upstream`.
