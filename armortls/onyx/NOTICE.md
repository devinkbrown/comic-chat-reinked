# NOTICE

ArmorTLS is extracted from **Onyx Server**
(https://github.com/devinkbrown/onyx-server).

Copyright © 2026 Devin Brown.

Licensed under the GNU Affero General Public License v3.0 or later
(AGPL-3.0-or-later). See `LICENSE`.

Every Zig source file retains its SPDX headers from the Onyx Server tree.

This tree was last synced from Onyx Server `0.13.0+8e945617ce8a` (`385dba39` on
`github/main`, code commit `8e945617ce8a`): all of `src/crypto/` (including
constant-time P-256/P-384 ECDH, ML-DSA signing/verification, RFC 10073
composite ML-DSA, PQ HPKE for ECH, CT v2, Wycheproof and ACVP KAT vectors), the
TLS-facing `src/proto/` subset (including `src/proto/dns/`),
`src/substrate/platform.zig` (and `rtp_nack.zig`), and
`src/daemon/tls_certs.zig` (with `kernel_linux.zig` and
`client_socket_policy.zig`, which `tls_certs.zig` imports).
